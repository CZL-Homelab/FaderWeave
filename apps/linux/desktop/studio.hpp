// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "page.hpp"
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

// Adds the save dialog to the shared bridge. Shortcuts and the Hydra observer
// stay unavailable, and the interface hides them.
class LinuxBridge final : public StudioBridge {
public:
    LinuxBridge(Sender reply, QWidget* owner, bool isolated);
    // Leave an open dialog without a choice, for example when the session ends.
    void dismiss() { if (dialog) dialog->reject(); }
protected:
    bool canReview() const noexcept override;
    RecordChoice reviewRecording(unsigned slot, bool probe, bool zh) noexcept override;
private:
    QWidget* const window;
    QPointer<QFileDialog> dialog;
};

// A second window for the same desktop. It has no access to the bridge.
class Pad final : public QWidget {
    Q_OBJECT
public:
    Pad(QWebEngineProfile* profile, Page::Receiver receive);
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
    void poll();
    void refresh();
    void createTray();
    void updateTray();

    const bool test;
    bool hidden = false, closing = false, testingPad = false;
    QWebEngineProfile* profile;
    QWebEngineView* view;
    Page* page = nullptr;
    QPointer<Pad> pad;
    LinuxBridge bridge;
    QTimer clock, deadline;
    QShortcut emergency;
    QSystemTrayIcon* tray = nullptr;
    QMenu menu;
    QAction *status{}, *open{}, *endTake{}, *endMix{}, *quit{};
    int trayState = -1;
};
} // namespace fw::desktop
