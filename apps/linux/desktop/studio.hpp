// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "page.hpp"
#include "panel_meters.hpp"
#include "shortcuts.hpp"
#include "studio_bridge.hpp"
#include <QAction>
#include <QFileDialog>
#include <QMenu>
#include <QPointer>
#include <QShortcut>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QWebEngineView>
#include <QWidget>

namespace fw::desktop {

// Adds the save dialog and system shortcuts to the shared bridge. The Hydra
// observer stays unavailable, and the interface hides it.
class LinuxBridge final : public StudioBridge {
public:
    LinuxBridge(Sender reply, QWidget* owner, Shortcuts& shortcuts, bool isolated);
    void answer() { publishKeys(); }
    void press(const QString& label) { trigger(label.toStdWString(), false); }
    // Leave an open dialog without a choice, for example when the session ends.
    void dismiss() { if (dialog) dialog->reject(); }
protected:
    bool canReview() const noexcept override;
    RecordChoice reviewRecording(unsigned slot, bool probe, bool zh) noexcept override;
    void bindKeys(const std::vector<std::wstring>& labels) override { keys.bind(labels, chinese()); }
    void releaseKeys() noexcept override { keys.release(); }
    std::vector<std::wstring> activeKeys() const override;
    unsigned keyCount() const noexcept override { return static_cast<unsigned>(keys.active().size()); }
    bool keysPending() const noexcept override { return keys.pending(); }
private:
    QWidget* const window;
    Shortcuts& keys;
    QPointer<QFileDialog> dialog;
};

// A second window for the same desktop. It has no access to the bridge.
class Pad final : public QWidget {
    Q_OBJECT
public:
    Pad(QWebEngineProfile* profile, bool shortcuts, Page::Receiver receive);
    ~Pad() override;
    bool active() const { return !isMinimized(); }
    Page* document() const { return page; }
signals:
    void changed();
    void closed();
protected:
    void changeEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
private:
    QWebEngineView* view;
    Page* page;
};

class Studio final : public QWidget {
    Q_OBJECT
public:
    explicit Studio(bool isolated);
    ~Studio() override;
    void begin();
    void present(); // Bring the window forward for the user.
    const QMenu& trayMenu() const { return menu; }
public slots:
    void stop();
    void finish(int code = 0);
    void suspend(bool sleeping) { if (sleeping) stop(); }
protected:
    void changeEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
private:
    void receive(const QString& json);
    void control(const QString& text);
    void openPad();
    void receivePad(const QString& json);
    void forward(const QString& text);
    void background(bool value);
    void act(const std::function<void()>& action);
    void poll();
    void refresh();
    void createTray();
    void updateTray();

    const bool test;
    Shortcuts keys;
    bool hidden = false, closing = false, testingPad = false;
    PanelMeters padMeters;
    QWebEngineProfile* profile;
    QWebEngineView* view;
    Page* page = nullptr;
    QPointer<Pad> pad;
    LinuxBridge bridge;
    QTimer clock, deadline;
    QShortcut emergency;
    QSystemTrayIcon* tray = nullptr;
    QMenu menu;
    QAction *status{}, *open{}, *mute{}, *endTake{}, *endMix{}, *quit{};
    int trayState = -1;
};
} // namespace fw::desktop
