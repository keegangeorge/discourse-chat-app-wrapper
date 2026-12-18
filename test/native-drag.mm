#import <AppKit/AppKit.h>
#include <cassert>
#include <cstdio>

#include "../native/chat-drag.inc"

static NSEvent *mouse_event(NSEventType type, NSWindow *window) {
  return [NSEvent mouseEventWithType:type
                            location:NSMakePoint(40, 20)
                       modifierFlags:0
                           timestamp:0
                        windowNumber:window ? window.windowNumber : 0
                             context:nil
                         eventNumber:1
                          clickCount:1
                            pressure:1];
}

static NSWindow *make_window() {
  return [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
                                     styleMask:NSWindowStyleMaskTitled
                                       backing:NSBackingStoreBuffered
                                         defer:NO];
}

int main() {
  @autoreleasepool {
    [NSApplication sharedApplication];
    NSWindow *window = make_window();
    NSWindow *other = make_window();
    NSEvent *press = mouse_event(NSEventTypeLeftMouseDown, window);
    NSEvent *drag = mouse_event(NSEventTypeLeftMouseDragged, window);
    // Stands in for the pressure, gesture and scroll events a trackpad sends
    // between the press and the launcher receiving win.startDrag.
    NSEvent *later = mouse_event(NSEventTypeMouseMoved, window);
    NSEvent *otherPress = mouse_event(NSEventTypeLeftMouseDown, other);

    // 1. The press or drag AppKit is dispatching is used while it is current.
    assert(chat_drag_press(window, press, true) == press);
    assert(chat_drag_press(window, drag, true) == drag);

    // 2. Without a remembered press, a later event starts nothing (0.42.3 behaviour).
    assert(chat_drag_press(window, later, true) == nil);

    // 3. The remembered press stands in once later events have replaced it (#92).
    chat_track_mouse_event(press);
    assert(chat_drag_press(window, later, true) == press);
    assert(chat_drag_press(window, nil, true) == press);
    chat_track_mouse_event(later);
    assert(chat_drag_press(window, later, true) == press);

    // 4. Only a press that landed in this window drags it.
    assert(chat_drag_press(other, later, true) == nil);
    assert(chat_drag_press(other, otherPress, true) == otherPress);
    assert(chat_drag_press(window, otherPress, true) == press);

    // 5. Nothing to drag from while the button is up, whatever is remembered.
    assert(chat_drag_press(window, press, false) == nil);
    assert(chat_drag_press(window, later, false) == nil);
    assert(chat_drag_press(nil, press, true) == nil);

    // 6. Releasing the button forgets the press.
    chat_track_mouse_event(mouse_event(NSEventTypeLeftMouseUp, window));
    assert(chat_drag_press(window, later, true) == nil);

    // 7. The hook records presses from NSApplication's dispatch and installs once.
    chat_install_mouse_down_cache();
    ChatSendEventIMP original = g_chat_original_sendEvent;
    assert(original != nullptr);
    assert([NSApp methodForSelector:@selector(sendEvent:)] == (IMP)chat_sendEvent);
    chat_install_mouse_down_cache();
    assert(g_chat_original_sendEvent == original);
    NSEvent *windowless = mouse_event(NSEventTypeLeftMouseDown, nil);
    [NSApp sendEvent:windowless];
    assert(g_chat_last_mouse_down == windowless);
    [NSApp sendEvent:mouse_event(NSEventTypeLeftMouseUp, nil)];
    assert(g_chat_last_mouse_down == nil);

    // 8. The live check consults the real button state; no button is held here.
    chat_track_mouse_event(press);
    if (([NSEvent pressedMouseButtons] & 1) == 0)
      assert(chat_live_press(window) == nil);
    chat_track_mouse_event(mouse_event(NSEventTypeLeftMouseUp, window));

    [window close];
    [other close];
  }
  printf("Native drag checks passed (8 scenarios)\n");
  return 0;
}
