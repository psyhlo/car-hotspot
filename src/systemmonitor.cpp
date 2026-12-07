#include "systemmonitor.h"
#include <QtDBus/QDBusReply>
#include <QtDBus/QDBusArgument>
#include <QtDBus/QDBusObjectPath>
#include <QtDBus/QDBusVariant>
#include <QFile>
#include <QDir>
#include <QNetworkInterface>
#include <QTextStream>
#include <QDebug>

SystemMonitor::SystemMonitor(QObject *parent)
    : QObject(parent)
{
    // Connect to oFono NetworkRegistration property changes (Roaming)
    QDBusConnection::systemBus().connect(
        "org.ofono",
        QString(), // any modem path (e.g. /ril_0)
        "org.ofono.NetworkRegistration",
        "PropertyChanged",
        this,
        SLOT(onOfonoPropertyChanged(QString, QVariant))
    );

    // Connect to Sailfish OS MCE battery and charger signals (permitted in Sailjail Base.permission)
    QDBusConnection::systemBus().connect(
        "com.nokia.mce",
        "/com/nokia/mce/signal",
        "com.nokia.mce.signal",
        "battery_level_ind",
        this,
        SLOT(onMceBatteryLevelChanged(int))
    );

    QDBusConnection::systemBus().connect(
        "com.nokia.mce",
        "/com/nokia/mce/signal",
        "com.nokia.mce.signal",
        "charger_state_ind",
        this,
        SLOT(onMceChargerStateChanged(QString))
    );

    QDBusConnection::systemBus().connect(
        "com.nokia.mce",
        "/com/nokia/mce/signal",
        "com.nokia.mce.signal",
        "display_status_ind",
        this,
        SLOT(onMceDisplayStatusChanged(QString))
    );

    // Connect to UPower DisplayDevice property changes (fallback)
    QDBusConnection::systemBus().connect(
        "org.freedesktop.UPower",
        "/org/freedesktop/UPower/devices/DisplayDevice",
        "org.freedesktop.DBus.Properties",
        "PropertiesChanged",
        this,
        SLOT(onUpowerPropertyChanged(QString, QVariantMap, QStringList))
    );

    refreshStatus();
}

void SystemMonitor::refreshStatus()
{
    queryBattery();
    queryRoaming();
}

void SystemMonitor::queryBattery()
{
    // 1. Primary: Sailfish OS MCE via D-Bus (works inside Sailjail Base.permission)
    QDBusMessage levelMsg = QDBusMessage::createMethodCall(
        QStringLiteral("com.nokia.mce"),
        QStringLiteral("/com/nokia/mce/request"),
        QStringLiteral("com.nokia.mce.request"),
        QStringLiteral("get_battery_level")
    );
    QDBusReply<int> levelReply = QDBusConnection::systemBus().call(levelMsg, QDBus::Block, 2000);
    if (levelReply.isValid() && levelReply.value() >= 0 && levelReply.value() <= 100) {
        m_batteryPercentage = levelReply.value();
        QDBusMessage chargerMsg = QDBusMessage::createMethodCall(
            QStringLiteral("com.nokia.mce"),
            QStringLiteral("/com/nokia/mce/request"),
            QStringLiteral("com.nokia.mce.request"),
            QStringLiteral("get_charger_state")
        );
        QDBusReply<QString> chargerReply = QDBusConnection::systemBus().call(chargerMsg, QDBus::Block, 2000);
        if (chargerReply.isValid()) {
            m_isCharging = (chargerReply.value() == QLatin1String("on"));
        }
        emit batteryChanged(m_batteryPercentage, m_isCharging);
        return;
    }

    // 2. Fallback: UPower DisplayDevice via D-Bus
    auto readUpowerProp = [](const QString &prop) -> QVariant {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.UPower"),
            QStringLiteral("/org/freedesktop/UPower/devices/DisplayDevice"),
            QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("Get")
        );
        msg << QStringLiteral("org.freedesktop.UPower.Device") << prop;
        QDBusReply<QDBusVariant> reply = QDBusConnection::systemBus().call(msg, QDBus::Block, 2000);
        return reply.isValid() ? reply.value().variant() : QVariant();
    };
    const QVariant pct = readUpowerProp(QStringLiteral("Percentage"));
    if (pct.isValid()) {
        m_batteryPercentage = pct.toInt();
        const int st = readUpowerProp(QStringLiteral("State")).toInt(); // 1: Charging, 4: Fully charged
        m_isCharging = (st == 1 || st == 4);
        emit batteryChanged(m_batteryPercentage, m_isCharging);
        return;
    }

    // 3. Fallback: Direct Linux sysfs (/sys/class/power_supply/battery)
    QFile capFile("/sys/class/power_supply/battery/capacity");
    if (capFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&capFile);
        int val = in.readLine().trimmed().toInt();
        if (val > 0 && val <= 100) {
            m_batteryPercentage = val;
        }
        capFile.close();
    }

    QFile stFile("/sys/class/power_supply/battery/status");
    if (stFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&stFile);
        QString status = in.readLine().trimmed();
        m_isCharging = (status == "Charging" || status == "Full");
        stFile.close();
    }

    emit batteryChanged(m_batteryPercentage, m_isCharging);
}

