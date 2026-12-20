import assert from "node:assert/strict";
import test from "node:test";
import vm from "node:vm";
import { normalizeSite } from "../src/sites.js";
import { api, init, onMenu, onNavigate } from "../src/main.js";
const local = { origin: "file://", window: "main" };
const caller = { origin: "https://community.test", window: "main" };
function mockApp() {
  const values = new Map([["activeSite", caller.origin], ["sessionSites", [caller.origin, "https://second.test"]]]);
  return { values, scripts: [], homeCount: 0, resetUndoCount: 0, status: "active",
    store: { get: async (key) => values.get(key), set: async (key, value) => { values.set(key, value); return true; } },
    permissions: { check: async () => "granted" },
    setMenu(menu) { this.menu = menu; }, setTitle() {}, setChrome() {},
    chatHome() { this.homeCount++; }, chatResetUndo() { this.resetUndoCount++; }, async chatSession() { return { status: this.status }; },
    eval(script) { this.scripts.push(script); },
  };
}
test("site normalization accepts hosts and rejects unsupported addresses", () => {
  assert.equal(normalizeSite(" COMMUNITY.test ").origin, caller.origin);
  for (const url of ["", "http://community.test", "file:///etc/hosts", "https://user:pass@community.test", "https://community.test/forum"]) assert.throws(() => normalizeSite(url));
});
test("startup lists saved sites without selecting one; only verified sessions can open", async () => {
  const app = mockApp();
  await init(app);
  const state = await api.startup({}, app, local);
  assert.equal(state.sites.length, 2);
  assert.equal(app.scripts.length, 0);
  await assert.rejects(api.siteContext({}, app, caller));
  await assert.rejects(api.selectSite({ address: caller.origin }, app, caller));
  await assert.rejects(api.selectSite({ address: "unknown.test" }, app, local), /Authenticate/);
  app.status = "expired";
  await assert.rejects(api.selectSite({ address: caller.origin }, app, local), /expired/);
  assert.equal(app.scripts.length, 0);
  app.status = "active";
  await api.selectSite({ address: caller.origin }, app, local);
  assert.match(app.scripts.at(-1), /location.assign/);
  assert.equal((await api.siteContext({}, app, caller)).origin, caller.origin);
});
test("Home returns the same webview to intro and preserves sessions; Sites menu is absent", async () => {
  const app = mockApp();
  await init(app);
  await api.selectSite({ address: caller.origin }, app, local);
  await onMenu("home", app);
  assert.equal(app.homeCount, 1);
  assert.equal(app.values.get("sessionSites").length, 2);
  assert.equal(app.menu.some((entry) => entry.title === "Sites"), false);
  await assert.rejects(api.siteContext({}, app, caller));
});
test("login redirects are cancelled and expired sessions return to intro", async () => {
  const app = mockApp();
  await init(app);
  await api.selectSite({ address: caller.origin }, app, local);
  assert.equal(onNavigate({ kind: "policy", url: caller.origin + "/login" }, app), "deny");
  assert.equal(app.homeCount, 1);
  assert.match((await api.startup({}, app, local)).message, /Authenticate/);
});
test("late session checks cannot open chat after returning Home", async () => {
  const app = mockApp();
  await init(app);
  let release;
  app.chatSession = () => new Promise((resolve) => { release = resolve; });
  const selecting = api.selectSite({ address: caller.origin }, app, local);
  await new Promise(setImmediate);
  await onMenu("home", app);
  release({ status: "active" });
  assert.equal(await selecting, false);
  assert.equal(app.scripts.length, 0);
});
test("successful logout retains the site for reauthentication and returns Home", async () => {
  const app = mockApp();
  await init(app);
  await api.selectSite({ address: caller.origin }, app, local);
  await onMenu("logout", app);
  await api.logoutResult({ success: true }, app, caller);
  assert.equal(app.homeCount, 1);
  assert.deepEqual(app.values.get("sessionSites"), [caller.origin, "https://second.test"]);
});


test("desktop notifications live in the menu and persist when toggled", async () => {
  const app = mockApp();
  await init(app);
  await onMenu("notifications", app);
  assert.equal(app.values.get("desktopNotifications"), false);
  const item = app.menu.find((entry) => entry.title === "Chat").items.find((entry) => entry.id === "notifications");
  assert.equal(item.checked, false);
});

