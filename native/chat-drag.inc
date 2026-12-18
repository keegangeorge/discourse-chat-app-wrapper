// Window drags started from the page (data-tiny-drag regions). TinyJS 0.42.3
// hands [NSApp currentEvent] to performWindowDragWithEvent:, but win.startDrag
// reaches the launcher asynchronously, after a trackpad press has already been
// followed by pressure, gesture and drag events, so the event type check in
// do_dragwin fails and the drag silently never starts. Remember the press
// itself instead, as TinyJS does since 0.66.2 (tarwin/tinyjsapp#92). The same
// race exists in do_dragout (startDrag({ files })); this app never drags files
// out, so that path is left as upstream shipped it.
#import <objc/runtime.h>

static NSEvent *g_chat_last_mouse_down = nil;

// Remembers a left mouse-down until its mouse-up. The button state consulted in
// chat_drag_press is system-wide, so a press kept past its release could hand
// the window to a drag happening in another application.
static void chat_track_mouse_event(NSEvent *event) {
  if (!event)
    return;
  if (event.type != NSEventTypeLeftMouseDown && event.type != NSEventTypeLeftMouseUp)
    return;
  [g_chat_last_mouse_down release];
  g_chat_last_mouse_down = event.type == NSEventTypeLeftMouseDown ? [event retain] : nil;
}

// The press a drag of `window` starts from: the event AppKit is dispatching
// while it is still that press or its drag, otherwise the remembered press that
// landed in this window. nil while the left button is up, so a startDrag() from
// a click handler or a stray call still does nothing.
static NSEvent *chat_drag_press(NSWindow *window, NSEvent *current, bool leftButtonHeld) {
  if (!window || !leftButtonHeld)
    return nil;
  if (current && current.window == window &&
      (current.type == NSEventTypeLeftMouseDown || current.type == NSEventTypeLeftMouseDragged))
    return current;
  return g_chat_last_mouse_down && g_chat_last_mouse_down.window == window ? g_chat_last_mouse_down : nil;
}

static NSEvent *chat_live_press(NSWindow *window) {
  return chat_drag_press(window, [NSApp currentEvent], ([NSEvent pressedMouseButtons] & 1) != 0);
}

typedef void (*ChatSendEventIMP)(id, SEL, NSEvent *);
static ChatSendEventIMP g_chat_original_sendEvent = nullptr;

static void chat_sendEvent(id self, SEL command, NSEvent *event) {
  chat_track_mouse_event(event);
  if (g_chat_original_sendEvent)
    g_chat_original_sendEvent(self, command, event);
}

// Hooks NSApplication's event dispatch once, before the window can take a
// click. Every event still reaches the original implementation.
static void chat_install_mouse_down_cache() {
  if (g_chat_original_sendEvent)
    return;
  Method method = class_getInstanceMethod([NSApplication class], @selector(sendEvent:));
  if (!method)
    return;
  g_chat_original_sendEvent = (ChatSendEventIMP)method_setImplementation(method, (IMP)chat_sendEvent);
}
