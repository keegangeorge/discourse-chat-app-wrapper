"""Patch pinned TinyJS launcher sources and bridge.js for macOS or Linux."""
import argparse
from pathlib import Path


def patch_macos(text):
    anchor = 'static void tiny_apply_web_delegates(WKWebView *wv) {'
    assert text.count(anchor) == 1
    text = text.replace(anchor, '#include "chat-webview.inc"\n\n' + anchor + '\n  chat_configure_webview(wv);')
    anchor = '// --- on-device AI: FoundationModels'
    assert text.count(anchor) == 1
    text = text.replace(anchor, '#include "chat-session.inc"\n\n' + anchor)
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
    return text


def patch_linux(text):
    anchor = 'static void handle_line(const std::string& line);'
    assert text.count(anchor) == 1
    text = text.replace(anchor, '#include "chat-session-linux.inc"\n\n' + anchor)
    anchor = '  if (line == "RELOAD") { webkit_web_view_reload_bypass_cache(g_wv); return; }'
    assert text.count(anchor) == 1
    text = text.replace(anchor, '''  if (line == "CHATHOME") { do_chat_home(); return; }
  if (line == "CHATRESETUNDO") { do_chat_reset_undo(); return; }
  if (line.rfind("CHATCLEAR ", 0) == 0) { do_chat_clear(line.substr(10)); return; }
  if (line.rfind("CHATSESSION ", 0) == 0) {
    size_t sp = line.find(' ', 12);
    if (sp == std::string::npos) return;
    auto p = split_tabs(line.substr(sp + 1));
    do_chat_session(line.substr(12, sp - 12), tab_field(p, 0), tab_field(p, 1),
                    p.size() > 2 ? tab_field(p, 2) : "check");
    return;
  }
''' + anchor)
    anchor = '  // tiny-media:// proxy scheme must be registered on the default context'
    assert text.count(anchor) == 1
    text = text.replace(anchor, '  chat_configure_cookies(webkit_web_context_get_default());\n\n' + anchor)
    # Upstream TinyJS v0.42.3 references g_indicator outside TINYJS_APPINDICATOR.
    anchor = '  if (g_accessory || g_indicator) return true;'
    assert text.count(anchor) == 1
    text = text.replace(anchor, '''#ifdef TINYJS_APPINDICATOR
  if (g_accessory || g_indicator) return true;
#else
  if (g_accessory) return true;
#endif''')
    return text


def patch_bridge(bridge_path):
    text = bridge_path.read_text()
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
    desktop_orig = '    if (IS_LINUX && haveInstancePipe) {'
    desktop_prev = '    if (IS_LINUX && haveInstancePipe && !tjs.env.APPIMAGE) {'
    desktop_new = "    if (IS_LINUX && haveInstancePipe && !tjs.env.APPIMAGE && !tjs.exePath.startsWith('/usr/')) {"
    if desktop_new not in text:
        if desktop_prev in text:
            assert text.count(desktop_prev) == 1
            text = text.replace(desktop_prev, desktop_new)
        else:
            assert text.count(desktop_orig) == 1
            text = text.replace(desktop_orig, desktop_new)
    bridge_path.write_text(text)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform", choices=["macos", "linux"],
                        help="Target launcher platform (auto-detected from filename if omitted)")
    parser.add_argument("source", type=Path, help="Launcher C++/ObjC++ source file to patch")
    args = parser.parse_args()

    platform = args.platform
    if not platform:
        if "linux" in args.source.name:
            platform = "linux"
        else:
            platform = "macos"

    text = args.source.read_text()
    if platform == "linux":
        text = patch_linux(text)
    else:
        text = patch_macos(text)
    args.source.write_text(text)

    patch_bridge(Path(".runtime/runtime/bridge.js"))


if __name__ == "__main__":
    main()
