// Test-only smoke driver for Linux CI. Never imported or bundled in production.
import { createApp } from "../.runtime/runtime/bridge.js";
import * as main from "../src/main.js";

const root = decodeURIComponent(new URL("../", import.meta.url).pathname).replace(/\/$/, "");
const read = async (path) => new TextDecoder().decode(await tjs.readFile(path));
const raw = JSON.parse(await read(root + "/tinyjs.json"));
const isPlainObject = (v) => v !== null && typeof v === "object" && !Array.isArray(v);
const mergeConfig = (base, over) => {
  const out = { ...base };
  for (const [k, v] of Object.entries(over ?? {})) {
    out[k] = isPlainObject(v) && isPlainObject(base[k]) ? mergeConfig(base[k], v) : v;
  }
  return out;
};
const config = mergeConfig(raw, raw.linux);
config.api.origins = {
  ...config.api.origins,
  "file://*": [...config.api.origins["file://*"], "smokeReport"],
};

const emit = (type, data) => console.log("SMOKE:" + JSON.stringify({ type, data }));
let loadCount = 0;
let resolveLoad;
const waitLoad = () => new Promise((resolve) => { resolveLoad = resolve; });

let resolveReport;
const app = await createApp({
  htmlPath: root + "/src/frontend/index.html",
  launcherPath: root + "/.runtime/native/launcher-linux",
  id: config.id,
  title: config.title,
  size: config.size,
  inject: await read(root + "/src/inject.js"),
  chrome: config.chrome,
  apiAccess: config.api,
  popups: config.popups,
  api: {
    ...main.api,
    smokeReport(data, _app, caller) {
      if (caller.window !== "main" || caller.origin !== "file://") {
        throw new Error("Invalid smoke caller");
      }
      resolveReport?.(data);
      return true;
    },
  },
  onNavigate(event, a) {
    if (event.kind === "finish" && event.url.startsWith("file:")) {
      loadCount++;
      emit("loaded", { count: loadCount, url: event.url });
      resolveLoad?.();
    }
    return main.onNavigate(event, a);
  },
  onMenu: main.onMenu,
  onWindowOpen: main.onWindowOpen,
});

const evalDom = async (expression) => {
  const resultPromise = new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error("DOM eval timed out")), 15000);
    resolveReport = (data) => {
      clearTimeout(timer);
      if (data.error) reject(new Error(data.error));
      else resolve(data.value);
    };
  });
  app.eval(
    `(async()=>{try{await tiny.api.call('smokeReport',{value:await (${expression})});}catch(e){await tiny.api.call('smokeReport',{error:String(e.message)});}})()`
  );
  return resultPromise;
};

let exitCode = 0;
const watchdog = setTimeout(() => {
  emit("error", "Smoke driver timed out");
  app.quit();
  tjs.exit(1);
}, 45000);

try {
  const firstLoad = waitLoad();
  await main.init(app);
  await firstLoad;

  // Wait for picker.js startup() timer (100ms) to finish rendering Home.
  let ready = false;
  for (let i = 0; i < 40; i++) {
    ready = await evalDom(`Boolean(document.querySelector('#connect') && !document.querySelector('#connect').disabled)`);
    if (ready) break;
    await new Promise((r) => setTimeout(r, 200));
  }
  if (!ready) throw new Error("Home connect button never became enabled");

  const dom = await evalDom(`({
    heading: document.querySelector('#heading')?.textContent,
    isLinux: Boolean(window.tiny?.system?.isLinux?.()),
    platformAttr: document.documentElement.getAttribute('data-platform'),
    titleBarDisplay: getComputedStyle(document.querySelector('#title-bar')).display,
  })`);
  emit("dom", dom);
  if (dom.heading !== "Chat on Discourse") throw new Error("Unexpected heading: " + dom.heading);
  if (!dom.isLinux) throw new Error("Expected tiny.system.isLinux() === true");
  if (dom.platformAttr !== "linux") throw new Error("Expected data-platform=linux, got " + dom.platformAttr);
  if (dom.titleBarDisplay !== "none") throw new Error("Expected #title-bar display:none, got " + dom.titleBarDisplay);

  const cleared = await app.chatClearSessions();
  if (!cleared?.ok) throw new Error("chatClearSessions failed: " + JSON.stringify(cleared));
  emit("cleared", cleared);

  const invalid = await app.chatSession("http://invalid.test", "", "check");
  if (invalid?.status !== "unavailable") throw new Error("Expected unavailable for HTTP origin, got " + JSON.stringify(invalid));
  emit("invalidSession", invalid);

  const secondLoad = waitLoad();
  app.chatHome();
  await secondLoad;
  emit("pass", true);
} catch (err) {
  exitCode = 1;
  emit("error", err?.message ?? String(err));
} finally {
  clearTimeout(watchdog);
  app.quit();
}

await Promise.race([app.done, new Promise((r) => setTimeout(r, 3000))]);
tjs.exit(exitCode);
