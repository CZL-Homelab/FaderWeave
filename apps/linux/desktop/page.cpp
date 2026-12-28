// SPDX-License-Identifier: AGPL-3.0-only
#include "page.hpp"
#include "assets.hpp"
#include <QColor>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QWebChannel>
#include <QWebEnginePermission>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestJob>
#include <QWebEngineUrlScheme>
#include <utility>

namespace fw::desktop {
namespace {
constexpr char scheme[] = "faderweave";

// Runs after Qt's own channel script and before any module of the page.
constexpr char adapter[] = R"JS(
(shortcuts => {
  const host = new EventTarget();
  const waiting = [];
  let link;
  host.platform = 'linux';
  host.shortcuts = shortcuts;
  host.postMessage = data => {
    const text = JSON.stringify(data);
    if (link) link.post(text); else waiting.push(text);
  };
  Object.defineProperty(window,'faderweave',{value:host});
  new QWebChannel(qt.webChannelTransport, channel => {
    link = channel.objects.host;
    link.message.connect(text =>
      host.dispatchEvent(new MessageEvent('message',{data:JSON.parse(text)})));
    for (const text of waiting.splice(0)) link.post(text);
  });
}))JS";

QString encode(const QString& text) {
    const auto array = QString::fromUtf8(QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact));
    return array.mid(1, array.size() - 2);
}
} // namespace

QString textMessage(const QString& json) {
    if (!json.startsWith(u'"')) return {};
    const auto value = QJsonDocument::fromJson(('[' + json + ']').toUtf8()).array().at(0);
    return value.isString() ? value.toString() : QString();
}

void Resources::registerScheme() {
    QWebEngineUrlScheme type(scheme);
    type.setSyntax(QWebEngineUrlScheme::Syntax::Host);
    type.setFlags(QWebEngineUrlScheme::SecureScheme | QWebEngineUrlScheme::CorsEnabled |
        QWebEngineUrlScheme::FetchApiAllowed);
    QWebEngineUrlScheme::registerScheme(type);
}

void Resources::requestStarted(QWebEngineUrlRequestJob* job) {
    const auto url = job->requestUrl();
    if (job->requestMethod() != "GET") return job->fail(QWebEngineUrlRequestJob::RequestDenied);
    for (const auto& entry : bundle) {
        if (url != Page::address(QString::fromWCharArray(entry.path))) continue;
        auto* file = new QFile(QStringLiteral(":/studio/%1.bin").arg(entry.id), job);
        if (!file->open(QIODevice::ReadOnly)) return job->fail(QWebEngineUrlRequestJob::RequestFailed);
        job->setAdditionalResponseHeaders({
            {"Cache-Control", "no-store"},
            {"X-Content-Type-Options", "nosniff"},
            {"Referrer-Policy", "no-referrer"},
            {"Permissions-Policy", "camera=(), microphone=(), geolocation=(), display-capture=()"},
            {"Content-Security-Policy", "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; "
                "connect-src 'self'; frame-ancestors 'none'; object-src 'none'; base-uri 'none'; form-action 'none'"}
        });
        return job->reply(QString::fromWCharArray(entry.mime).toLatin1(), file);
    }
    job->fail(QWebEngineUrlRequestJob::UrlNotFound);
}

void Offline::interceptRequest(QWebEngineUrlRequestInfo& info) {
    const auto url = info.requestUrl();
    info.block(url.scheme() != QLatin1String(scheme) || url.host() != QLatin1String("studio"));
}

QUrl Page::address(const QString& path) { return QUrl(QLatin1String(scheme) + "://studio" + path); }

Page::Page(QWebEngineProfile* profile, const QString& path, bool shortcuts, Receiver receive, QObject* parent)
    : QWebEnginePage(profile, parent), home(address(path)) {
    auto* const channels = new QWebChannel(this);
    channels->registerObject(QStringLiteral("host"), &channel);
    setWebChannel(channels);
    connect(&channel, &Channel::posted, this, std::move(receive), Qt::QueuedConnection);

    QFile library(QStringLiteral(":/qtwebchannel/qwebchannel.js"));
    if (!library.open(QIODevice::ReadOnly)) throw std::runtime_error("Qt channel script");
    QWebEngineScript script;
    script.setName(QStringLiteral("host"));
    script.setInjectionPoint(QWebEngineScript::DocumentCreation);
    script.setWorldId(QWebEngineScript::MainWorld);
    script.setRunsOnSubFrames(false);
    script.setSourceCode(QString::fromUtf8(library.readAll()) + QLatin1String(adapter) +
        (shortcuts ? QLatin1String("(true);") : QLatin1String("(false);")));
    scripts().insert(script);

    auto* const options = settings();
    using Settings = QWebEngineSettings;
    for (const auto option : {Settings::JavascriptCanOpenWindows, Settings::JavascriptCanAccessClipboard,
        Settings::LocalContentCanAccessRemoteUrls, Settings::LocalContentCanAccessFileUrls, Settings::PluginsEnabled,
        Settings::FullScreenSupportEnabled, Settings::ScreenCaptureEnabled, Settings::NavigateOnDropEnabled,
        Settings::PdfViewerEnabled, Settings::DnsPrefetchEnabled, Settings::HyperlinkAuditingEnabled})
        options->setAttribute(option, false);
    setBackgroundColor(QColor(16, 18, 20));
    connect(this, &QWebEnginePage::loadFinished, this, [this](bool ok) {
        if (!std::exchange(loaded, true)) emit ready(ok);
    });
    connect(this, &QWebEnginePage::permissionRequested, this, [](QWebEnginePermission permission) { permission.deny(); });
}

void Page::begin() { load(home); }
void Page::sendText(const QString& text) { send(encode(text)); }

bool Page::acceptNavigationRequest(const QUrl& url, NavigationType, bool mainFrame) {
    if (navigated || !mainFrame || url != home) return false;
    navigated = true;
    return true;
}
} // namespace fw::desktop
