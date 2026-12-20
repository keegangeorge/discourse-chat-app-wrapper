import assert from "node:assert/strict";
import test from "node:test";
import { readFileSync } from "node:fs";
import vm from "node:vm";

test("injected links and Ember transitions open outside chat without navigating away", async () => {
  const listeners = {};
  const opened = [];
  const window = { addEventListener: (name, handler) => { listeners[name] = handler; } };
  window.top = window;
  window.tiny = { win: { id: "main" }, api: { call: async (name, payload) => { if (name !== "siteContext") opened.push({ name, ...payload }); } } };
  const context = vm.createContext({ window, tiny: window.tiny, URL, console, MutationObserver: class { observe() {} },
    location: { protocol: "https:", origin: "https://dev.discourse.org", href: "https://dev.discourse.org/chat/c/general/1", pathname: "/chat/c/general/1" },
    document: { createElement: () => ({}), readyState: "loading", addEventListener() {} },
  });
  const source = readFileSync(new URL("../src/inject.js", import.meta.url), "utf8");
  await vm.runInContext(source.replace(/\}\)\(\);\s*$/, "window.testConnectRouter = connectRouter; })();"), context);
  function click(href, button = 0) {
    let prevented = false;
    const anchor = { href, matches: () => true, hasAttribute: () => false };
    listeners[button ? "auxclick" : "click"]({ button, composedPath: () => [anchor],
      preventDefault: () => { prevented = true; }, stopImmediatePropagation() {} });
    return prevented;
  }
  assert.equal(click("https://dev.discourse.org/chat/c/other/2"), false);
  assert.equal(click("https://dev.discourse.org/t/topic/123"), true);
  assert.equal(click("https://example.com/chat", 1), true);
  assert.equal(click("https://dev.discourse.org/login"), true);
  assert.equal(opened.length, 3);
  assert.equal(opened.at(-1).name, "sessionExpired");
  const routerHandlers = {};
  const router = { on(name, handler) { routerHandlers[name] = handler; },
    urlFor(name, ...args) {
      assert.equal(name, "topic.fromParamsNear");
      assert.deepEqual(args.slice(0, -1), ["topic", "123", "4"]);
      return "/t/topic/123/4?test=1";
    } };
  window.testConnectRouter({ lookup: () => router });
  let aborted = false;
  routerHandlers.routeWillChange({ to: { name: "topic.fromParamsNear", params: { nearPost: "4" },
    parent: { params: { slug: "topic", id: "123" } } }, abort() { aborted = true; } });
  assert.ok(aborted);
  assert.equal(opened.at(-1).url, "https://dev.discourse.org/t/topic/123/4?test=1");
  const channelRoute = { name: "chat.channel" };
  const threadRoute = { name: "chat.channel.thread" };
  const callsBeforeRouteDidChange = opened.length;
  routerHandlers.routeDidChange({ from: null, to: channelRoute });
  routerHandlers.routeDidChange({ from: channelRoute, to: channelRoute });
  assert.equal(opened.length, callsBeforeRouteDidChange);
  routerHandlers.routeDidChange({ from: channelRoute, to: threadRoute });
  assert.equal(opened.length, callsBeforeRouteDidChange + 1);
  assert.equal(opened.at(-1).name, "resetUndo");
});

