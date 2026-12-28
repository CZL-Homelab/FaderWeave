// SPDX-License-Identifier: AGPL-3.0-only
#include "shortcuts.hpp"
#include <QDBusArgument>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QGuiApplication>
#include <QRegularExpression>
#include <stdexcept>
#include <utility>

namespace fw::desktop {
struct Shortcut {
    QString id;
    QVariantMap details;
};
QDBusArgument& operator<<(QDBusArgument& out, const Shortcut& value) {
    out.beginStructure();
    out << value.id << value.details;
    out.endStructure();
    return out;
}
const QDBusArgument& operator>>(const QDBusArgument& in, Shortcut& value) {
    in.beginStructure();
    in >> value.id >> value.details;
    in.endStructure();
    return in;
}

namespace {
const QString service = QStringLiteral("org.freedesktop.portal.Desktop");
const QString desktop = QStringLiteral("/org/freedesktop/portal/desktop");
const QString api = QStringLiteral("org.freedesktop.portal.GlobalShortcuts");
constexpr char requests[] = "org.freedesktop.portal.Request", sessions[] = "org.freedesktop.portal.Session";
// A held key can repeat. A lost release must not block the key for long.
constexpr qint64 repeat = 700;

unsigned counter = 0;
QString token() { return QStringLiteral("faderweave%1").arg(++counter); }
QString objectPath(const QDBusConnection& bus, const char* kind, const QString& name) {
    return desktop + u'/' + QLatin1String(kind) + u'/' + bus.baseService().mid(1).replace(u'.', u'_') + u'/' + name;
}
// Buttons use a fixed set of combinations. The portal spells them in the
// format of the XDG shortcuts specification.
QString trigger(const QString& label) {
    static const QRegularExpression allowed(QStringLiteral("^Ctrl\\+(F(?:[236-9]|10|11)|Shift\\+[0-9A-RT-X])$"));
    const auto match = allowed.match(label);
    if (!match.hasMatch()) throw std::invalid_argument("Invalid shortcut");
    const auto key = match.captured(1);
    return QStringLiteral("CTRL+") + (key.startsWith(u'S') ? QStringLiteral("SHIFT+") + key.back().toLower() : key);
}
} // namespace

Registration::Registration(const QDBusConnection& connection, const QStringList& labels, bool zh, QObject* parent)
    : QObject(parent), bus(connection), chinese(zh) {
    for (const auto& label : labels) {
        trigger(label);
        auto id = QStringLiteral("macro-") + label.toLower().replace(u'+', u'-');
        if (names.contains(id)) throw std::invalid_argument("Repeated shortcut");
        names.insert(std::move(id), label);
    }
    const auto name = token();
    session = objectPath(bus, "session", name);
    bus.connect(service, desktop, api, QStringLiteral("Activated"), this, SLOT(activated(QDBusMessage)));
    bus.connect(service, desktop, api, QStringLiteral("Deactivated"), this, SLOT(deactivated(QDBusMessage)));
    bus.connect(service, desktop, api, QStringLiteral("ShortcutsChanged"), this, SLOT(changed(QDBusMessage)));
    bus.connect(service, session, QLatin1String(sessions), QStringLiteral("Closed"), this, SLOT(closed()));
    request("CreateSession", SLOT(created(uint,QVariantMap)), {}, {{QStringLiteral("session_handle_token"), name}});
}

// The answer arrives as a signal from an object with a predictable path. The
// subscription must exist before the call.
QString Registration::request(const char* method, const char* slot, QVariantList arguments, QVariantMap options) {
    const auto name = token(), path = objectPath(bus, "request", name);
    bus.connect(service, path, QLatin1String(requests), QStringLiteral("Response"), this, slot);
    options.insert(QStringLiteral("handle_token"), name);
    auto call = QDBusMessage::createMethodCall(service, desktop, api, QLatin1String(method));
    call.setArguments(arguments << options);
    auto* const watcher = new QDBusPendingCallWatcher(bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        watcher->deleteLater();
        if (!watcher->isError()) return;
        if (ended) deleteLater();
        else fail();
    });
    return path;
}
void Registration::close(const QString& object, const char* interface) {
    bus.send(QDBusMessage::createMethodCall(service, object, QLatin1String(interface), QStringLiteral("Close")));
}

