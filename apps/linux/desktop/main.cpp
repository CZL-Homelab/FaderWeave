// SPDX-License-Identifier: AGPL-3.0-only
#include "studio.hpp"
#include <QApplication>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QMessageBox>
#include <QSocketNotifier>
#include <csignal>
#include <fcntl.h>
#include <iostream>
#include <unistd.h>

namespace fw::desktop {
namespace {
const QString appId = QStringLiteral("io.github.czl_homelab.FaderWeave");
const QString appPath = QStringLiteral("/io/github/czl_homelab/FaderWeave");
const QString appInterface = QStringLiteral("org.freedesktop.Application");

int wakeup[2]{-1, -1};
void onSignal(int) {
    const char byte = 1;
    [[maybe_unused]] const auto sent = ::write(wakeup[1], &byte, 1);
}
} // namespace

// The standard interface of a desktop application. A second launch only brings
// the window forward. It cannot open files or start audio.
class Application final : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Application")
    Studio* const studio;
public:
    explicit Application(Studio* window) : QDBusAbstractAdaptor(window), studio(window) {}
public slots:
    void Activate(const QVariantMap& platform) {
        const auto token = platform.value(QStringLiteral("activation-token")).toString();
        if (!token.isEmpty()) qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());
        studio->present();
    }
};

int run(bool test) {
    auto bus = QDBusConnection::sessionBus();
    const bool shared = !test && bus.isConnected();
    if (shared && bus.interface()->isServiceRegistered(appId)) {
        auto call = QDBusMessage::createMethodCall(appId, appPath, appInterface, QStringLiteral("Activate"));
        call << QVariantMap{{QStringLiteral("activation-token"), qEnvironmentVariable("XDG_ACTIVATION_TOKEN")}};
        return bus.call(call, QDBus::Block, 5000).type() == QDBusMessage::ErrorMessage ? 3 : 0;
    }
    int code = 0;
    {
        Studio studio(test);
        if (shared) {
            new Application(&studio);
            bus.registerObject(appPath, &studio, QDBusConnection::ExportAdaptors);
            if (!bus.registerService(appId)) return 3;
            // Never resume a mix on its own after the computer wakes up.
            QDBusConnection::systemBus().connect(QStringLiteral("org.freedesktop.login1"),
                QStringLiteral("/org/freedesktop/login1"), QStringLiteral("org.freedesktop.login1.Manager"),
                QStringLiteral("PrepareForSleep"), &studio, SLOT(suspend(bool)));
        }
        if (pipe2(wakeup, O_CLOEXEC | O_NONBLOCK)) return 4;
        QSocketNotifier notifier(wakeup[0], QSocketNotifier::Read);
        QObject::connect(&notifier, &QSocketNotifier::activated, &studio, [&studio] { studio.finish(); });
        struct sigaction action{};
        action.sa_handler = onSignal;
        action.sa_flags = SA_RESTART;
        for (const int signal : {SIGTERM, SIGINT, SIGHUP}) sigaction(signal, &action, nullptr);
        studio.begin();
        code = QApplication::exec();
    }
    if (test) std::cout << (code ? "Self-test failed at step " + std::to_string(code) : "Self-test passed") << '\n';
    else if (code) QMessageBox::critical(nullptr, QStringLiteral("FaderWeave  ·  织声台"),
        QStringLiteral("界面已停止，音频引擎随之关闭。请重启织声台。（%1）\n"
            "The interface stopped and audio was closed. Restart FaderWeave. (%1)").arg(code));
    return code;
}
} // namespace fw::desktop

int main(int argc, char** argv) {
    const std::string_view option = argc == 2 ? argv[1] : "";
    const bool test = option == "--self-test";
    if (argc > 2 || (argc == 2 && !test)) {
        std::cerr << "Usage: faderweave [--self-test]\n";
        return 2;
    }
    // The hidden test never shows a window or contacts a device.
    if (test) qputenv("QT_QPA_PLATFORM", "offscreen");
    // A debugging port would expose the page to other programs.
    qunsetenv("QTWEBENGINE_REMOTE_DEBUGGING");
    fw::desktop::Resources::registerScheme();
    int one = 1;
    QApplication app(one, argv);
    QApplication::setApplicationName(QStringLiteral("FaderWeave"));
    QApplication::setApplicationVersion(QStringLiteral(FW_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("io.github.czl_homelab.FaderWeave"));
    QApplication::setQuitOnLastWindowClosed(false);
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/studio/app.ico")));
    try { return fw::desktop::run(test); }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
#include "main.moc"