test("layout MutationObserver ignores high-frequency chat message and composer mutations when active", async () => {
  let chatActive = false;
  let bodyObserver;
  const scheduled16 = [];
  const noopEl = () => ({
    id: "",
    style: {},
    textContent: "",
    hidden: false,
    content: { textContent: "" },
    remove() {},
    setAttribute() {},
    append() {},
    prepend() {},
    attachShadow() { return { innerHTML: "", querySelector: () => noopEl() }; },
    querySelector: () => noopEl(),
  });
  const documentElement = {
    style: { setProperty() {} },
    classList: { contains: (cls) => cls === "has-full-page-chat" },
    append() {},
    hasAttribute: (name) => (name === "data-dev-chat-poc" ? chatActive : false),
    toggleAttribute(name, force) {
      if (name === "data-dev-chat-poc") chatActive = force ?? !chatActive;
    },
  };
  const body = { prepend() {} };
  const window = { addEventListener() {}, dispatchEvent() {} };
  window.top = window;
  window.tiny = { win: { id: "main" }, api: { call: async () => true } };
  const context = vm.createContext({
    window,
    tiny: window.tiny,
    URL,
    console,
    Event: class { constructor(type) { this.type = type; } },
    ResizeObserver: class { observe() {} disconnect() {} },
    MutationObserver: class {
      constructor(cb) { this.cb = cb; }
      observe(target) { if (target === body) bodyObserver = this.cb; }
      disconnect() {}
    },
    setTimeout: (fn, delay) => {
      if (delay === 16) scheduled16.push(fn);
      return scheduled16.length;
    },
    clearTimeout: () => {},
    location: { protocol: "https:", origin: "https://dev.discourse.org", href: "https://dev.discourse.org/chat/c/general/1", pathname: "/chat/c/general/1" },
    document: {
      readyState: "complete",
      documentElement,
      head: { append() {} },
      body,
      createElement: noopEl,
      querySelector: () => null,
      querySelectorAll: () => [],
      addEventListener() {},
    },
  });
  const source = readFileSync(new URL("../src/inject.js", import.meta.url), "utf8");
  await vm.runInContext(source, context);
  assert.ok(bodyObserver, "registers document.body MutationObserver");
  assert.equal(chatActive, true);

  bodyObserver([{ target: { closest: (sel) => (sel.includes(".chat-messages-container") ? {} : null) } }]);
  bodyObserver([{ target: { closest: (sel) => (sel.includes(".chat-composer") ? {} : null) } }]);
  assert.equal(scheduled16.length, 0);

  bodyObserver([{ target: {} }]);
  assert.equal(scheduled16.length, 1);
  scheduled16.shift()();

  bodyObserver([{ target: { closest: () => null } }]);
  assert.equal(scheduled16.length, 1);
  scheduled16.shift()();

  documentElement.toggleAttribute("data-dev-chat-poc", false);
  bodyObserver([{ target: { closest: () => ({}) } }]);
  assert.equal(scheduled16.length, 1);
});

