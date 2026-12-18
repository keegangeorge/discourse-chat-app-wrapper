from pathlib import Path
import sys

source = Path(sys.argv[1])
text = source.read_text()
anchor = 'static void tiny_apply_web_delegates(WKWebView *wv) {'
assert text.count(anchor) == 1
text = text.replace(anchor, '#include "chat-webview.inc"\n\n' + anchor + '\n  chat_configure_webview(wv);')
anchor = '// --- on-device AI: FoundationModels'
assert text.count(anchor) == 1
text = text.replace(anchor, '#include "chat-session.inc"\n\n' + anchor)
# Window drags from data-tiny-drag regions start from the remembered press,
# not from whichever event AppKit happens to be dispatching (chat-drag.inc).
anchor = 'static void do_dragwin(webview_t w, void *arg) {'
assert text.count(anchor) == 1
text = text.replace(anchor, '#include "chat-drag.inc"\n\n' + anchor)
anchor = '''  NSEvent *ev = [NSApp currentEvent];
  // performWindowDragWithEvent: wants a live mouse-down. A startDrag() that
  // reaches here from anything else (a click handler, a stray call) would
  // raise rather than no-op, so check before handing it over.
  bool mouse_ok = ev && (ev.type == NSEventTypeLeftMouseDown ||
                         ev.type == NSEventTypeLeftMouseDragged);
  if (win && mouse_ok) {
'''
assert text.count(anchor) == 1
text = text.replace(anchor, '''  // The press this drag started from, or nil once the button is up (chat-drag.inc).
  NSEvent *ev = chat_live_press(win);
  if (win && ev) {
''')
# Like upstream, the press cache goes live before webview_create so no window
# can take a click the cache has not seen.
anchor = '  install_notif_delegate();\n'
assert text.count(anchor) == 1
text = text.replace(anchor, anchor + '  chat_install_mouse_down_cache();\n')
anchor = '      } else if (line == "RELOAD") {'
assert text.count(anchor) == 1
text = text.replace(anchor, '''      } else if (line == "CHATHOME") {
        webview_dispatch(g_w, do_chat_home, nullptr);
      } else if (line == "CHATRESETUNDO") {
        webview_dispatch(g_w, do_chat_reset_undo, nullptr);
      } else if (line.rfind("CHATCLEAR ", 0) == 0) {
        webview_dispatch(g_w, do_chat_clear, new std::string(line.substr(10)));
      } else if (line.rfind("CHATSESSION ", 0) == 0) {
        size_t sp = line.find(' ', 12);
        if (sp == std::string::npos) continue;
        std::vector<std::string> p = split_tabs(line.substr(sp + 1));
        webview_dispatch(g_w, do_chat_session, new ChatSessionArgs{
          line.substr(12, sp - 12), p.size() > 0 ? p[0] : "", p.size() > 1 ? p[1] : "", p.size() > 2 ? p[2] : "check"});
''' + anchor)
anchor = 'static void build_bar(MacBar &mb) {'
assert text.count(anchor) == 1
text = text.replace(anchor, '#include "chat-updater.inc"\n\n' + anchor)
anchor = '    // `MENUROLE app` + ITEMs:'
assert text.count(anchor) == 1
text = text.replace(anchor, '    chat_add_update_menu(appMenu);\n\n' + anchor)
anchor = '    NSMenuItem *quit ='
assert text.count(anchor) == 1
text = text.replace(anchor, '''    NSMenuItem *hide =
        [[NSMenuItem alloc] initWithTitle:ns("Hide " + g_app_name)
                                   action:@selector(hide:)
                            keyEquivalent:@"h"];
    hide.target = NSApp;
    hide.keyEquivalentModifierMask = NSEventModifierFlagCommand;
    [appMenu addItem:hide];
    [appMenu addItem:[NSMenuItem separatorItem]];

''' + anchor)
anchor = '  // Default menu bar (About/Quit + Edit); custom menus replace it via MENUEND.'
assert text.count(anchor) == 1
text = text.replace(anchor, '  chat_start_updater();\n\n' + anchor)
source.write_text(text)
bridge = Path('.runtime/runtime/bridge.js')
text = bridge.read_text()
# Replace the complete app-specific block when updating an existing patch.
start = text.find("    chatHome() {")
if start != -1:
    end = text.index("    async reload(newHtml) {", start)
    text = text[:start] + text[end:]
anchor = '    async reload(newHtml) {'
assert text.count(anchor) == 1
text = text.replace(anchor, """    chatHome() { send('CHATHOME'); },
    chatResetUndo() { send('CHATRESETUNDO'); },
    chatSession(origin, token = '', operation = 'check') { return ask('CHATSESSION', [one(origin), one(token), one(operation)].join(String.fromCharCode(9))); },
    chatClearSessions() { return ask('CHATCLEAR'); },
""" + anchor)
bridge.write_text(text)