void SystemMonitor::queryRoaming()
{
    bool roamingDetected = false;

    // 1. Query oFono Manager for all modems (supports Dual-SIM / Multi-SIM)
    QDBusMessage modemsMsg = QDBusMessage::createMethodCall(
        QStringLiteral("org.ofono"),
        QStringLiteral("/"),
        QStringLiteral("org.ofono.Manager"),
        QStringLiteral("GetModems")
    );
    QDBusReply<QVariantList> modemsReply = QDBusConnection::systemBus().call(modemsMsg, QDBus::Block, 2000);
    if (modemsReply.isValid()) {
        for (const QVariant &item : modemsReply.value()) {
            const QDBusArgument &arg = item.value<QDBusArgument>();
            if (arg.currentType() == QDBusArgument::StructureType) {
                arg.beginStructure();
                QDBusObjectPath modemPath;
                QVariantMap props;
                arg >> modemPath >> props;
                arg.endStructure();

                QDBusMessage netMsg = QDBusMessage::createMethodCall(
                    QStringLiteral("org.ofono"),
                    modemPath.path(),
                    QStringLiteral("org.ofono.NetworkRegistration"),
                    QStringLiteral("GetProperties")
                );
                QDBusReply<QVariantMap> netProps = QDBusConnection::systemBus().call(netMsg, QDBus::Block, 2000);
                if (netProps.isValid()) {
                    if (netProps.value().value(QStringLiteral("Status")).toString() == QLatin1String("roaming")) {
                        roamingDetected = true;
                        break;
                    }
                }
            }
        }
    }

    // 2. If not already flagged by oFono, also check ConnMan active cellular services
    if (!roamingDetected) {
        QDBusMessage servicesMsg = QDBusMessage::createMethodCall(
            QStringLiteral("net.connman"),
            QStringLiteral("/"),
            QStringLiteral("net.connman.Manager"),
            QStringLiteral("GetServices")
        );
        QDBusReply<QVariantList> reply = QDBusConnection::systemBus().call(servicesMsg, QDBus::Block, 2000);
        if (reply.isValid()) {
            for (const QVariant &item : reply.value()) {
                const QDBusArgument &arg = item.value<QDBusArgument>();
                if (arg.currentType() == QDBusArgument::StructureType) {
                    arg.beginStructure();
                    QDBusObjectPath path;
                    QVariantMap props;
                    arg >> path >> props;
                    arg.endStructure();

                    if (props.value(QStringLiteral("Type")).toString() == QLatin1String("cellular")) {
                        if (props.value(QStringLiteral("Roaming"), false).toBool()) {
                            roamingDetected = true;
                            break;
                        }
                    }
                }
            }
        }
    }

    if (m_isRoaming != roamingDetected) {
        m_isRoaming = roamingDetected;
        emit roamingChanged(m_isRoaming);
    }
}

void SystemMonitor::onOfonoPropertyChanged(const QString &name, const QVariant &value)
{
    Q_UNUSED(value);
    if (name == "Status") {
        queryRoaming();
    }
}

void SystemMonitor::onUpowerPropertyChanged(const QString &interface, const QVariantMap &changedProperties, const QStringList &invalidatedProperties)
{
    Q_UNUSED(interface);
    Q_UNUSED(invalidatedProperties);
    if (changedProperties.contains("Percentage") || changedProperties.contains("State")) {
        queryBattery();
    }
}

void SystemMonitor::onMceBatteryLevelChanged(int level)
{
    if (level >= 0 && level <= 100 && m_batteryPercentage != level) {
        m_batteryPercentage = level;
        emit batteryChanged(m_batteryPercentage, m_isCharging);
    }
}

void SystemMonitor::onMceChargerStateChanged(const QString &state)
{
    bool charging = (state == QLatin1String("on"));
    if (m_isCharging != charging) {
        m_isCharging = charging;
        emit batteryChanged(m_batteryPercentage, m_isCharging);
    }
}

void SystemMonitor::onMceDisplayStatusChanged(const QString &state)
{
    if (state == QLatin1String("on")) {
        emit displayWokeUp();
    }
}

bool SystemMonitor::isVoiceCallActive() const
{
    QDBusMessage modemsMsg = QDBusMessage::createMethodCall(
        QStringLiteral("org.ofono"),
        QStringLiteral("/"),
        QStringLiteral("org.ofono.Manager"),
        QStringLiteral("GetModems")
    );
    QDBusReply<QVariantList> modemsReply = QDBusConnection::systemBus().call(modemsMsg, QDBus::Block, 2000);
    if (!modemsReply.isValid()) {
        return false;
    }

    for (const QVariant &item : modemsReply.value()) {
        const QDBusArgument &arg = item.value<QDBusArgument>();
        if (arg.currentType() != QDBusArgument::StructureType) {
            continue;
        }
        arg.beginStructure();
        QDBusObjectPath modemPath;
        QVariantMap props;
        arg >> modemPath >> props;
        arg.endStructure();

        QDBusMessage callsMsg = QDBusMessage::createMethodCall(
            QStringLiteral("org.ofono"),
            modemPath.path(),
            QStringLiteral("org.ofono.VoiceCallManager"),
            QStringLiteral("GetCalls")
        );
        QDBusReply<QVariantList> callsReply = QDBusConnection::systemBus().call(callsMsg, QDBus::Block, 2000);
        if (callsReply.isValid() && !callsReply.value().isEmpty()) {
            return true;
        }
    }
    return false;
}

bool SystemMonitor::isUsbPcConnected() const
{
    const QNetworkInterface usb0 = QNetworkInterface::interfaceFromName(QStringLiteral("usb0"));
    if (usb0.isValid()
            && (usb0.flags() & QNetworkInterface::IsUp)
            && (usb0.flags() & QNetworkInterface::IsRunning)) {
        return true;
    }

    QFile carrierFile(QStringLiteral("/sys/class/net/usb0/carrier"));
    if (carrierFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QByteArray val = carrierFile.readAll().trimmed();
        if (val == "1") {
            return true;
        }
    }
    return false;
}


