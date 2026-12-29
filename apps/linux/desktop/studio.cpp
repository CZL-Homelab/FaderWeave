// SPDX-License-Identifier: AGPL-3.0-only
#include "studio.hpp"
#include "audio/pipewire.hpp"
#include "record_file.hpp"
#include "self_test.hpp"
#include "panel_request.hpp"
#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QPainter>
#include <QScreen>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QWebEngineNewWindowRequest>
#include <QWindow>

namespace fw::desktop {
namespace {
const QString source = QStringLiteral("https://github.com/CZL-Homelab/FaderWeave");

QString pick(bool zh, const char* chinese, const char* english) { return QString::fromUtf8(zh ? chinese : english); }

QWebEngineView* embed(QWidget* window) {
    auto* const layout = new QVBoxLayout(window);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* const view = new QWebEngineView(window);
    view->setContextMenuPolicy(Qt::NoContextMenu);
    view->setAcceptDrops(false);
    layout->addWidget(view);
    auto colors = window->palette();
    colors.setColor(QPalette::Window, QColor(16, 18, 20));
    window->setPalette(colors);
    return view;
}
void fit(QWidget* window, QSize size) {
    const auto area = window->screen()->availableSize();
    window->resize(size.boundedTo(area));
}
QIcon trayIcon(bool recording) {
    const auto base = QApplication::windowIcon();
    if (!recording) return base;
    QIcon icon;
    for (const int size : {22, 32, 44, 64}) {
        auto image = base.pixmap(size, size);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(235, 77, 92));
        const auto dot = image.deviceIndependentSize().width() * .42;
        painter.drawEllipse(QRectF(image.deviceIndependentSize().width() - dot, 0, dot, dot));
        painter.end();
        icon.addPixmap(image);
    }
    return icon;
}
} // namespace

LinuxBridge::LinuxBridge(Sender reply, QWidget* owner, Shortcuts& shortcuts, bool isolated)
    : StudioBridge(std::move(reply), {createPipeWire, scanPipeWire}, isolated), window(owner), keys(shortcuts) {}

std::vector<std::wstring> LinuxBridge::activeKeys() const {
    std::vector<std::wstring> result;
    for (const auto& label : keys.active()) result.push_back(label.toStdWString());
    return result;
}

bool LinuxBridge::canReview() const noexcept {
    return window->isVisible() && !window->isMinimized() && window->isActiveWindow() && !dialog;
}

RecordChoice LinuxBridge::reviewRecording(unsigned slot, bool probe, bool zh) noexcept {
    if (!canReview() || slot >= maxOutputs) return {nullptr, RecordError::unavailable};
    try {
        const auto subject = probe ? pick(zh, "录制试运行合成信号 · 输出 %1 · 仅新文件", "Record synthetic test · Output %1 · New file only") :
            pick(zh, "录制本机混音 · 输出 %1 · 仅新文件", "Record live mix · Output %1 · New file only");
        QFileDialog save(window, subject.arg(slot + 1));
        dialog = &save;
        save.setAcceptMode(QFileDialog::AcceptSave);
        save.setFileMode(QFileDialog::AnyFile);
        save.setSupportedSchemes({QStringLiteral("file")});
        save.setNameFilter(QStringLiteral("WAV · PCM 24-bit · 48 kHz · Stereo (*.wav)"));
        save.setDefaultSuffix(QStringLiteral("wav"));
        save.setLabelText(QFileDialog::Accept, pick(zh, "开始录音", "Start recording"));
        // The writer refuses an existing file. Do not offer to replace it.
        save.setOption(QFileDialog::DontConfirmOverwrite);
        const auto music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
        save.setDirectory(QDir(music).exists() ? music : QDir::homePath());
        save.selectFile(QStringLiteral("FaderWeave-") +
            QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")) + QStringLiteral(".wav"));
        if (save.exec() != QDialog::Accepted) return {};
        const auto files = save.selectedFiles();
        if (files.size() != 1) return {nullptr, RecordError::destination};
        return {waveFile(QFile::encodeName(files.first()).toStdString()), RecordError::none};
    } catch (...) { return {nullptr, RecordError::unavailable}; }
}

Pad::Pad(QWebEngineProfile* profile, bool shortcuts, Page::Receiver receive)
    : view(embed(this)), page(new Page(profile, QStringLiteral("/apps/studio/deck.html"), shortcuts, std::move(receive), this)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("FaderWeave  ·  Control pad  /  副屏控制"));
    setMinimumSize(342, 405);
    fit(this, {424, 912});
    view->setPage(page);
    connect(page, &QWebEnginePage::renderProcessTerminated, this, &QWidget::close);
    connect(page, &Page::ready, this, [this](bool ok) { if (!ok) close(); });
    page->begin();
}
Pad::~Pad() {
    delete view; // The view must go before its page.
    delete page;
}
void Pad::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) emit changed();
}
void Pad::closeEvent(QCloseEvent* event) {
    event->accept();
    emit closed();
}