test("card-trigger clicks stay in chat while modifier clicks and card-content links open externally", async () => {
  const listeners = {};
  const calls = [];
  const triggeredEvents = [];
  const window = {
    addEventListener: (name, handler) => { listeners[name] = handler; },
    Discourse: {
      __container__: {
        lookup(name) {
          if (name === "service:app-events") {
            return { trigger: (eventName) => triggeredEvents.push(eventName) };
          }
          return null;
        },
      },
    },
  };
  window.top = window;
  window.tiny = {
    win: { id: "main" },
    api: {
      call: async (name, payload) => {
        if (name !== "siteContext") calls.push({ name, ...payload });
      },
    },
  };
  const context = vm.createContext({
    window,
    tiny: window.tiny,
    URL,
    console,
    MutationObserver: class { observe() {} },
    location: {
      protocol: "https:",
      origin: "https://dev.discourse.org",
      href: "https://dev.discourse.org/chat/c/general/1",
      pathname: "/chat/c/general/1",
    },
    document: { createElement: () => ({}), readyState: "loading", addEventListener() {} },
  });
  const source = readFileSync(new URL("../src/inject.js", import.meta.url), "utf8");
  await vm.runInContext(source, context);

  function matchesSingle(node, selector) {
    if (selector === "a[href]") return node.tag === "a" && node.attrs.href !== undefined;
    if (selector.startsWith("#")) return node.id === selector.slice(1);
    if (selector.startsWith(".")) return node.classes.includes(selector.slice(1));
    if (selector.startsWith("[") && selector.endsWith("]")) {
      return node.attrs[selector.slice(1, -1)] !== undefined;
    }
    if (selector.startsWith("a.")) return node.tag === "a" && node.classes.includes(selector.slice(2));
    return false;
  }

  function makeNode({ tag = "div", id = "", classes = [], attrs = {}, parent = null } = {}) {
    const node = {
      tag,
      id,
      classes,
      attrs,
      href: attrs.href,
      parent,
      hasAttribute: (name) => attrs[name] !== undefined,
      getAttribute: (name) => (attrs[name] !== undefined ? attrs[name] : null),
      matches: (selectorList) => selectorList.split(",").some((s) => matchesSingle(node, s.trim())),
      closest: (selectorList) => {
        for (let cur = node; cur; cur = cur.parent) {
          if (cur.matches(selectorList)) return cur;
        }
        return null;
      },
    };
    return node;
  }

  function dispatch(type, anchor, overrides = {}) {
    let prevented = false;
    let stopped = false;
    listeners[type]({
      type,
      button: type === "auxclick" ? 1 : 0,
      metaKey: false,
      ctrlKey: false,
      shiftKey: false,
      altKey: false,
      composedPath: () => [anchor],
      preventDefault: () => { prevented = true; },
      stopImmediatePropagation: () => { stopped = true; },
      ...overrides,
    });
    return { prevented, stopped };
  }

  const mainOutlet = makeNode({ id: "main-outlet" });
  const modalContainer = makeNode({ classes: ["modal-container"] });
  const menuPortals = makeNode({ id: "d-menu-portals" });
  const chatDrawer = makeNode({ classes: ["chat-drawer-outlet"] });

  // 1. Plain primary left-click on user avatar in #main-outlet stays in chat.
  const avatarAnchor = makeNode({
    tag: "a",
    attrs: { href: "https://dev.discourse.org/u/alice", "data-user-card": "alice" },
    parent: mainOutlet,
  });
  assert.deepEqual(dispatch("click", avatarAnchor), { prevented: false, stopped: false });
  assert.equal(calls.length, 0);

  // 2. Group cards and mentions inside cardContainers stay in chat.
  const groupCard = makeNode({
    tag: "a",
    attrs: { href: "https://dev.discourse.org/g/team", "data-group-card": "team" },
    parent: mainOutlet,
  });
  const userMention = makeNode({
    tag: "a",
    classes: ["mention"],
    attrs: { href: "https://dev.discourse.org/u/alice" },
    parent: modalContainer,
  });
  const groupMention = makeNode({
    tag: "a",
    classes: ["mention-group"],
    attrs: { href: "https://dev.discourse.org/g/team" },
    parent: menuPortals,
  });
  const drawerAvatar = makeNode({
    tag: "a",
    attrs: { href: "https://dev.discourse.org/u/alice", "data-user-card": "alice" },
    parent: chatDrawer,
  });
  for (const el of [groupCard, userMention, groupMention, drawerAvatar]) {
    assert.deepEqual(dispatch("click", el), { prevented: false, stopped: false });
  }
  assert.equal(calls.length, 0);

  // 3. Modifier clicks, target="_blank", and auxclick open externally.
  for (const mod of ["metaKey", "ctrlKey", "shiftKey", "altKey"]) {
    assert.deepEqual(dispatch("click", avatarAnchor, { [mod]: true }), { prevented: true, stopped: true });
  }
  const blankTargetAvatar = makeNode({
    tag: "a",
    attrs: { href: "https://dev.discourse.org/u/alice", "data-user-card": "alice", target: "_blank" },
    parent: mainOutlet,
  });
  assert.deepEqual(dispatch("click", blankTargetAvatar), { prevented: true, stopped: true });
  assert.deepEqual(dispatch("auxclick", avatarAnchor), { prevented: true, stopped: true });
  assert.equal(calls.length, 6);
  assert.ok(calls.every((c) => c.name === "openBrowser" && c.url === "https://dev.discourse.org/u/alice"));

  // 4. Links inside an open .card-content open externally and close the card.
  calls.length = 0;
  const cardContent = makeNode({ classes: ["card-content"], parent: menuPortals });
  const profileLink = makeNode({
    tag: "a",
    classes: ["user-profile-link"],
    attrs: { href: "https://dev.discourse.org/u/alice" },
    parent: cardContent,
  });
  const bioMention = makeNode({
    tag: "a",
    classes: ["mention"],
    attrs: { href: "https://dev.discourse.org/u/bob" },
    parent: cardContent,
  });
  const nestedCardAttr = makeNode({
    tag: "a",
    attrs: { href: "https://dev.discourse.org/u/carol", "data-user-card": "carol" },
    parent: cardContent,
  });
  for (const el of [profileLink, bioMention, nestedCardAttr]) {
    assert.deepEqual(dispatch("click", el), { prevented: true, stopped: true });
  }
  assert.deepEqual(calls, [
    { name: "openBrowser", url: "https://dev.discourse.org/u/alice" },
    { name: "openBrowser", url: "https://dev.discourse.org/u/bob" },
    { name: "openBrowser", url: "https://dev.discourse.org/u/carol" },
  ]);
  assert.deepEqual(triggeredEvents, ["card:close", "card:close", "card:close"]);

  // 5. Empty card attr, outside cardContainers, external origin, and auth paths are prevented.
  calls.length = 0;
  triggeredEvents.length = 0;
  const emptyCardAttr = makeNode({
    tag: "a",
    attrs: { href: "https://dev.discourse.org/u/alice", "data-user-card": "" },
    parent: mainOutlet,
  });
  const outsideContainers = makeNode({
    tag: "a",
    attrs: { href: "https://dev.discourse.org/u/alice", "data-user-card": "alice" },
    parent: makeNode({ id: "outside" }),
  });
  const externalOrigin = makeNode({
    tag: "a",
    attrs: { href: "https://example.com/u/alice", "data-user-card": "alice" },
    parent: mainOutlet,
  });
  for (const el of [emptyCardAttr, outsideContainers, externalOrigin]) {
    assert.deepEqual(dispatch("click", el), { prevented: true, stopped: true });
  }
  assert.deepEqual(calls, [
    { name: "openBrowser", url: "https://dev.discourse.org/u/alice" },
    { name: "openBrowser", url: "https://dev.discourse.org/u/alice" },
    { name: "openBrowser", url: "https://example.com/u/alice" },
  ]);
  assert.equal(triggeredEvents.length, 0);

  // Auth paths on same origin still trigger sessionExpired.
  calls.length = 0;
  const authCardLink = makeNode({
    tag: "a",
    attrs: { href: "https://dev.discourse.org/u/password-reset", "data-user-card": "alice" },
    parent: mainOutlet,
  });
  assert.deepEqual(dispatch("click", authCardLink), { prevented: true, stopped: true });
  assert.deepEqual(calls, [{ name: "sessionExpired" }]);
});

