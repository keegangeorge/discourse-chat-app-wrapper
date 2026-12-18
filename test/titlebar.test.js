import assert from "node:assert/strict";
import test from "node:test";
import { readFileSync } from "node:fs";
import vm from "node:vm";

// Elements know their parent and answer matches()/closest() for the selectors inject.js uses.
function node(tag, { parent = null, attrs = {} } = {}) {
  const self = {
    tag, parent, attrs,
    matches: (list) => list.split(",").some((entry) => {
      const selector = entry.trim();
      if (selector.startsWith("[") && selector.endsWith("]")) return selector.slice(1, -1) in attrs;
      return selector === tag;
    }),
    closest(list) {
      for (let current = self; current; current = current.parent) if (current.matches(list)) return current;
      return null;
    },
  };
  return self;
}

async function loadChatPage() {
  const listeners = [];
  const created = [];
  const window = { addEventListener: (name, handler, capture = false) => listeners.push({ name, handler, capture }), dispatchEvent() {} };
  window.top = window;
  window.tiny = { win: { id: "main" }, api: { call: async () => true } };
  const createElement = () => {
    const element = { style: {}, attrs: {}, textContent: "", hidden: false, content: { textContent: "" },
      setAttribute(name, value) { this.attrs[name] = value; }, append() {}, prepend() {}, remove() {},
      querySelector: () => createElement(), attachShadow: () => ({ innerHTML: "", querySelector: () => createElement() }) };
    created.push(element);
    return element;
  };
  const context = vm.createContext({
    window, tiny: window.tiny, URL, console,
    Event: class {}, ResizeObserver: class { observe() {} disconnect() {} }, MutationObserver: class { observe() {} disconnect() {} },
    setTimeout: () => 0, clearTimeout() {},
    location: { protocol: "https:", origin: "https://dev.discourse.org", href: "https://dev.discourse.org/chat/c/general/1", pathname: "/chat/c/general/1", host: "dev.discourse.org" },
    document: {
      readyState: "complete",
      documentElement: { style: { setProperty() {} }, classList: { contains: () => false }, append() {}, hasAttribute: () => false, toggleAttribute() {} },
      head: { append() {} }, body: { prepend() {} },
      createElement, querySelector: () => null, querySelectorAll: () => [], addEventListener() {},
    },
  });
  await vm.runInContext(readFileSync(new URL("../src/inject.js", import.meta.url), "utf8"), context);
  return { listeners, created };
}

test("presses in drag regions cancel WebKit's selection while their controls keep working", async () => {
  const { listeners } = await loadChatPage();
  const guard = listeners.find((entry) => entry.name === "mousedown");
  assert.ok(guard, "inject.js guards mousedown");
  assert.equal(guard.capture, true);
  const region = node("div", { attrs: { "data-tiny-drag": "" } });
  const label = node("span", { parent: region });
  const control = node("button", { parent: region });
  const field = node("input", { parent: node("div", { parent: region, attrs: { "data-tiny-nodrag": "" } }) });
  const page = node("span", { parent: node("div") });
  const press = (target, overrides = {}) => {
    let prevented = false;
    guard.handler({ button: 0, detail: 1, target, preventDefault: () => { prevented = true; }, ...overrides });
    return prevented;
  };
  assert.equal(press(region), true);
  assert.equal(press(label), true);
  assert.equal(press(label, { detail: 2 }), true);
  assert.equal(press(label, { detail: 3 }), true);
  assert.equal(press(control), false);
  assert.equal(press(field), false);
  assert.equal(press(page), false);
  assert.equal(press(label, { button: 2 }), false);
});

test("the titlebar and chat navbar opt out of selection with the prefix WebKit honours", async () => {
  const { created } = await loadChatPage();
  const styles = created.find((element) => element.id === "dev-chat-poc-styles");
  assert.ok(styles, "injects the chat layout stylesheet");
  assert.match(styles.textContent, /#dev-chat-titlebar \{[^}]*-webkit-user-select: none; user-select: none;/);
  assert.match(styles.textContent, /\.c-navbar-container \{[^}]*-webkit-user-select: none;\s*user-select: none;/);
  const titlebar = created.find((element) => element.id === "dev-chat-titlebar");
  assert.ok(titlebar && "data-tiny-drag" in titlebar.attrs, "the titlebar remains a drag region");
});
