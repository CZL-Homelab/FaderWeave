// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <QDBusConnection>
#include <QDBusMessage>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QStringList>
#include <QVariantMap>
#include <string>
#include <vector>

namespace fw::desktop {

// One registration with the GlobalShortcuts portal. The portal accepts a single
// list for each session, so every new list gets a new session.
class Registration final : public QObject {
    Q_OBJECT
public:
    Registration(const QDBusConnection& bus, const QStringList& labels, bool zh, QObject* parent);
    void end(); // Releases the keys and deletes this object. No signal follows.
    bool pending() const { return stage != Stage::bound; }
    const QStringList& active() const { return enabled; }
    void fail();
signals:
    void answered();
    void pressed(const QString& label);
private slots:
    void created(uint code, const QVariantMap& results);
    void bound(uint code, const QVariantMap& results);
    void changed(const QDBusMessage& signal);
    void activated(const QDBusMessage& signal);
    void deactivated(const QDBusMessage& signal);
    void closed() { fail(); }
private:
    QString request(const char* method, const char* slot, QVariantList arguments, QVariantMap options);
    void close(const QString& object, const char* interface);
    void accept(const QVariant& shortcuts);
    enum class Stage { creating, binding, bound };
    QDBusConnection bus;
    const bool chinese;
    QHash<QString, QString> names; // Portal ID to button label.
    QHash<QString, QElapsedTimer> held;
    QStringList enabled;
    QString session, prompt;
    Stage stage = Stage::creating;
    bool ended = false;
};

// Asks the desktop for system-wide shortcuts. The desktop may ask the user,
// choose other keys or refuse. No key press reaches this program otherwise.
class Shortcuts final : public QObject {
    Q_OBJECT
public:
    explicit Shortcuts(bool connect);
    ~Shortcuts() override;
    bool available() const { return found; }
    void bind(const std::vector<std::wstring>& labels, bool zh); // Throws for an unsupported label.
    void release() noexcept;
    bool pending() const { return current && current->pending(); }
    QStringList active() const { return current ? current->active() : QStringList(); }
signals:
    void answered(); // The active list is known or has changed.
    void pressed(const QString& label);
private:
    void identify();
    const QString name;
    QDBusConnection bus;
    Registration* current = nullptr;
    bool found = false;
};
} // namespace fw::desktop