test("Dev Mini Profiler toggles the current URL and is disabled on Home", async () => {
  const app = mockApp();
  const item = () => app.menu.find((entry) => entry.title === "Dev").items.find((entry) => entry.id === "dev-toggle-mini-profiler");
  await init(app);
  assert.equal(item().enabled, false);
  await onMenu("dev-toggle-mini-profiler", app);
  assert.equal(app.scripts.length, 0);

  await api.selectSite({ address: caller.origin }, app, local);
  assert.equal(item().enabled, true);
  await onMenu("dev-toggle-mini-profiler", app);
  const script = app.scripts.at(-1);
  for (const [query, expected] of [["", "enable"], ["&pp=enable", "disable"], ["&pp=disable", "enable"]]) {
    let destination;
    vm.runInNewContext(script, { URL, location: {
      href: `${caller.origin}/chat/c/general/42?other=value${query}#latest`,
      assign(url) { destination = new URL(url); },
    } });
    assert.equal(destination.origin, caller.origin);
    assert.equal(destination.pathname, "/chat/c/general/42");
    assert.equal(destination.searchParams.get("other"), "value");
    assert.equal(destination.searchParams.get("pp"), expected);
    assert.equal(destination.hash, "#latest");
    assert.equal(onNavigate({ kind: "policy", url: destination.href }, app), undefined);
  }
  vm.runInNewContext(script, { URL, location: {
    href: "file:///app/index.html",
    assign() { assert.fail("Must not navigate a different origin"); },
  } });
  await onMenu("home", app);
  assert.equal(item().enabled, false);
});

test("Dev remove-all clears native website data and prevents saved sites returning", async () => {
  const app = mockApp();
  let cleared = false;
  app.chatClearSessions = async () => { cleared = true; return { ok: true }; };
  await init(app);
  await onMenu("dev-remove-all", app);
  assert.equal(cleared, true);
  assert.deepEqual(app.values.get("sessionSites"), []);
  assert.equal(app.values.get("activeSite"), null);
  await init(app);
  assert.equal((await api.startup({}, app, local)).sites.length, 0);
});

test("Dev logout-all preserves sites and reports partial failures", async () => {
  const app = mockApp();
  const loggedOut = [];
  app.chatSession = async (origin, token, operation) => {
    assert.equal(operation, "logout");
    loggedOut.push(origin);
    return { status: origin === caller.origin ? "logged-out" : "unavailable" };
  };
  await init(app);
  await onMenu("dev-logout-all", app);
  assert.deepEqual(loggedOut, [caller.origin, "https://second.test"]);
  const state = await api.startup({}, app, local);
  assert.equal(state.sites.length, 2);
  assert.match(state.message, /second.test/);
});

test("Dev reset drains pending cookie checks before clearing native sessions", async () => {
  const app = mockApp();
  let release;
  let cleared = false;
  app.chatSession = () => new Promise((resolve) => { release = resolve; });
  app.chatClearSessions = async () => { cleared = true; return { ok: true }; };
  await init(app);
  const check = api.checkSession({ address: caller.origin }, app, local);
  await new Promise(setImmediate);
  const reset = onMenu("dev-remove-all", app);
  await new Promise(setImmediate);
  assert.equal(cleared, false);
  await assert.rejects(api.browserLogin({ address: caller.origin }, app, local), /Dev action/);
  release({ status: "active" });
  await Promise.all([check, reset]);
  assert.equal(cleared, true);
});

test("Dev logout-current targets only the open site and keeps saved sites", async () => {
  const app = mockApp();
  await init(app);
  await api.selectSite({ address: caller.origin }, app, local);
  const targets = [];
  app.chatSession = async (origin, token, operation) => {
    targets.push({ origin, operation });
    return { status: "logged-out" };
  };
  await onMenu("dev-logout-current", app);
  assert.deepEqual(targets, [{ origin: caller.origin, operation: "logout" }]);
  assert.equal((await api.startup({}, app, local)).sites.length, 2);
});

