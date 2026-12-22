import { spawn } from "node:child_process";
import { mkdtemp, rm, stat, readdir, readFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";
import { createInterface } from "node:readline";
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("../", import.meta.url));
const APP_ID = "org.discourse.dev.chat.tinyjs.poc";
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const args = process.argv.slice(2);
let binaryPath = null;
for (let i = 0; i < args.length; i++) {
  if (args[i] === "--binary" && args[i + 1]) {
    binaryPath = path.resolve(args[++i]);
  } else {
    throw new Error(`Unknown argument: ${args[i]}`);
  }
}

async function exists(p) {
  try {
    await stat(p);
    return true;
  } catch {
    return false;
  }
}

async function makeTempEnv(baseDir) {
  const dataHome = path.join(baseDir, "data");
  const cacheHome = path.join(baseDir, "cache");
  const configHome = path.join(baseDir, "config");
  const runtimeDir = path.join(baseDir, "run");
  const { mkdir, chmod } = await import("node:fs/promises");
  for (const dir of [dataHome, cacheHome, configHome, runtimeDir]) {
    await mkdir(dir, { recursive: true, mode: 0o700 });
    await chmod(dir, 0o700);
  }
  return {
    env: {
      ...process.env,
      XDG_DATA_HOME: dataHome,
      XDG_CACHE_HOME: cacheHome,
      XDG_CONFIG_HOME: configHome,
      XDG_RUNTIME_DIR: runtimeDir,
      TINYJS_DEBUG: "0",
    },
    dataHome,
    runtimeDir,
  };
}

async function runDriverSmoke(tempBase) {
  const { env, dataHome } = await makeTempEnv(path.join(tempBase, "driver"));
  const events = [];
  let stderr = "";
  const child = spawn(
    path.join(root, ".runtime/bin/tjs"),
    ["run", path.join(root, "scripts/smoke-linux-driver.js")],
    { cwd: root, env, stdio: ["ignore", "pipe", "pipe"] }
  );
  createInterface({ input: child.stdout }).on("line", (line) => {
    if (line.startsWith("SMOKE:")) {
      try {
        events.push(JSON.parse(line.slice(6)));
      } catch {}
    } else {
      console.log(line);
    }
  });
  child.stderr.on("data", (d) => {
    stderr = (stderr + d).slice(-4000);
  });

  const code = await new Promise((resolve, reject) => {
    const timer = setTimeout(() => {
      child.kill("SIGKILL");
      reject(new Error("Driver smoke test timed out"));
    }, 60000);
    child.on("error", reject);
    child.on("close", (status) => {
      clearTimeout(timer);
      resolve(status);
    });
  });

  if (code !== 0 || !events.some((e) => e.type === "pass")) {
    throw new Error(
      `Driver smoke failed (exit ${code}): events=${JSON.stringify(events)} stderr=${stderr}`
    );
  }
  const webkitDir = path.join(dataHome, APP_ID, "webkit");
  const st = await stat(webkitDir);
  assert.equal(st.mode & 0o777, 0o700, `Expected ${webkitDir} mode 0700`);
  console.log("PASS: Linux driver smoke test (Home, CSS, native session/clear, cookie dir 0700)");
}

async function runBinarySmoke(tempBase, bin) {
  const isAppImage = bin.endsWith(".AppImage");
  const isSystemInstalled = bin.startsWith("/usr/");
  const { env, dataHome, runtimeDir } = await makeTempEnv(
    path.join(tempBase, isAppImage ? "appimage" : isSystemInstalled ? "system" : "binary")
  );
  if (isAppImage) {
    env.APPIMAGE_EXTRACT_AND_RUN = "1";
  }

  let output = "";
  const child = spawn(bin, [], {
    cwd: tempBase,
    env,
    detached: true,
    stdio: ["ignore", "pipe", "pipe"],
  });
  child.stdout.on("data", (d) => { output = (output + d).slice(-4000); });
  child.stderr.on("data", (d) => { output = (output + d).slice(-4000); });

  const sockPath = path.join(runtimeDir, `tinyjs-app-${APP_ID}.sock`);
  const webkitDir = path.join(dataHome, APP_ID, "webkit");
  const desktopPath = path.join(dataHome, "applications", `${APP_ID}.desktop`);

  let exited = false;
  child.on("exit", () => { exited = true; });

  try {
    const deadline = Date.now() + 45000;
    while (Date.now() < deadline) {
      if (exited) {
        throw new Error(`Binary exited early (code=${child.exitCode}): ${output}`);
      }
      if ((await exists(sockPath)) && (await exists(webkitDir))) {
        break;
      }
      await sleep(200);
    }
    assert.ok(await exists(sockPath), `Single-instance socket missing: ${sockPath} output=${output}`);
    assert.ok(await exists(webkitDir), `WebKit cookie dir missing: ${webkitDir} output=${output}`);
    const st = await stat(webkitDir);
    assert.equal(st.mode & 0o777, 0o700, `Expected ${webkitDir} mode 0700`);

    // Allow first-run desktop registration (if enabled) to settle.
    await sleep(500);
    if (isAppImage || isSystemInstalled) {
      const appsDir = path.join(dataHome, "applications");
      if (isAppImage && (await exists(appsDir))) {
        const entries = await readdir(appsDir);
        for (const entry of entries) {
          const content = await readFile(path.join(appsDir, entry), "utf8");
          assert.ok(
            !content.includes("/tmp/.mount_"),
            `AppImage wrote broken .desktop referencing /tmp/.mount_: ${entry}`
          );
        }
      }
      assert.ok(
        !(await exists(desktopPath)),
        `${isAppImage ? "AppImage" : "System-installed package"} should not auto-register ${desktopPath}`
      );
    } else {
      assert.ok(await exists(desktopPath), `Portable binary did not write ${desktopPath}`);
    }
  } finally {
    const signalGroup = (sig) => {
      try {
        process.kill(-child.pid, sig);
      } catch {
        try { child.kill(sig); } catch {}
      }
    };
    if (!exited) {
      signalGroup("SIGTERM");
      const waitEnd = Date.now() + 10000;
      while (!exited && Date.now() < waitEnd) await sleep(100);
      if (!exited) {
        signalGroup("SIGKILL");
        await new Promise((r) => child.once("exit", r));
      }
    }
    // Ensure AppImage/WebKitGTK subprocesses (e.g. Mesa shader cache writers)
    // do not outlive the smoke test and race temp directory cleanup.
    signalGroup("SIGKILL");
    await sleep(100);
  }
  console.log(`PASS: Linux binary smoke test (${path.basename(bin)})`);
}

const tempBase = await mkdtemp(path.join(tmpdir(), "discourse-chat-smoke-"));
try {
  if (binaryPath) {
    await runBinarySmoke(tempBase, binaryPath);
  } else {
    await runDriverSmoke(tempBase);
  }
} finally {
  await rm(tempBase, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 });
}
