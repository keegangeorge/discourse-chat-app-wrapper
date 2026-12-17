#import <AppKit/AppKit.h>
#import <WebKit/WebKit.h>
#include <cassert>

using webview_t = void *;
static const int WEBVIEW_NATIVE_HANDLE_KIND_BROWSER_CONTROLLER = 1;
static id g_test_webview = nil;
static void *webview_get_native_handle(webview_t, int kind) {
  return kind == WEBVIEW_NATIVE_HANDLE_KIND_BROWSER_CONTROLLER
             ? (void *)g_test_webview
             : nullptr;
}

#include "../native/chat-webview.inc"

@interface WKPreferences (TestFeatureInspection)
+ (NSArray *)_features;
- (BOOL)_isEnabledForFeature:(id)feature;
@end

@protocol TestWebKitFeature
- (NSString *)key;
@end

@interface TestUndoTarget : NSObject
- (void)noop:(id)sender;
@end

@implementation TestUndoTarget
- (void)noop:(id)sender {
  (void)sender;
}
@end

int main() {
  @autoreleasepool {
    [NSApplication sharedApplication];

    WKWebViewConfiguration *config = [[WKWebViewConfiguration alloc] init];
    NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 200)
                                                   styleMask:NSWindowStyleMaskTitled
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    WKWebView *wv = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 200, 200)
                                       configuration:config];
    [window.contentView addSubview:wv];

    id textRecognitionFeature = nil;
    BOOL initialTextRecognition = NO;
    WKPreferences *prefs = wv.configuration.preferences;
    if ([WKPreferences respondsToSelector:@selector(_features)] &&
        [prefs respondsToSelector:@selector(_isEnabledForFeature:)]) {
      for (id<TestWebKitFeature> feature in [WKPreferences _features]) {
        if ([(id)feature respondsToSelector:@selector(key)] &&
            [feature.key isEqualToString:@"TextRecognitionInVideosEnabled"]) {
          textRecognitionFeature = feature;
          initialTextRecognition = [prefs _isEnabledForFeature:feature];
          break;
        }
      }
    }

    NSUndoManager *undo = wv.undoManager;
    if (!undo)
      undo = wv.window.undoManager;
    assert(undo != nil);
    assert(undo.levelsOfUndo == 0);

    chat_configure_webview(wv);
    assert(undo.levelsOfUndo == kChatUndoLimit);
    if (textRecognitionFeature) {
      assert([wv.configuration.preferences _isEnabledForFeature:textRecognitionFeature] == initialTextRecognition);
    }

    TestUndoTarget *target = [[TestUndoTarget alloc] init];
    undo.groupsByEvent = NO;
    for (int i = 0; i < 75; i++) {
      [undo beginUndoGrouping];
      [undo registerUndoWithTarget:target selector:@selector(noop:) object:nil];
      [undo endUndoGrouping];
    }

    int undone = 0;
    while (undo.canUndo) {
      [undo undo];
      undone++;
    }
    assert(undone == (int)kChatUndoLimit);

    [undo beginUndoGrouping];
    [undo registerUndoWithTarget:target selector:@selector(noop:) object:nil];
    [undo endUndoGrouping];
    assert(undo.canUndo);

    g_test_webview = wv;
    do_chat_reset_undo(nullptr, nullptr);
    assert(!undo.canUndo);
    assert(!undo.canRedo);
    assert(undo.levelsOfUndo == kChatUndoLimit);

    // Must not crash on nil or detached webviews, and must still clamp+clear once attached.
    chat_configure_webview(nil);
    WKWebView *unattached = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)
                                               configuration:config];
    chat_configure_webview(unattached);
    NSWindow *window2 = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 100, 100)
                                                    styleMask:NSWindowStyleMaskTitled
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
    [window2.contentView addSubview:unattached];
    NSUndoManager *undo2 = unattached.undoManager;
    if (!undo2)
      undo2 = unattached.window.undoManager;
    assert(undo2 != nil);
    [undo2 beginUndoGrouping];
    [undo2 registerUndoWithTarget:target selector:@selector(noop:) object:nil];
    [undo2 endUndoGrouping];
    chat_reset_undo(unattached);
    assert(!undo2.canUndo);
    assert(undo2.levelsOfUndo == kChatUndoLimit);

    [target release];
    [unattached release];
    [window2 close];
    [wv release];
    [window close];
    [config release];
  }
  printf("Native webview checks passed (4 scenarios)\n");
  return 0;
}
