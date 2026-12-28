// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineUrlRequestInterceptor>
#include <QWebEngineUrlSchemeHandler>
#include <functional>

namespace fw::desktop {

// Serves the closed set of embedded files. There is no server and no file access.
class Resources final : public QWebEngineUrlSchemeHandler {
public:
    using QWebEngineUrlSchemeHandler::QWebEngineUrlSchemeHandler;
    static void registerScheme(); // Before QApplication.
    void requestStarted(QWebEngineUrlRequestJob* job) override;
};

// Everything except the embedded files is refused before it reaches the network.
class Offline final : public QWebEngineUrlRequestInterceptor {
public:
    using QWebEngineUrlRequestInterceptor::QWebEngineUrlRequestInterceptor;
    void interceptRequest(QWebEngineUrlRequestInfo& info) override;
};

// The only object a page can reach. It passes text and nothing else.
class Channel final : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
public slots:
    void post(const QString& json) { emit posted(json); }
signals:
    void posted(const QString& json);
    void message(const QString& json);
};

// One fixed document with a message channel.
class Page final : public QWebEnginePage {
    Q_OBJECT
public:
    // Requests arrive outside browser callbacks, so a handler may open a dialog.
    // The text is a JSON object, or a JSON string for a control message.
    using Receiver = std::function<void(const QString&)>;
    // The page hides system shortcuts when the desktop does not offer them.
    Page(QWebEngineProfile* profile, const QString& path, bool shortcuts, Receiver receive, QObject* parent);
    void begin();
    void send(const QString& json) { emit channel.message(json); }
    void sendText(const QString& text);

    static QUrl address(const QString& path);

protected:
    bool acceptNavigationRequest(const QUrl& url, NavigationType type, bool mainFrame) override;
    void javaScriptAlert(const QUrl&, const QString&) override {}
    bool javaScriptConfirm(const QUrl&, const QString&) override { return false; }
    bool javaScriptPrompt(const QUrl&, const QString&, const QString&, QString*) override { return false; }

signals:
    // Once only. A refused navigation later on also reports a failed load.
    void ready(bool ok);

private:
    Channel channel;
    const QUrl home;
    bool navigated = false, loaded = false;
};

// Decodes a JSON string. Returns a null string for anything else.
QString textMessage(const QString& json);
} // namespace fw::desktop
