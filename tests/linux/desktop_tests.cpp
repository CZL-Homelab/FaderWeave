// SPDX-License-Identifier: AGPL-3.0-only
// Drives the real window offscreen. The devices belong to the private server
// from pipewire.mjs. The desktop portal is simulated on a private bus. Files
// stay in a temporary folder.
#include "record_file.hpp"
#include "studio.hpp"
#include <QApplication>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <atomic>
#include <filesystem>
#include <iostream>
#include <mutex>

using namespace fw;
using namespace fw::desktop;

namespace {
#define check(condition) do { if (!(condition)) { \
    std::cerr << __FILE__ << ':' << __LINE__ << ": " #condition "\n"; std::_Exit(1); } } while (false)

QVariant evaluate(QWebEnginePage* page, const QString& script) {
    QVariant result;
    bool done = false;
    page->runJavaScript(script, [&](const QVariant& value) { result = value; done = true; });
    check(QTest::qWaitFor([&] { return done; }, 5000));
    return result;
}
bool eventually(QWebEnginePage* page, const QString& script) {
    QElapsedTimer timer;
    for (timer.start(); timer.elapsed() < 8000; QTest::qWait(30)) if (evaluate(page, script).toBool()) return true;
    std::cerr << evaluate(page, QStringLiteral("document.body.innerText")).toString().left(2000).toStdString() << '\n';
    return false;
}
void click(QWebEnginePage* page, const char* action) {
    if (eventually(page, QStringLiteral("(()=>{const e=document.querySelector('[data-action=\"%1\"]:enabled');"
        "if(e)e.click();return Boolean(e)})()").arg(QLatin1String(action)))) return;
    std::cerr << "No control for " << action << '\n';
    std::_Exit(1);
}

void files() {
    QTemporaryDir folder;
    check(folder.isValid());
    const auto root = folder.path().toStdString();
    const std::vector<std::uint8_t> header(44, 7), sound(6000, 9);
    const auto write = [&](const std::string& path) {
        const auto sink = waveFile(path);
        if (sink->open() != RecordError::none) return false;
        // The second batch is cut off, as after a full disk.
        return sink->append(header) && sink->append(sound) && sink->append(sound) && sink->seal(header, 6044);
    };
    check(write(root + "/take.wav"));
    check(std::filesystem::file_size(root + "/take.wav") == 6044);
    check(std::filesystem::status(root + "/take.wav").permissions() ==
        (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    check(waveFile(root + "/take.wav")->open() == RecordError::exists);
    std::filesystem::create_symlink(root + "/elsewhere.wav", root + "/link.wav");
    check(waveFile(root + "/link.wav")->open() == RecordError::exists);
    check(!std::filesystem::exists(root + "/elsewhere.wav"));
    for (const auto& path : {std::string("take2.wav"), root + "/take.mp3", root + "/absent/take.wav", root + "/.wav", std::string()})
        check(waveFile(path)->open() == RecordError::destination);
    // A linked folder is normal on systems where /home is a link.
    std::filesystem::create_directory(root + "/real");
    std::filesystem::create_directory_symlink(root + "/real", root + "/music");
    check(write(root + "/music/take.wav") && std::filesystem::exists(root + "/real/take.wav"));
}

void boundaries(QWebEnginePage* page) {
    // Inline code, other origins and other documents stay out.
    evaluate(page, QStringLiteral(
        "window.probe={};"
        "const s=document.createElement('script');s.textContent='window.probe.inline=true';document.head.append(s);"
        "try{probe.eval=new Function('return true')()}catch{probe.eval=false}"
        "for(const u of ['https://example.invalid/','file:///etc/hostname','faderweave://other/','/missing'])"
        "fetch(u).then(r=>{if(r.ok)probe.fetched=u}).catch(()=>{}).finally(()=>{probe.done=(probe.done??0)+1});"
        "navigator.mediaDevices?.getUserMedia({audio:true}).then(()=>{probe.mic=true}).catch(()=>{});"
        "window.open('https://example.invalid/');"));
    check(eventually(page, QStringLiteral("probe.done===4")));
    check(evaluate(page, QStringLiteral("!probe.inline&&!probe.eval&&!probe.fetched&&!probe.mic")).toBool());
    evaluate(page, QStringLiteral("location.href='https://example.invalid/'"));
    evaluate(page, QStringLiteral("location.href='/apps/studio/deck.html'"));
    QTest::qWait(200);
    check(page->url() == Page::address(QStringLiteral("/")));
    check(evaluate(page, QStringLiteral("faderweave.platform==='linux'&&!document.querySelector('[data-action=hydra]')")).toBool());
}

void assign(QWebEnginePage* page, const char* slot, const char* prefix, const char* title) {
    check(eventually(page, QStringLiteral(
        "(()=>{const s=document.querySelector('[data-slot=\"%1\"] select');"
        "const o=[...s?.options??[]].find(o=>o.value.startsWith('%2:')&&o.text.includes('%3'));"
        "if(!o)return false;s.value=o.value;s.dispatchEvent(new Event('change',{bubbles:true}));return true})()")
        .arg(QLatin1String(slot), QLatin1String(prefix), QLatin1String(title))));
}

void mixing(Studio& studio, QWebEnginePage* page) {
    const auto idle = QStringLiteral("Boolean(document.querySelector('[data-action=\"probe\"]'))");
    const auto live = QStringLiteral("document.querySelector('.audio-state.on')?.parentElement.innerText.includes('PipeWire')"
        "&&/\\d+ smp/.test(document.querySelector('.audio-state').parentElement.innerText)");
    click(page, "devices");
    assign(page, "in1", "l", "Test headphones");
    assign(page, "bus.A1", "o", "Test cable");
    click(page, "apply-devices");
    click(page, "route");
    const auto start = [&] {
        click(page, "run-audio");
        click(page, "confirm-start");
        check(eventually(page, live));
    };
    start();
    QTest::keyClick(studio.focusWidget() ? studio.focusWidget() : &studio, Qt::Key_F8);
    check(eventually(page, idle));

    // The control pad is optional. Closing it keeps the mix.
    start();
    click(page, "deck");
    Pad* pad = nullptr;
    check(QTest::qWaitFor([&] {
        for (auto* window : QApplication::topLevelWidgets()) if (auto* found = qobject_cast<Pad*>(window)) pad = found;
        return pad != nullptr;
    }, 5000));
    check(eventually(pad->document(), QStringLiteral("document.querySelectorAll('article').length>0")));
    check(evaluate(pad->document(), QStringLiteral("document.querySelector('[data-id=\"in1\"] [data-cmd=\"mute\"]').click()")).isNull());
    check(eventually(page, QStringLiteral("document.querySelector('.strip[data-id=\"in1\"] .mute').ariaPressed==='true'")));
    pad->close();
    QTest::qWait(200);
    check(evaluate(page, live).toBool());

    // Sleep stops audio. It stays stopped afterwards.
    studio.suspend(true);
    check(eventually(page, idle));
    studio.suspend(false);
    QTest::qWait(200);
    check(evaluate(page, idle).toBool());
    start();
    click(page, "stop-engine");
    check(eventually(page, idle));
    click(page, "save");
    check(eventually(page, QStringLiteral("(()=>{const e=document.querySelector('#scene-title');"
        "if(e)e.value='Kept';return Boolean(e)})()")));
    click(page, "save-scene");
    check(eventually(page, QStringLiteral("document.querySelector('.library').innerText.includes('Kept')")));
    start();
}

struct Entry { QString id; QVariantMap details; };
QDBusArgument& operator<<(QDBusArgument& out, const Entry& value) {
    out.beginStructure();
    out << value.id << value.details;
    out.endStructure();
    return out;
}
const QDBusArgument& operator>>(const QDBusArgument& in, Entry&) { return in; } // Never read.


// Answers like the GlobalShortcuts portal, without any keyboard. It runs on its
// own thread and connection.
class Portal final : public QDBusVirtualObject {
public:
    enum class Mode { grant, refuse, hold, hang };
    std::atomic<Mode> mode{Mode::grant};
    std::atomic<int> opened{0}, closed{0}, cancelled{0}, bound{0};
    std::atomic<bool> known{false};
    const QString root = QStringLiteral("/org/freedesktop/portal/desktop");
    const QString api = QStringLiteral("org.freedesktop.portal.GlobalShortcuts");

    QString introspect(const QString&) const override { return {}; }
    bool handleMessage(const QDBusMessage& call, const QDBusConnection& bus) override {
        const auto arguments = call.arguments();
        const auto member = call.member();
        std::lock_guard guard(lock);
        link = bus;
        if (member == QLatin1String("Register")) {
            known = arguments[0] == QStringLiteral("io.github.czl_homelab.FaderWeave");
            return true;
        }
        if (member == QLatin1String("Get"))
            return bus.send(call.createReply(QVariant::fromValue(QDBusVariant(2u))));
        if (member == QLatin1String("Close")) {
            ++(call.path().contains(QLatin1String("/request/")) ? cancelled : closed);
            return true;
        }
        const auto options = qdbus_cast<QVariantMap>(arguments.last());
        const auto sender = call.service().mid(1).replace(u'.', u'_');
        const auto path = root + QStringLiteral("/request/") + sender + u'/' + options[QStringLiteral("handle_token")].toString();
        if (member == QLatin1String("CreateSession")) {
            client = call.service();
            session = root + QStringLiteral("/session/") + sender + u'/' + options[QStringLiteral("session_handle_token")].toString();
            question = path;
            bus.send(call.createReply(QVariant::fromValue(QDBusObjectPath(path))));
            if (mode != Mode::hang) open();
            return true;
        }
        if (member != QLatin1String("BindShortcuts")) return false;
        check(arguments[0].value<QDBusObjectPath>().path() == session);
        question = path;
        ids.clear();
        triggers.clear();
        const auto list = arguments[1].value<QDBusArgument>();
        for (list.beginArray(); !list.atEnd();) {
            QString id;
            QVariantMap details;
            list.beginStructure();
            list >> id >> details;
            list.endStructure();
            ids << id;
            triggers << details[QStringLiteral("preferred_trigger")].toString();
        }
        ++bound;
        bus.send(call.createReply(QVariant::fromValue(QDBusObjectPath(path))));
        if (mode == Mode::grant) respond(0, {{QStringLiteral("shortcuts"), shortcuts(true)}});
        if (mode == Mode::refuse) respond(1, {});
        return true;
    }
    void release() { std::lock_guard guard(lock); open(); }
    void grant() { std::lock_guard guard(lock); respond(0, {{QStringLiteral("shortcuts"), shortcuts(true)}}); }
    void change(bool key) { std::lock_guard guard(lock); send(QStringLiteral("ShortcutsChanged"), {path(session), shortcuts(key)}); }
    void press(const QString& other = {}) {
        std::lock_guard guard(lock);
        send(QStringLiteral("Activated"), {path(other.isEmpty() ? session : other), ids.value(0), 1ull, QVariantMap()});
    }
    void lift() {
        std::lock_guard guard(lock);
        send(QStringLiteral("Deactivated"), {path(session), ids.value(0), 2ull, QVariantMap()});
    }
    QString current() { std::lock_guard guard(lock); return session; }
    QStringList requested() { std::lock_guard guard(lock); return triggers; }
private:
    static QVariant path(const QString& text) { return QVariant::fromValue(QDBusObjectPath(text)); }
    void open() { ++opened; respond(0, {{QStringLiteral("session_handle"), session}}); }
    void respond(uint code, const QVariantMap& results) {
        auto signal = QDBusMessage::createTargetedSignal(client, question,
            QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"));
        signal << code << results;
        link.send(signal);
    }
    void send(const QString& name, const QVariantList& values) {
        auto signal = QDBusMessage::createTargetedSignal(client, root, api, name);
        signal.setArguments(values);
        link.send(signal);
    }
    QVariant shortcuts(bool key) const {
        QDBusArgument list;
        list.beginArray(QMetaType::fromType<Entry>());
        for (const auto& id : ids) list << Entry{id, {{QStringLiteral("trigger_description"), key ? QStringLiteral("Key") : QString()}}};
        list.endArray();
        return QVariant::fromValue(list);
    }
    std::mutex lock;
    QDBusConnection link{QString()};
    QString client, session, question;
    QStringList ids, triggers;
};
void globalKeys(Studio& studio, QWebEnginePage* page, Portal& portal, QDBusConnection& desktop) {
    const auto mark = [&](const char* state) {
        return eventually(page, QStringLiteral("document.querySelector('.macro-cell')?.dataset.global==='%1'").arg(QLatin1String(state)));
    };
    const auto muted = [&](bool on) {
        return eventually(page, QStringLiteral("document.querySelector('.strip[data-id=\"in1\"] .mute').ariaPressed==='%1'")
            .arg(on ? QStringLiteral("true") : QStringLiteral("false")));
    };
    const auto reaches = [](const std::atomic<int>& value, int expected) {
        return QTest::qWaitFor([&] { return value == expected; }, 5000) && value == expected;
    };
    const auto begin = [&] { click(page, "probe"); check(eventually(page, QStringLiteral("Boolean(document.querySelector('.audio-state.on'))"))); };
    const auto end = [&] {
        evaluate(page, QStringLiteral("document.querySelector('[data-action=\"cancel-panel\"]')?.click()"));
        click(page, "stop-engine");
        check(eventually(page, QStringLiteral("Boolean(document.querySelector('[data-action=\"probe\"]'))")));
    };
    check(portal.known && evaluate(page, QStringLiteral("faderweave.shortcuts")).toBool());
    click(page, "macros");
    click(page, "macro-starter");
    click(page, "macro-edit");
    evaluate(page, QStringLiteral("document.querySelector('#macro-key').dispatchEvent("
        "new KeyboardEvent('keydown',{key:'M',code:'KeyM',ctrlKey:true,shiftKey:true,bubbles:true}))"));
    check(evaluate(page, QStringLiteral("(()=>{const e=document.querySelector('#macro-global');e.click();return e.checked})()")).toBool());
    click(page, "macro-save");
    evaluate(page, QStringLiteral("document.querySelector('[data-action=\"cancel-panel\"]').click()"));
    check(!portal.opened && !portal.bound); // Nothing is registered while stopped.

    // The user has not answered yet. A key cannot act before that.
    portal.mode = Portal::Mode::hold;
    begin();
    check(reaches(portal.bound, 1));
    check(portal.requested() == QStringList{QStringLiteral("CTRL+SHIFT+m")});
    click(page, "macros");
    check(mark("waiting"));
    portal.press();
    QTest::qWait(100);
    check(muted(false));
    portal.grant();
    check(mark("active"));

    // A held key repeats, but only a new press counts.
    portal.press();
    check(muted(true));
    portal.press();
    portal.press();
    QTest::qWait(200);
    check(muted(true));
    portal.lift();
    portal.press();
    check(muted(false));
    portal.lift();
    portal.press(portal.root + QStringLiteral("/session/other/one"));
    QTest::qWait(200);
    check(muted(false));

    // The user can remove the key in the system settings and add it again.
    portal.change(false);
    check(mark("busy"));
    portal.press();
    QTest::qWait(100);
    check(muted(false));
    portal.change(true);
    check(mark("active"));
    const auto old = portal.current();
    end();
    check(reaches(portal.closed, 1));

    // A refusal is visible, and a retry asks again.
    portal.mode = Portal::Mode::refuse;
    begin();
    check(eventually(page, QStringLiteral("Boolean(document.querySelector('#alerts .warning[data-action=\"macros\"]'))")));
    click(page, "macros");
    check(mark("busy"));
    portal.mode = Portal::Mode::grant;
    click(page, "macro-retry");
    check(mark("active"));
    portal.press(old);
    QTest::qWait(100);
    check(muted(false));
    // Losing the portal turns the keys off without stopping the mix.
    check(desktop.unregisterService(QStringLiteral("org.freedesktop.portal.Desktop")));
    check(mark("busy"));
    check(eventually(page, QStringLiteral("Boolean(document.querySelector('[data-action=\"stop-engine\"]'))")));
    check(desktop.registerService(QStringLiteral("org.freedesktop.portal.Desktop")));
    end();
    check(reaches(portal.closed, 3));

    // Stop while the question is open, then before the session exists.
    portal.mode = Portal::Mode::hold;
    begin();
    check(reaches(portal.bound, 4));
    end();
    check(reaches(portal.cancelled, 1) && reaches(portal.closed, 4));
    portal.mode = Portal::Mode::hang;
    begin();
    QTest::qWait(200);
    end();
    QTest::qWait(100);
    check(portal.closed == 4);
    portal.release();
    check(reaches(portal.closed, 5) && portal.bound == 4 && portal.opened == 5);

    // The tray command works while the question is still open.
    portal.mode = Portal::Mode::hold;
    begin();
    QAction* toggle = nullptr;
    for (auto* action : studio.trayMenu().actions()) if (action->text().contains(QStringLiteral("&M"))) toggle = action;
    check(toggle && QTest::qWaitFor([&] { return toggle->isVisible(); }, 5000));
    toggle->trigger();
    check(muted(true));
    check(QTest::qWaitFor([&] { return toggle->text().contains(QStringLiteral("取消")) ||
        toggle->text().contains(QStringLiteral("Un&mute")); }, 5000));
    QTest::qWait(1700); // Longer than the limit for a missing confirmation.
    check(eventually(page, QStringLiteral("Boolean(document.querySelector('[data-action=\"stop-engine\"]'))")));
    end();
    check(!toggle->isVisible());
}

QWebEnginePage* document(Studio& studio) {
    studio.begin();
    auto* const page = studio.findChild<QWebEngineView*>()->page();
    check(eventually(page, QStringLiteral("Boolean(document.querySelector('[data-action=\"probe\"]'))")));
    return page;
}
} // namespace

int main(int argc, char** argv) {
    const auto expected = qEnvironmentVariable("FW_SYNTHETIC_PIPEWIRE");
    if (expected.isEmpty() || expected != qEnvironmentVariable("PIPEWIRE_RUNTIME_DIR") ||
        qEnvironmentVariableIsSet("PIPEWIRE_REMOTE") || !std::filesystem::exists(expected.toStdString() + "/pipewire-0") ||
        qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS") != QStringLiteral("unix:path=") + expected + QStringLiteral("/bus") ||
        !qEnvironmentVariable("XDG_DATA_HOME").startsWith(QFileInfo(expected).path())) {
        std::cerr << "Run this test through tests/linux/pipewire.mjs. It must not reach a real desktop session.\n";
        return 2;
    }
    qputenv("QT_QPA_PLATFORM", "offscreen");
    Resources::registerScheme();
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("FaderWeave"));
    QApplication::setQuitOnLastWindowClosed(false);
    QApplication::setDesktopFileName(QStringLiteral("io.github.czl_homelab.FaderWeave"));
    files();
    std::cout << "Recording files passed\n" << std::flush;
    {
        Studio studio(false);
        auto* const page = document(studio);
        boundaries(page);
        std::cout << "Page boundaries passed\n" << std::flush;
        mixing(studio, page);
        std::cout << "Window, mix, control pad and sleep passed\n" << std::flush;
        // Close the window while sound is still running.
    }
    std::cout << "Closing during a mix passed\n" << std::flush;
    {
        Studio studio(false);
        auto* const page = document(studio);
        click(page, "scenes");
        check(eventually(page, QStringLiteral("document.querySelector('.saved strong')?.textContent==='Kept'")));
        // No portal exists on the bus so far.
        check(!evaluate(page, QStringLiteral("faderweave.shortcuts")).toBool());
        std::cout << "Scene after restart passed\n" << std::flush;
    }
    {
        qDBusRegisterMetaType<Entry>();
        auto desktop = QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("desktop"));
        Portal portal;
        QThread thread;
        portal.moveToThread(&thread);
        thread.start();
        check(desktop.registerVirtualObject(portal.root, &portal, QDBusConnection::SubPath));
        check(desktop.registerService(QStringLiteral("org.freedesktop.portal.Desktop")));
        {
            Studio studio(false);
            globalKeys(studio, document(studio), portal, desktop);
        }
        desktop.unregisterObject(portal.root);
        QDBusConnection::disconnectFromBus(QStringLiteral("desktop"));
        thread.quit();
        thread.wait();
        std::cout << "System shortcuts passed\n";
    }
}