void Registration::created(uint code, const QVariantMap& results) {
    if (stage != Stage::creating) return;
    if (!code) session = results.value(QStringLiteral("session_handle"), session).toString();
    if (ended) {
        // The keys were released before the session existed.
        if (!code) close(session, sessions);
        return deleteLater();
    }
    if (code) return fail();
    stage = Stage::binding;
    QList<Shortcut> list;
    for (auto entry = names.cbegin(); entry != names.cend(); ++entry)
        list.append({entry.key(), {
            {QStringLiteral("description"), (chinese ? QStringLiteral("宏按钮 ") : QStringLiteral("Macro button ")) + entry.value()},
            {QStringLiteral("preferred_trigger"), trigger(entry.value())}}});
    prompt = request("BindShortcuts", SLOT(bound(uint,QVariantMap)),
        {QVariant::fromValue(QDBusObjectPath(session)), QVariant::fromValue(list), QString()}, {});
}
void Registration::bound(uint code, const QVariantMap& results) {
    if (ended || stage != Stage::binding) return;
    if (code) return fail();
    accept(results.value(QStringLiteral("shortcuts")));
}
// A shortcut without a trigger exists in the settings but has no key.
void Registration::accept(const QVariant& shortcuts) {
    stage = Stage::bound;
    enabled.clear();
    for (const auto& item : qdbus_cast<QList<Shortcut>>(shortcuts)) {
        const auto label = names.value(item.id);
        if (!label.isEmpty() && !enabled.contains(label) &&
            !item.details.value(QStringLiteral("trigger_description")).toString().isEmpty()) enabled.append(label);
    }
    emit answered();
}
void Registration::fail() {
    if (ended) return;
    const bool news = pending() || !enabled.isEmpty();
    stage = Stage::bound;
    enabled.clear();
    if (news) emit answered();
}

void Registration::changed(const QDBusMessage& signal) {
    const auto values = signal.arguments();
    if (ended || pending() || values.size() != 2 || values[0].value<QDBusObjectPath>().path() != session) return;
    accept(values[1]);
}
void Registration::activated(const QDBusMessage& signal) {
    const auto values = signal.arguments();
    if (ended || values.size() != 4 || values[0].value<QDBusObjectPath>().path() != session) return;
    const auto label = names.value(values[1].toString());
    if (!enabled.contains(label)) return;
    auto& last = held[label];
    const bool repeated = last.isValid() && last.elapsed() < repeat;
    last.start();
    if (!repeated) emit pressed(label);
}
void Registration::deactivated(const QDBusMessage& signal) {
    const auto values = signal.arguments();
    if (values.size() == 4 && values[0].value<QDBusObjectPath>().path() == session)
        held.remove(names.value(values[1].toString()));
}

void Registration::end() {
    if (std::exchange(ended, true)) return;
    enabled.clear();
    if (stage == Stage::creating) return; // Wait for the session, then close it.
    if (stage == Stage::binding) close(prompt, requests); // Also closes an open question.
    close(session, sessions);
    deleteLater();
}

// A connection of its own keeps the application ID apart from Qt's portal use.
Shortcuts::Shortcuts(bool connect)
    : name(token()), bus(connect ? QDBusConnection::connectToBus(QDBusConnection::SessionBus, name) : QDBusConnection(name)) {
    if (!bus.isConnected()) return;
    qDBusRegisterMetaType<Shortcut>();
    qDBusRegisterMetaType<QList<Shortcut>>();
    identify();
    auto version = QDBusMessage::createMethodCall(service, desktop,
        QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
    version << api << QStringLiteral("version");
    const auto reply = bus.call(version, QDBus::Block, 3000).arguments();
    found = reply.size() == 1 && reply[0].value<QDBusVariant>().variant().toUInt() >= 1;
    if (!found) return;
    auto* const watcher = new QDBusServiceWatcher(service, bus, QDBusServiceWatcher::WatchForUnregistration, this);
    QObject::connect(watcher, &QDBusServiceWatcher::serviceUnregistered, this, [this] { if (current) current->fail(); });
}
Shortcuts::~Shortcuts() {
    release();
    qDeleteAll(findChildren<Registration*>(Qt::FindDirectChildrenOnly));
    // The portal closes every session of a connection that ends.
    bus = QDBusConnection(QString());
    QDBusConnection::disconnectFromBus(name);
}
// Needs an installed launcher entry. Without one the desktop picks a name. The
// portal refuses a repeated call, and a restarted portal needs a new one.
void Shortcuts::identify() {
    auto call = QDBusMessage::createMethodCall(service, desktop,
        QStringLiteral("org.freedesktop.host.portal.Registry"), QStringLiteral("Register"));
    call << QGuiApplication::desktopFileName() << QVariantMap();
    bus.send(call);
}
void Shortcuts::bind(const std::vector<std::wstring>& labels, bool zh) {
    release();
    if (!found || labels.empty()) return;
    QStringList list;
    for (const auto& label : labels) list.append(QString::fromStdWString(label));
    identify();
    current = new Registration(bus, list, zh, this);
    connect(current, &Registration::answered, this, &Shortcuts::answered);
    connect(current, &Registration::pressed, this, &Shortcuts::pressed);
}
void Shortcuts::release() noexcept {
    if (current) std::exchange(current, nullptr)->end();
}
} // namespace fw::desktop
Q_DECLARE_METATYPE(fw::desktop::Shortcut)
