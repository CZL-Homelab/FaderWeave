// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#import <WebKit/WebKit.h>
#include <functional>
#include <string>
#include <string_view>

@class FWPage;

namespace fw::desktop {

// One fixed document from the embedded files, with a message channel. It has no
// server, file access, network access or browser permission.
class Page {
public:
    struct Events {
        // A JSON object, or a JSON string for a control message.
        std::function<void(const std::wstring&)> receive;
        std::function<void(bool)> ready; // Once only.
        std::function<void()> crashed;
        std::function<void(NSURL*)> link; // The user clicked a link to another site.
    };
    Page(NSString* path, WKWebsiteDataStore* store, Events events);
    ~Page();
    Page(const Page&) = delete;
    Page& operator=(const Page&) = delete;

    WKWebView* view() const { return web; }
    void begin();
    void send(std::wstring_view json);
    void sendText(const std::wstring& text);
    void run(NSString* script, void (^done)(id) = nil);

    static NSURL* address(NSString* path);
private:
    FWPage* const guard;
    WKWebView* const web;
};

// Decodes a JSON string. Returns an empty string for anything else.
std::wstring textMessage(const std::wstring& json);
} // namespace fw::desktop