test("Dev notification test works from Home after a five-second delay", async (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const app = mockApp();
  const sent = [];
  app.permissions.request = async () => "granted";
  app.notify = async (payload) => { sent.push(payload); return true; };
  await init(app);
  await onMenu("dev-test-notification", app);
  assert.equal(sent.length, 0);
  t.mock.timers.tick(5000);
  assert.equal(sent.length, 1);
  assert.equal(sent[0].title, "Discourse Chat App");
});


test("Chat menu lists saved sites with shortcuts and switches the active session", async () => {
  const app = mockApp();
  await init(app);
  const items = () => app.menu.find((entry) => entry.title === "Chat").items;
  assert.equal(items().find((entry) => entry.id === "home").key, "0");
  assert.deepEqual(items().filter((entry) => entry.id?.startsWith("site:")).map(({ label, key }) => ({ label, key })), [
    { label: "community.test", key: "1" }, { label: "second.test", key: "2" },
  ]);
  await onMenu(`site:${caller.origin}`, app);
  assert.equal((await api.siteContext({}, app, caller)).origin, caller.origin);
  await onMenu("site:https://second.test", app);
  assert.equal(app.values.get("activeSite"), "https://second.test");
  assert.equal(items().find((entry) => entry.id === "site:https://second.test").checked, true);
  assert.equal(items().find((entry) => entry.id === `site:${caller.origin}`).checked, false);
  assert.match(app.scripts.at(-1), /https:\/\/second.test\/chat\//);
  await assert.rejects(api.siteContext({}, app, caller));
});

test("menu switching reports expired sessions on Home", async () => {
  const app = mockApp();
  await init(app);
  await onMenu(`site:${caller.origin}`, app);
  app.status = "expired";
  await onMenu("site:https://second.test", app);
  assert.equal(app.homeCount, 1);
  const state = await api.startup({}, app, local);
  assert.match(state.message, /expired/);
  assert.equal(state.address, "https://second.test");
});

test("a failed menu switch cannot override a later Home action", async () => {
  const app = mockApp();
  await init(app);
  let reject;
  app.chatSession = () => new Promise((resolve, fail) => { reject = fail; });
  const selecting = onMenu("site:https://second.test", app);
  await new Promise(setImmediate);
  await onMenu("home", app);
  reject(new Error("Unavailable"));
  await selecting;
  assert.equal(app.homeCount, 1);
  assert.equal((await api.startup({}, app, local)).message, "");
});

test("resetUndo clears WebView undo history for active site, commits, and Home", async () => {
  const app = mockApp();
  await init(app);
  const initialCount = app.resetUndoCount;
  await onMenu(`site:${caller.origin}`, app);
  assert.equal(api.resetUndo({}, app, caller), true);
  assert.equal(app.resetUndoCount, initialCount + 1);
  assert.throws(() => api.resetUndo({}, app, { win: "main", origin: "https://other.test" }));
  onNavigate({ kind: "commit", url: `${caller.origin}/chat` }, app);
  assert.equal(app.resetUndoCount, initialCount + 2);
  await onMenu("home", app);
  assert.equal(app.resetUndoCount, initialCount + 3);
});

test("Edit menu exposes standard role and Quit menu action calls app.quit", async () => {
  const app = mockApp();
  let chromeCalls = 0;
  let quitCalls = 0;
  app.setChrome = () => { chromeCalls++; };
  app.quit = () => { quitCalls++; };
  await init(app);
  const editMenu = app.menu.find((entry) => entry.role === "edit");
  assert.deepEqual(editMenu, { role: "edit", items: [{ role: "standard" }] });
  const chatItems = app.menu.find((entry) => entry.title === "Chat").items;
  const quitItem = chatItems.find((entry) => entry.id === "quit");
  onNavigate({ kind: "commit", url: `${caller.origin}/chat` }, app);
  if (process.platform === "linux") {
    assert.deepEqual(quitItem, { id: "quit", label: "Quit", key: "q" });
    assert.equal(chromeCalls, 0);
  } else {
    assert.equal(quitItem, undefined);
    assert.equal(chromeCalls, 1);
  }
  await onMenu("quit", app);
  assert.equal(quitCalls, 1);
});