Studio::Studio(bool isolated)
    : test(isolated), keys(!isolated),
      profile(isolated ? new QWebEngineProfile() : new QWebEngineProfile(QStringLiteral("studio"))),
      view(embed(this)),
      bridge([this](const wchar_t* json) { if (page && !closing) page->send(QString::fromWCharArray(json)); }, this, keys, isolated),
      emergency(QKeySequence(Qt::Key_F8), this) {
    setWindowTitle(QStringLiteral("FaderWeave  ·  织声台"));
    setMinimumSize(800, 560);
    fit(this, {1480, 940});

    profile->setHttpCacheType(QWebEngineProfile::NoCache);
    profile->setPersistentCookiesPolicy(QWebEngineProfile::NoPersistentCookies);
    profile->setUrlRequestInterceptor(new Offline(profile));
    profile->installUrlSchemeHandler("faderweave", new Resources(profile));
    page = new Page(profile, QStringLiteral("/"), test || keys.available(), [this](const QString& json) { receive(json); }, this);
    view->setPage(page);
    connect(page, &QWebEnginePage::renderProcessTerminated, this, [this] { finish(14); });
    connect(page, &Page::ready, this, [this](bool ok) {
        if (!ok) finish(13);
        else if (test) page->runJavaScript(QString::fromWCharArray(smoke));
        else deadline.stop();
    });
    connect(page, &QWebEnginePage::newWindowRequested, this, [this](QWebEngineNewWindowRequest& request) {
        if (!test && request.isUserInitiated() && request.requestedUrl() == QUrl(source))
            QDesktopServices::openUrl(QUrl(source));
    });

    emergency.setContext(Qt::ApplicationShortcut);
    emergency.setAutoRepeat(false);
    connect(&emergency, &QShortcut::activated, this, [this] { if (bridge.active()) stop(); });
    connect(&clock, &QTimer::timeout, this, &Studio::poll);
    connect(&keys, &Shortcuts::answered, this, [this] { act([this] { bridge.answer(); }); });
    connect(&keys, &Shortcuts::pressed, this, [this](const QString& label) { act([&] { bridge.press(label); }); });
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, this, [this] { finish(16); });
    if (!test) createTray();
}

Studio::~Studio() {
    closing = true;
    bridge.stop();
    delete pad;
    delete view;
    delete page;
    delete profile;
}

void Studio::begin() {
    deadline.start(35000);
    page->begin();
    show();
}
void Studio::present() {
    if (closing) return;
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    activateWindow();
}
void Studio::stop() {
    bridge.stop();
    refresh();
}
void Studio::finish(int code) {
    if (closing) return;
    closing = true;
    clock.stop();
    bridge.stop();
    bridge.dismiss();
    if (tray) tray->hide();
    QApplication::exit(code);
}

void Studio::receive(const QString& json) {
    if (closing) return;
    if (json.startsWith(u'"')) return control(textMessage(json));
    const auto text = json.toStdWString();
    bridge.request(text);
    if (test && testingPad && text.find(LR"("action":"mix")") != std::wstring::npos) {
        testingPad = false;
        background(false);
    }
    if (test && hidden && bridge.muted() == 1) background(false);
    refresh();
}
void Studio::control(const QString& text) {
    if (text == QLatin1String("open-deck")) openPad();
    else if (text == QLatin1String("reveal-studio") && !test && bridge.running() && pad && pad->active()) present();
    else if (text.size() <= 14 && text.startsWith(QLatin1String("deck-watch:")) &&
             padMeters.receive(text.toStdWString(), pad && pad->active())) refresh();
    else if (text.startsWith(QLatin1String("deck:")) && text.size() <= 16384) {
        if (pad && pad->active()) pad->document()->sendText(text.mid(5));
    } else if (test && text == QLatin1String("test-tray-toggle") && bridge.probing() && bridge.muted() == 0) {
        background(true);
        act([this] { bridge.trayToggle(); });
    } else if (test && text.startsWith(QLatin1String("self-test-")) && text.size() == 11) {
        const int step = text.back().digitValue();
        finish(step == 0 ? 0 : 20 + step);
    }
}

