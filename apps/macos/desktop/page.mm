// SPDX-License-Identifier: AGPL-3.0-only
#include "page.hpp"
#include "assets.hpp"
#include "json.hpp"
#include "text.hpp"
#include <utility>

namespace {
struct Span { const char *first, *last; };
NSString* const scheme = @"faderweave";
constexpr unsigned firstAsset = 101;

// Runs before any module of the page.
NSString* const adapter = @R"JS((() => {
  const host = new EventTarget();
  const link = window.webkit.messageHandlers.host;
  host.platform = 'macos';
  host.postMessage = data => link.postMessage(JSON.stringify(data));
  host.deliver = text => host.dispatchEvent(new MessageEvent('message',{data:JSON.parse(text)}));
  Object.defineProperty(window,'faderweave',{value:host});
})())JS";
} // namespace
extern "C" const Span fw_bundle[];

@interface FWPage : NSObject <WKNavigationDelegate, WKScriptMessageHandler, WKUIDelegate, WKURLSchemeHandler>
@end

@implementation FWPage {
@public
    fw::desktop::Page::Events events;
    NSURL* home;
    BOOL navigated, loaded;
}
- (void)finish:(BOOL)ok {
    if (std::exchange(loaded, YES) || !events.ready) return;
    events.ready(ok);
}

- (void)webView:(WKWebView*)view startURLSchemeTask:(id<WKURLSchemeTask>)task {
    NSURLRequest* request = task.request;
    if ([request.HTTPMethod isEqualToString:@"GET"]) for (const auto& entry : bundle) {
        if (![request.URL isEqual:fw::desktop::Page::address(fw::native(entry.path))]) continue;
        const auto& bytes = fw_bundle[entry.id - firstAsset];
        NSData* data = [NSData dataWithBytesNoCopy:const_cast<char*>(bytes.first)
                                            length:static_cast<NSUInteger>(bytes.last - bytes.first) freeWhenDone:NO];
        [task didReceiveResponse:[[NSHTTPURLResponse alloc] initWithURL:request.URL statusCode:200 HTTPVersion:@"HTTP/1.1" headerFields:@{
            @"Content-Type": [fw::native(entry.mime) stringByAppendingString:@"; charset=utf-8"],
            @"Content-Length": @(data.length).stringValue,
            @"Cache-Control": @"no-store",
            @"X-Content-Type-Options": @"nosniff",
            @"Referrer-Policy": @"no-referrer",
            @"Permissions-Policy": @"camera=(), microphone=(), geolocation=(), display-capture=()",
            @"Content-Security-Policy": @"default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; "
                "connect-src 'self'; frame-ancestors 'none'; object-src 'none'; base-uri 'none'; form-action 'none'"
        }]];
        [task didReceiveData:data];
        [task didFinish];
        return;
    }
    [task didFailWithError:[NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorFileDoesNotExist userInfo:nil]];
}
- (void)webView:(WKWebView*)view stopURLSchemeTask:(id<WKURLSchemeTask>)task {}

- (void)userContentController:(WKUserContentController*)controller didReceiveScriptMessage:(WKScriptMessage*)message {
    if (!message.frameInfo.mainFrame || ![message.body isKindOfClass:NSString.class] || !events.receive) return;
    events.receive(fw::wide(message.body));
}

- (void)webView:(WKWebView*)view decidePolicyForNavigationAction:(WKNavigationAction*)action
                                                 decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    if (!action.targetFrame) return decide(WKNavigationActionPolicyAllow); // A new window, decided below.
    const BOOL first = !navigated && action.targetFrame.mainFrame && [action.request.URL isEqual:home];
    navigated |= first;
    decide(first ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}
- (WKWebView*)webView:(WKWebView*)view createWebViewWithConfiguration:(WKWebViewConfiguration*)configuration
                                               forNavigationAction:(WKNavigationAction*)action
                                                    windowFeatures:(WKWindowFeatures*)features {
    if (action.navigationType == WKNavigationTypeLinkActivated && events.link) events.link(action.request.URL);
    return nil;
}
- (void)webView:(WKWebView*)view didFinishNavigation:(WKNavigation*)navigation { [self finish:YES]; }
- (void)webView:(WKWebView*)view didFailNavigation:(WKNavigation*)navigation withError:(NSError*)error { [self finish:NO]; }
- (void)webView:(WKWebView*)view didFailProvisionalNavigation:(WKNavigation*)navigation withError:(NSError*)error { [self finish:NO]; }
- (void)webViewWebContentProcessDidTerminate:(WKWebView*)view { if (events.crashed) events.crashed(); }