test("Linux injection omits macOS titlebar and traffic-light padding while routing links", async () => {
  const listeners = {};
  const opened = [];
  const appendedStyles = [];
  const prepended = [];
  const navbarAttrs = [];
  const noopEl = () => ({
    id: "",
    style: {},
    textContent: "",
    hidden: false,
    content: { textContent: "" },
    remove() {},
    setAttribute() {},
    append() {},
    prepend() {},
    attachShadow() { return { innerHTML: "", querySelector: () => noopEl() }; },
    querySelector: () => noopEl(),
  });
  const documentElement = {
    style: { setProperty() {} },
    classList: { contains: (cls) => cls === "has-full-page-chat" },
    append() {},
    hasAttribute: () => false,
    toggleAttribute() {},
  };
  const window = { addEventListener: (name, handler) => { listeners[name] = handler; }, dispatchEvent() {} };
  window.top = window;
  window.tiny = {
    win: { id: "main" },
    system: { isLinux: () => true },
    api: { call: async (name, payload) => { if (name !== "siteContext") opened.push({ name, ...payload }); } },
  };
  const navbar = { toggleAttribute: (name, value) => navbarAttrs.push({ name, value }) };
  const context = vm.createContext({
    window,
    tiny: window.tiny,
    URL,
    console,
    Event: class { constructor(type) { this.type = type; } },
    ResizeObserver: class { observe() {} disconnect() {} },
    MutationObserver: class { observe() {} disconnect() {} },
    setTimeout: () => 1,
    clearTimeout() {},
    location: { protocol: "https:", origin: "https://dev.discourse.org", href: "https://dev.discourse.org/chat/c/general/1", pathname: "/chat/c/general/1" },
    document: {
      readyState: "complete",
      documentElement,
      head: { append: (el) => appendedStyles.push(el) },
      body: { prepend: (el) => prepended.push(el) },
      createElement: noopEl,
      querySelector: () => null,
      querySelectorAll: (sel) => (sel === ".c-navbar-container" ? [navbar] : []),
      addEventListener() {},
    },
  });
  const source = readFileSync(new URL("../src/inject.js", import.meta.url), "utf8");
  await vm.runInContext(source, context);
  assert.equal(prepended.length, 0);
  assert.equal(navbarAttrs.length, 0);
  assert.equal(appendedStyles.length, 1);
  assert.match(appendedStyles[0].textContent, /--dev-chat-toolbar-height:\s*0px/);
  assert.doesNotMatch(appendedStyles[0].textContent, /#dev-chat-titlebar/);
  assert.doesNotMatch(appendedStyles[0].textContent, /padding-left:\s*88px/);

  let prevented = false;
  const anchor = { href: "https://example.com/outside", matches: () => true, hasAttribute: () => false };
  listeners.click({ button: 0, composedPath: () => [anchor],
    preventDefault: () => { prevented = true; }, stopImmediatePropagation() {} });
  assert.equal(prevented, true);
  assert.equal(opened.at(-1).name, "openBrowser");
});