void Studio::openPad() {
    if (pad) {
        pad->setWindowState(pad->windowState() & ~Qt::WindowMinimized);
        pad->raise();
        pad->activateWindow();
        return;
    }
    pad = new Pad(profile, test || keys.available(), [this](const QString& json) { receivePad(json); });
    connect(pad, &Pad::changed, this, [this] { forward(pad->active() ? QStringLiteral("ready") : QStringLiteral("off")); refresh(); });
    connect(pad, &Pad::closed, this, [this] { pad = nullptr; forward(QStringLiteral("off")); refresh(); });
    if (test) connect(pad->document(), &Page::ready, pad, [this] {
        pad->document()->runJavaScript(QString::fromWCharArray(padSmoke));
    });
    pad->show();
}
// The renderer validates small, revision-bound requests against the live mix.
void Studio::receivePad(const QString& json) {
    const auto text = textMessage(json);
    if (closing || !pad || !pad->active()) return;
    const bool ready = text == QLatin1String("ready");
    if (test && ready && bridge.probing() && !hidden) {
        testingPad = true;
        background(true);
    }
    if (ready || (bridge.running() && text.size() <= 512 && fw::panelRequest(text.toStdWString()))) forward(text);
    refresh();
}
void Studio::forward(const QString& text) {
    if (text == QLatin1String("off")) padMeters.reset();
    if (!closing) page->sendText(QStringLiteral("control:") + text);
}

void Studio::background(bool value) {
    hidden = value;
    refresh();
}
void Studio::poll() { act([this] { bridge.poll(hidden && !padMeters.watching(pad && pad->active())); }); }
void Studio::act(const std::function<void()>& action) {
    if (closing) return;
    try {
        action();
        refresh();
    } catch (...) { finish(15); }
}
void Studio::refresh() {
    if (closing) return;
    updateTray();
    const auto next = padMeters.interval(bridge.timer(hidden), pad && pad->active());
    if (!next) clock.stop();
    else if (!clock.isActive() || clock.interval() != static_cast<int>(next)) clock.start(static_cast<int>(next));
}

void Studio::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && !test && !closing) background(isMinimized());
}
void Studio::closeEvent(QCloseEvent* event) {
    event->accept();
    finish();
}

// The icon is present only during a run. A minimized window stays in the task
// manager, as other applications on Linux do.
void Studio::createTray() {
    tray = new QSystemTrayIcon(this);
    status = menu.addAction(QString());
    status->setEnabled(false);
    menu.addSeparator();
    open = menu.addAction(QString(), this, &Studio::present);
    mute = menu.addAction(QString(), this, [this] { act([this] { bridge.trayToggle(); }); });
    endTake = menu.addAction(QString(), this, [this] { bridge.stopRecording(); refresh(); });
    endMix = menu.addAction(QString(), this, &Studio::stop);
    menu.addSeparator();
    quit = menu.addAction(QString(), this, [this] { finish(); });
    tray->setContextMenu(&menu);
    connect(tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) present();
    });
}
void Studio::updateTray() {
    if (!tray) return;
    const bool running = bridge.running(), probe = bridge.probing(), take = bridge.recording(), zh = bridge.chinese();
    const int input = bridge.muted(); // Negative without one clear input to mute.
    const int next = running | probe << 1 | take << 2 | zh << 3 | (input + 1) << 4;
    if (next == trayState) return;
    trayState = next;
    const auto mode = probe ? pick(zh, "静音试运行", "Silent test") : pick(zh, "混音中", "Mixing");
    status->setText(take ? mode + QStringLiteral(" · REC") : mode);
    open->setText(pick(zh, "打开织声台(&O)", "&Open FaderWeave"));
    mute->setText(input == 1 ? pick(zh, "取消输入静音(&M)", "Un&mute Studio input") : pick(zh, "静音输入(&M)", "&Mute Studio input"));
    mute->setVisible(input >= 0);
    endTake->setText(pick(zh, "停止录音(&R)", "Stop &recording"));
    endTake->setVisible(take);
    endMix->setText(probe ? pick(zh, "结束试运行(&S)", "&Stop test") : pick(zh, "停止混音(&S)", "&Stop mix"));
    quit->setText(pick(zh, "退出织声台(&X)", "E&xit FaderWeave"));
    tray->setIcon(trayIcon(take));
    tray->setToolTip(pick(zh, "织声台", "FaderWeave") + QStringLiteral(" · ") + status->text() +
        (input < 0 ? QString() : input ? pick(zh, " · 输入已静音", " · Input muted") : pick(zh, " · 输入未静音", " · Input unmuted")));
    tray->setVisible(running);
}
} // namespace fw::desktop