- (void)webView:(WKWebView*)view requestMediaCapturePermissionForOrigin:(WKSecurityOrigin*)origin
    initiatedByFrame:(WKFrameInfo*)frame type:(WKMediaCaptureType)type
     decisionHandler:(void (^)(WKPermissionDecision))decide { decide(WKPermissionDecisionDeny); }
// Preset import. The page receives only the files that the user picks.
- (void)webView:(WKWebView*)view runOpenPanelWithParameters:(WKOpenPanelParameters*)parameters
    initiatedByFrame:(WKFrameInfo*)frame completionHandler:(void (^)(NSArray<NSURL*>*))done {
    if (!view.window.visible) return done(nil);
    NSOpenPanel* panel = NSOpenPanel.openPanel;
    panel.allowsMultipleSelection = parameters.allowsMultipleSelection;
    [panel beginSheetModalForWindow:view.window completionHandler:^(NSModalResponse answer) {
        done(answer == NSModalResponseOK ? panel.URLs : nil);
    }];
}
@end

// No browser menu, and no page drops.
@interface FWWebView : WKWebView
@end
@implementation FWWebView
- (void)willOpenMenu:(NSMenu*)menu withEvent:(NSEvent*)event { [menu removeAllItems]; }
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender { return NSDragOperationNone; }
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender { return NSDragOperationNone; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender { return NO; }
@end

namespace fw::desktop {
namespace {
WKWebView* create(FWPage* guard, WKWebsiteDataStore* store) {
    WKWebViewConfiguration* setup = [[WKWebViewConfiguration alloc] init];
    setup.websiteDataStore = store;
    [setup setURLSchemeHandler:guard forURLScheme:scheme];
    [setup.userContentController addScriptMessageHandler:guard name:@"host"];
    [setup.userContentController addUserScript:[[WKUserScript alloc] initWithSource:adapter
        injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
    setup.preferences.javaScriptCanOpenWindowsAutomatically = NO;
    // Mute shortcuts must be confirmed even while the window is minimized.
    setup.preferences.inactiveSchedulingPolicy = WKInactiveSchedulingPolicyNone;
    WKWebView* view = [[FWWebView alloc] initWithFrame:NSMakeRect(0, 0, 800, 600) configuration:setup];
    view.navigationDelegate = guard;
    view.UIDelegate = guard;
    view.allowsLinkPreview = NO;
    view.underPageBackgroundColor = [NSColor colorWithSRGBRed:16 / 255. green:18 / 255. blue:20 / 255. alpha:1];
    return view;
}
} // namespace

std::wstring textMessage(const std::wstring& json) {
    if (!json.starts_with(L'"')) return {};
    try { return json::Value::parse(json).string(); }
    catch (...) { return {}; }
}

NSURL* Page::address(NSString* path) {
    return [NSURL URLWithString:[NSString stringWithFormat:@"%@://studio%@", scheme, path]];
}

Page::Page(NSString* path, WKWebsiteDataStore* store, Events handlers)
    : guard([[FWPage alloc] init]), web(create(guard, store)) {
    guard->events = std::move(handlers);
    guard->home = address(path);
}
Page::~Page() {
    guard->events = {};
    [web stopLoading];
    web.navigationDelegate = nil;
    web.UIDelegate = nil;
    [web.configuration.userContentController removeAllScriptMessageHandlers];
    [web removeFromSuperview];
}
void Page::begin() { [web loadRequest:[NSURLRequest requestWithURL:guard->home]]; }
void Page::send(std::wstring_view json) {
    [web callAsyncJavaScript:@"faderweave.deliver(text)" arguments:@{@"text": native(json)}
                     inFrame:nil inContentWorld:WKContentWorld.pageWorld completionHandler:nil];
}
void Page::sendText(const std::wstring& text) { send(json::Value(text).text()); }
void Page::run(NSString* script, void (^done)(id)) {
    [web evaluateJavaScript:script completionHandler:^(id value, NSError*) { if (done) done(value); }];
}
} // namespace fw::desktop
