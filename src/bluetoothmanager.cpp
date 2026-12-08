#include "bluetoothmanager.h"
#include <QtDBus/QDBusInterface>
#include <QtDBus/QDBusReply>
#include <QtDBus/QDBusArgument>
#include <QtDBus/QDBusMetaType>
#include <QtDBus/QDBusVariant>
#include <QtDBus/QDBusPendingCall>
#include <QtDBus/QDBusPendingCallWatcher>
#include <QDateTime>
#include <QTimer>
#include <QDebug>

// Type definition for BlueZ GetManagedObjects
typedef QMap<QString, QVariantMap> InterfaceMap;
typedef QMap<QDBusObjectPath, InterfaceMap> ManagedObjectList;
Q_DECLARE_METATYPE(InterfaceMap)
Q_DECLARE_METATYPE(ManagedObjectList)

BluetoothManager::BluetoothManager(QObject *parent)
    : QObject(parent)
{
    qDBusRegisterMetaType<InterfaceMap>();
    qDBusRegisterMetaType<ManagedObjectList>();

    // Connect to BlueZ ObjectManager signals
    QDBusConnection::systemBus().connect(
        "org.bluez",
        "/",
        "org.freedesktop.DBus.ObjectManager",
        "InterfacesAdded",
        this,
        SLOT(onInterfacesAdded(QDBusObjectPath, QMap<QString, QVariantMap>))
    );

    QDBusConnection::systemBus().connect(
        "org.bluez",
        "/",
        "org.freedesktop.DBus.ObjectManager",
        "InterfacesRemoved",
        this,
        SLOT(onInterfacesRemoved(QDBusObjectPath, QStringList))
    );

    // Connect to PropertiesChanged for all BlueZ objects
    QDBusConnection::systemBus().connect(
        "org.bluez",
        QString(),
        "org.freedesktop.DBus.Properties",
        "PropertiesChanged",
        this,
        SLOT(onDevicePropertiesChanged(QDBusMessage))
    );

    refreshDevices();
}

void BluetoothManager::setAdapterPoweredDbus(bool powered)
{
    // 1. Official Sailfish OS session service for Bluetooth power control (permitted by Bluetooth.permission)
    QDBusMessage sessionMsg = QDBusMessage::createMethodCall(
        QStringLiteral("com.jolla.Bluetooth"),
        QStringLiteral("/BluetoothSessionControl"),
        QStringLiteral("com.jolla.Bluetooth"),
        powered ? QStringLiteral("startSession") : QStringLiteral("endSession")
    );
    QDBusConnection::sessionBus().asyncCall(sessionMsg);

    // 2. Set ConnMan Bluetooth technology Powered state
    QDBusMessage techMsg = QDBusMessage::createMethodCall(
        QStringLiteral("net.connman"),
        QStringLiteral("/net/connman/technology/bluetooth"),
        QStringLiteral("net.connman.Technology"),
        QStringLiteral("SetProperty")
    );
    techMsg << QStringLiteral("Powered") << QVariant::fromValue(QDBusVariant(powered));
    QDBusConnection::systemBus().asyncCall(techMsg);

    // 3. Set BlueZ Adapter1 Powered property directly via org.freedesktop.DBus.Properties
    QString path = m_adapterPath.isEmpty() ? QStringLiteral("/org/bluez/hci0") : m_adapterPath;
    QDBusMessage propMsg = QDBusMessage::createMethodCall(
        QStringLiteral("org.bluez"),
        path,
        QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("Set")
    );
    propMsg << QStringLiteral("org.bluez.Adapter1")
            << QStringLiteral("Powered")
            << QVariant::fromValue(QDBusVariant(powered));
    QDBusConnection::systemBus().asyncCall(propMsg);
}

bool BluetoothManager::queryBluetoothPoweredDbus()
{
    auto readAdapterPowered = [](const QString &adapterPath, bool &ok) -> bool {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            QStringLiteral("org.bluez"),
            adapterPath,
            QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("Get")
        );
        msg << QStringLiteral("org.bluez.Adapter1") << QStringLiteral("Powered");
        QDBusReply<QDBusVariant> reply = QDBusConnection::systemBus().call(msg, QDBus::Block, POWER_READ_TIMEOUT_MS);
        if (reply.isValid()) {
            ok = true;
            return reply.value().variant().toBool();
        }
        ok = false;
        return false;
    };

    QString path = m_adapterPath.isEmpty() ? QStringLiteral("/org/bluez/hci0") : m_adapterPath;
    bool ok = false;
    bool powered = readAdapterPowered(path, ok);
    if (ok) {
        return powered;
    }

    if (path == QLatin1String("/org/bluez/hci0")) {
        powered = readAdapterPowered(QStringLiteral("/org/bluez/hci1"), ok);
        if (ok) {
            m_adapterPath = QStringLiteral("/org/bluez/hci1");
            return powered;
        }
    }

    QDBusMessage techMsg = QDBusMessage::createMethodCall(
        QStringLiteral("net.connman"),
        QStringLiteral("/net/connman/technology/bluetooth"),
        QStringLiteral("net.connman.Technology"),
        QStringLiteral("GetProperties")
    );
    QDBusReply<QVariantMap> reply = QDBusConnection::systemBus().call(techMsg, QDBus::Block, POWER_READ_TIMEOUT_MS);
    if (reply.isValid()) {
        return reply.value().value(QStringLiteral("Powered"), false).toBool();
    }

    return false;
}

bool BluetoothManager::isBluetoothPowered()
{
    if (m_powerStateKnown) {
        return m_isBluetoothPowered;
    }

    const bool powered = queryBluetoothPoweredDbus();
    m_isBluetoothPowered = powered;
    m_lastKnownPowered = powered;
    m_powerStateKnown = true;
    return powered;
}

void BluetoothManager::ensureBluetoothPowered()
{
    if (isBluetoothPowered()) {
        qDebug() << "BluetoothManager: Bluetooth is already powered ON";
        return;
    }

    qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastPowerOnAttempt < 15000) {
        qDebug() << "BluetoothManager: Bluetooth power-on cooldown active ("
                 << (now - m_lastPowerOnAttempt) << "ms elapsed), skipping duplicate attempt";
        return;
    }
    m_lastPowerOnAttempt = now;

    qDebug() << "BluetoothManager: Bluetooth is OFF. Powering ON via D-Bus...";
    setAdapterPoweredDbus(true);

    // Re-assert Adapter1 Powered after 900ms in case ConnMan took a moment to initialize the HCI adapter
    QTimer::singleShot(900, this, [this]() {
        if (!isBluetoothPowered()) {
            setAdapterPoweredDbus(true);
        }
    });
}

// GetManagedObjects is this app's only read path to BlueZ. It used to be a blocking call
// with Qt's 25 s default timeout, which froze the caller's thread whenever bluetoothd was
// busy or mid-restart, and it ran once per BlueZ signal - a (dis)connection emits dozens.
// Reads are now asynchronous, capped at 3 s and coalesced into one request per burst,
// because a single reply already describes the whole object tree.
void BluetoothManager::refreshDevices()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    if (m_refreshInFlight) {
        m_refreshQueued = true;
        return;
    }

    if (now - m_lastRefreshMs < REFRESH_MIN_MS) {
        if (!m_refreshDeferred) {
            m_refreshDeferred = true;
            QTimer::singleShot(int(REFRESH_MIN_MS - (now - m_lastRefreshMs)), this, [this]() {
                m_refreshDeferred = false;
                refreshDevices();
            });
        }
        return;
    }

    m_lastRefreshMs = now;
    m_refreshInFlight = true;

    QDBusMessage msg = QDBusMessage::createMethodCall(
        "org.bluez",
        "/",
        "org.freedesktop.DBus.ObjectManager",
        "GetManagedObjects"
    );

    QDBusPendingCall call = QDBusConnection::systemBus().asyncCall(msg, REFRESH_TIMEOUT_MS);
    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, &BluetoothManager::onRefreshFinished);
}

void BluetoothManager::onRefreshFinished(QDBusPendingCallWatcher *watcher)
{
    m_refreshInFlight = false;

    if (watcher->isError()) {
        // Timeouts during a bluetoothd restart or a deep-sleep wakeup are normal; report
        // one at most every 10 s so a wedged adapter cannot flood the diagnostics log.
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - m_lastRefreshErrorMs >= 10000) {
            m_lastRefreshErrorMs = now;
            qWarning() << "BluetoothManager: GetManagedObjects failed:" << watcher->error().message();
        }
    } else {
        parseManagedObjects(watcher->reply());
    }

    watcher->deleteLater();

    // Something changed while the reply was on the wire - re-read once so the cache cannot
    // stay stale (a device that appeared during the call must still become visible).
    if (m_refreshQueued) {
        m_refreshQueued = false;
        m_lastRefreshMs = 0;
        refreshDevices();
    }
}

void BluetoothManager::parseManagedObjects(const QDBusMessage &reply)
{
    if (reply.type() == QDBusMessage::ErrorMessage) {
        qWarning() << "BluetoothManager: GetManagedObjects call failed:" << reply.errorMessage();
        return;
    }

    if (reply.arguments().isEmpty()) {
        qWarning() << "BluetoothManager: GetManagedObjects returned empty reply";
        return;
    }

    const QDBusArgument &arg = reply.arguments().at(0).value<QDBusArgument>();
    QVariantList list;

    // Parse array of dict of {object_path, dict of {string, dict of {string, variant}}}
    if (arg.currentType() == QDBusArgument::MapType) {
        arg.beginMap();
        while (!arg.atEnd()) {
            arg.beginMapEntry();
            QDBusObjectPath path;
            arg >> path;
            
            QMap<QString, QVariantMap> interfaces;
            arg >> interfaces;
            
            if (interfaces.contains("org.bluez.Adapter1")) {
                QString foundAdapter = path.path();
                if (m_adapterPath != foundAdapter) {
                    m_adapterPath = foundAdapter;
                    qDebug() << "BluetoothManager: Detected Bluetooth adapter at" << m_adapterPath;
                    emit adapterPathChanged(m_adapterPath);
                }
                const QVariantMap adapterProps = interfaces.value("org.bluez.Adapter1");
                if (adapterProps.contains("Powered")) {
                    bool poweredNow = adapterProps.value("Powered", false).toBool();
                    m_isBluetoothPowered = poweredNow;
                    m_powerStateKnown = true;
                    if (m_lastKnownPowered != poweredNow) {
                        m_lastKnownPowered = poweredNow;
                        emit bluetoothPoweredChanged(poweredNow);
                    }
                }
            }

            if (interfaces.contains("org.bluez.Device1")) {
                const QVariantMap props = interfaces.value("org.bluez.Device1");
                QString addr = props.value("Address").toString().trimmed().toUpper();
                bool connected = props.value("Connected", false).toBool();
                bool isPaired = props.value("Paired", false).toBool();
                bool isTrusted = props.value("Trusted", false).toBool();

                // Skip transient discovery-only neighbors (unpaired, disconnected, not a target car)
                if (!isPaired && !connected && !m_targetAddressesSet.contains(addr)) {
                    arg.endMapEntry();
                    continue;
                }

                // Auto-Trust: If device is paired but not trusted, mark it as Trusted once.
                // This resolves the notorious Sailfish OS bug where paired headphones and car kits
                // are rejected on incoming reconnection attempts without user prompting.
                if (isPaired && !isTrusted && !m_trustAttemptedPaths.contains(path.path())) {
                    m_trustAttemptedPaths.insert(path.path());
                    QDBusMessage trustMsg = QDBusMessage::createMethodCall(
                        QStringLiteral("org.bluez"),
                        path.path(),
                        QStringLiteral("org.freedesktop.DBus.Properties"),
                        QStringLiteral("Set")
                    );
                    trustMsg << QStringLiteral("org.bluez.Device1")
                             << QStringLiteral("Trusted")
                             << QVariant::fromValue(QDBusVariant(true));
                    QDBusConnection::systemBus().asyncCall(trustMsg);
                    qDebug() << "BluetoothManager: Auto-set Trusted=true for paired device:" << addr;
                }

                QVariantMap item;
                item["path"] = path.path();
                item["address"] = addr;
                item["name"] = props.value("Alias", props.value("Name", addr)).toString();
                item["connected"] = connected;
                item["paired"] = isPaired;
                item["trusted"] = isTrusted || isPaired;
                item["selected"] = m_targetAddressesSet.contains(addr);
                item["icon"] = props.value("Icon", QString()).toString();
                QStringList allowedModes;
                const QVariant modesVariant = props.value("AllowedModes");
                if (modesVariant.canConvert<QVariantList>()) {
                    const QVariantList modes = modesVariant.toList();
                    for (const QVariant &mode : modes) {
                        allowedModes << mode.toString();
                    }
                }
                item["allowedModes"] = allowedModes;
                list.append(item);
            }
            arg.endMapEntry();
        }
        arg.endMap();
    }

    m_devices = list;
    emit devicesChanged();
    updateTargetStatus();
}

void BluetoothManager::setTargetDevice(const QString &address)
{
    QStringList list;
    if (!address.trimmed().isEmpty()) {
        list << address.trimmed();
    }
    setTargetDevices(list);
}

void BluetoothManager::setTargetDevices(const QStringList &addresses)
{
    QStringList cleanList;
    QSet<QString> cleanSet;
    for (const QString &addr : addresses) {
        QString trimmed = addr.trimmed().toUpper();
        if (!trimmed.isEmpty() && !cleanSet.contains(trimmed)) {
            cleanList << trimmed;
            cleanSet.insert(trimmed);
        }
    }

    if (m_targetAddresses == cleanList)
        return;

    m_targetAddresses = cleanList;
    m_targetAddressesSet = cleanSet;

    // Update "selected" property on all cached devices so QML Repeater updates immediately
    for (int i = 0; i < m_devices.size(); ++i) {
        QVariantMap map = m_devices[i].toMap();
        QString addr = map.value("address").toString().trimmed().toUpper();
        map["selected"] = m_targetAddressesSet.contains(addr);
        m_devices[i] = map;
    }
    emit devicesChanged();
    updateTargetStatus();
}

void BluetoothManager::updateTargetStatus()
{
    bool foundConnected = false;
    QString activeAddress;
    QString activeName;

    if (!m_targetAddressesSet.isEmpty()) {
        for (const QVariant &item : m_devices) {
            QVariantMap map = item.toMap();
            if (!map.value("connected").toBool())
                continue;

            QString devAddr = map.value("address").toString().trimmed().toUpper();
            if (m_targetAddressesSet.contains(devAddr)) {
                foundConnected = true;
                activeAddress = devAddr;
                activeName = map.value("name").toString();
                break;
            }
        }
    }

    bool connChanged = (m_isTargetConnected != foundConnected);
    bool nameChanged = (m_connectedTargetName != activeName || m_connectedTargetAddress != activeAddress);

    m_isTargetConnected = foundConnected;
    m_connectedTargetAddress = activeAddress;
    m_connectedTargetName = activeName;

    if (connChanged || nameChanged) {
        if (m_isTargetConnected) {
            stopDiscovery();
        }
        emit targetConnectionChanged(m_isTargetConnected);
    }
}

void BluetoothManager::restartBluetoothSubsystem()
{
    if (m_isRestartingBluetooth) {
        return;
    }

    m_isRestartingBluetooth = true;
    emit restartingBluetoothChanged(true);
    qDebug() << "BluetoothManager: Power-cycling Bluetooth adapter via D-Bus...";

    // Step 1: Power OFF Bluetooth technology and adapter via D-Bus
    setAdapterPoweredDbus(false);

    // Step 2: Power ON after 1500ms
    QTimer::singleShot(1500, this, [this]() {
        setAdapterPoweredDbus(true);
    });

    // Step 3: Refresh devices and complete restart after 3500ms
    QTimer::singleShot(3500, this, [this]() {
        setAdapterPoweredDbus(true);
        refreshDevices();
        emit bluetoothPoweredChanged(isBluetoothPowered());
        m_isRestartingBluetooth = false;
        emit restartingBluetoothChanged(false);
    });
}

// A BLE-only peripheral answers LE connections only and serves a single central at a time.
// Paging or connecting to one from this process takes it away from whoever already owns it,
// and on Sailfish that owner is usually the Android support stack (com.android.bluetooth
// drives its own HCI on the same combo controller) - which is precisely how a GLE watch
// becomes undiscoverable from the Android app. Only classic-capable devices may be paged.
bool BluetoothManager::isConnectableDevice(const QVariantMap &device) const
{
    const QStringList modes = device.value("allowedModes").toStringList();
    if (modes.size() == 1 && modes.first().compare(QStringLiteral("le"), Qt::CaseInsensitive) == 0) {
        return false;
    }

    // Deliberately narrow: classes that are never a car kit. BlueZ reports "unknown" for
    // devices it cannot classify, so those stay connectable for compatibility.
    const QString icon = device.value("icon").toString().toLower();
    if (icon == QLatin1String("watch") || icon == QLatin1String("le-audio")
            || icon == QLatin1String("gles")) {
        return false;
    }

    return true;
}

void BluetoothManager::logSkippedLeDevice(const QString &address, const QString &name)
{
    if (m_loggedLeSkips.contains(address)) {
        return;
    }
    m_loggedLeSkips.insert(address);
    qDebug() << "BluetoothManager: Not connecting to" << address << name
             << "- LE-only device, a BLE peripheral accepts one central at a time";
}

bool BluetoothManager::connectTargetDevices()
{
    if (!isBluetoothPowered()) {
        qDebug() << "BluetoothManager: Cannot connect to target devices, Bluetooth is OFF";
        return false;
    }

    if (m_targetAddressesSet.isEmpty()) {
        return false;
    }

    if (m_isTargetConnected) {
        qDebug() << "BluetoothManager: Target device already connected";
        m_reconnectAttemptsLeft = 0;
        return false;
    }

    qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastConnectAttempt < CONNECT_DEBOUNCE_MS) {
        return false;
    }
    m_lastConnectAttempt = now;

    // The device cache is kept current by the ObjectManager signals and the periodic
    // refresh, so no blocking read is needed here any more.
    bool attempted = false;
    for (const QVariant &item : m_devices) {
        QVariantMap map = item.toMap();
        QString addr = map.value("address").toString().trimmed().toUpper();
        if (!m_targetAddressesSet.contains(addr)) {
            continue;
        }
        QString path = map.value("path").toString();
        if (path.isEmpty()) {
            continue;
        }
        if (!isConnectableDevice(map)) {
            logSkippedLeDevice(addr, map.value("name").toString());
            continue;
        }

        qDebug() << "BluetoothManager: Initiating proactive connection to target car:" << addr << "path:" << path;
        QDBusMessage connMsg = QDBusMessage::createMethodCall(
            QStringLiteral("org.bluez"),
            path,
            QStringLiteral("org.bluez.Device1"),
            QStringLiteral("Connect")
        );
        QDBusConnection::systemBus().asyncCall(connMsg);
        attempted = true;
    }

    if (!attempted) {
        // No cache entry for the target yet - the car has not been seen by BlueZ. Request a
        // fresh read so a later tick can act on it instead of paging nothing forever.
        refreshDevices();
        return false;
    }

    if (m_reconnectAttemptsLeft > 0) {
        m_reconnectAttemptsLeft--;
        if (m_reconnectAttemptsLeft > 0) {
            // Retry once more after 10s if still not connected
            QTimer::singleShot(10000, this, [this]() {
                if (!m_isTargetConnected && isBluetoothPowered()) {
                    connectTargetDevices();
                }
            });
        }
    }

    return true;
}

void BluetoothManager::startDiscoveryPulse(int durationMs)
{
    if (m_isTargetConnected || !isBluetoothPowered()) {
        return;
    }

    QString path = m_adapterPath;
    if (path.isEmpty()) {
        path = QStringLiteral("/org/bluez/hci1");
    }

    qDebug() << "BluetoothManager: Starting Discovery Pulse for" << durationMs << "ms on" << path;
    m_discoveryActiveByUs = true;
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.bluez"),
        path,
        QStringLiteral("org.bluez.Adapter1"),
        QStringLiteral("StartDiscovery")
    );
    QDBusConnection::systemBus().asyncCall(msg);

    if (!m_discoveryPulseTimer) {
        m_discoveryPulseTimer = new QTimer(this);
        m_discoveryPulseTimer->setSingleShot(true);
        connect(m_discoveryPulseTimer, &QTimer::timeout, this, &BluetoothManager::stopDiscovery);
    }
    m_discoveryPulseTimer->start(durationMs);
}

void BluetoothManager::stopDiscovery()
{
    if (!m_discoveryActiveByUs && (!m_discoveryPulseTimer || !m_discoveryPulseTimer->isActive())) {
        return;
    }

    if (m_discoveryPulseTimer && m_discoveryPulseTimer->isActive()) {
        m_discoveryPulseTimer->stop();
    }
    m_discoveryActiveByUs = false;

    QString path = m_adapterPath;
    if (path.isEmpty()) {
        path = QStringLiteral("/org/bluez/hci1");
    }

    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.bluez"),
        path,
        QStringLiteral("org.bluez.Adapter1"),
        QStringLiteral("StopDiscovery")
    );
    QDBusConnection::systemBus().asyncCall(msg);
    qDebug() << "BluetoothManager: Stopped Discovery";
}

static QVariantMap extractDbusVariantMap(const QVariant &value)
{
    if (value.canConvert<QDBusVariant>()) {
        return extractDbusVariantMap(value.value<QDBusVariant>().variant());
    }
    if (value.type() == QVariant::Map) {
        return value.toMap();
    }
    if (value.canConvert<QDBusArgument>()) {
        const QDBusArgument arg = value.value<QDBusArgument>();
        if (arg.currentType() == QDBusArgument::MapType) {
            QVariantMap map;
            arg.beginMap();
            while (!arg.atEnd()) {
                arg.beginMapEntry();
                QString key;
                QDBusVariant val;
                arg >> key >> val;
                map.insert(key, val.variant());
                arg.endMapEntry();
            }
            arg.endMap();
            return map;
        }
    }
    return QVariantMap();
}

static QStringList extractDbusStringList(const QVariant &value)
{
    if (value.canConvert<QDBusVariant>()) {
        return extractDbusStringList(value.value<QDBusVariant>().variant());
    }
    if (value.type() == QVariant::StringList) {
        return value.toStringList();
    }
    if (value.canConvert<QDBusArgument>()) {
        const QDBusArgument arg = value.value<QDBusArgument>();
        if (arg.currentType() == QDBusArgument::ArrayType) {
            QStringList list;
            arg >> list;
            return list;
        }
    }
    if (value.canConvert<QVariantList>()) {
        QStringList list;
        const QVariantList raw = value.toList();
        for (const QVariant &item : raw) {
            list << item.toString();
        }
        return list;
    }
    return QStringList();
}

void BluetoothManager::onDevicePropertiesChanged(const QDBusMessage &message)
{
    const QList<QVariant> args = message.arguments();
    if (args.size() < 2) {
        return;
    }
    const QString interface = args.at(0).toString();
    const QVariantMap changedProperties = extractDbusVariantMap(args.at(1));
    const QStringList invalidatedProperties =
        args.size() > 2 ? extractDbusStringList(args.at(2)) : QStringList();

    if (interface == QLatin1String("org.bluez.Adapter1")) {
        if (changedProperties.contains("Powered")) {
            const bool powered = changedProperties.value("Powered").toBool();
            qDebug() << "BluetoothManager: Adapter1 Powered changed to:" << powered;
            m_isBluetoothPowered = powered;
            m_lastKnownPowered = powered;
            m_powerStateKnown = true;
            if (!powered) {
                stopDiscovery();
            }
            emit bluetoothPoweredChanged(powered);
            refreshDevices();
        }
        return;
    }

    if (interface != QLatin1String("org.bluez.Device1")) {
        return;
    }

    // Auto-Trust on pairing events
    if (changedProperties.contains("Paired") && changedProperties.value("Paired").toBool()) {
        if (!changedProperties.value("Trusted", false).toBool() && !m_trustAttemptedPaths.contains(message.path())) {
            m_trustAttemptedPaths.insert(message.path());
            QDBusMessage trustMsg = QDBusMessage::createMethodCall(
                QStringLiteral("org.bluez"),
                message.path(),
                QStringLiteral("org.freedesktop.DBus.Properties"),
                QStringLiteral("Set")
            );
            trustMsg << QStringLiteral("org.bluez.Device1")
                     << QStringLiteral("Trusted")
                     << QVariant::fromValue(QDBusVariant(true));
            QDBusConnection::systemBus().asyncCall(trustMsg);
            qDebug() << "BluetoothManager: Auto-set Trusted=true on newly paired device:" << message.path();
        }
    }

    // The car connecting on its own shows up here, and this payload already carries the new
    // Connected value, so apply it straight to the cache instead of asking BlueZ for the whole
    // tree again. updateTargetStatus() is what starts the hotspot, so the automation now runs
    // on the signal itself instead of on the next watchdog tick.
    if (!invalidatedProperties.isEmpty()) {
        // Properties the signal only invalidates have to be re-read, not guessed at.
        refreshDevices();
        return;
    }

    // Ignore transient discovery noise (RSSI, TxPower, ManufacturerData, ServiceData)
    if (!changedProperties.contains("Connected")
            && !changedProperties.contains("Paired")
            && !changedProperties.contains("Trusted")
            && !changedProperties.contains("Alias")
            && !changedProperties.contains("Name")
            && !changedProperties.contains("Icon")
            && !changedProperties.contains("AllowedModes")) {
        return;
    }

    if (changedProperties.contains("Connected")) {
        qDebug() << "BluetoothManager: Device1 PropertiesChanged" << message.path()
                 << "Connected=" << changedProperties.value("Connected").toBool();
    }

    if (applyDeviceProperties(message.path(), changedProperties)) {
        updateTargetStatus();
        emit devicesChanged();
        return;
    }

    // Only fetch the full BlueZ tree if a relevant state transition occurred for an unknown device
    if (changedProperties.contains("Connected") || changedProperties.contains("Paired")) {
        refreshDevices();
    }
}

// Patch the cached device entry from a PropertiesChanged payload. Returns false when the
// object path is not in the cache, which the caller treats as "read the tree once".
bool BluetoothManager::applyDeviceProperties(const QString &path, const QVariantMap &changed)
{
    if (path.isEmpty() || changed.isEmpty()) {
        return false;
    }

    for (int i = 0; i < m_devices.size(); ++i) {
        QVariantMap map = m_devices.at(i).toMap();
        if (map.value("path").toString() != path) {
            continue;
        }

        if (changed.contains("Connected")) {
            map["connected"] = changed.value("Connected").toBool();
        }
        if (changed.contains("Paired")) {
            map["paired"] = changed.value("Paired").toBool();
        }
        if (changed.contains("Icon")) {
            map["icon"] = changed.value("Icon").toString();
        }
        if (changed.contains("AllowedModes")) {
            map["allowedModes"] = extractDbusStringList(changed.value("AllowedModes"));
        }
        // The UI shows Alias when there is one, otherwise the address - mirror that here so a
        // renamed device keeps the same label without another round trip.
        if (changed.contains("Alias")) {
            map["name"] = changed.value("Alias").toString();
        } else if (changed.contains("Name")
                   && map.value("name").toString() == map.value("address").toString()) {
            map["name"] = changed.value("Name").toString();
        }

        m_devices[i] = map;
        return true;
    }

    return false;
}

void BluetoothManager::onInterfacesAdded(const QDBusObjectPath &objectPath, const QMap<QString, QVariantMap> &interfacesAndProperties)
{
    if (interfacesAndProperties.contains("org.bluez.Adapter1")) {
        m_adapterPath = objectPath.path();
        qDebug() << "BluetoothManager: Adapter added at" << m_adapterPath;
        emit adapterPathChanged(m_adapterPath);
    }
    if (interfacesAndProperties.contains("org.bluez.Device1")) {
        const QVariantMap props = interfacesAndProperties.value("org.bluez.Device1");
        const QString addr = props.value("Address").toString().trimmed().toUpper();
        if (props.value("Paired", false).toBool()
                || props.value("Connected", false).toBool()
                || m_targetAddressesSet.contains(addr)) {
            refreshDevices();
        }
    }
}

void BluetoothManager::onInterfacesRemoved(const QDBusObjectPath &objectPath, const QStringList &interfaces)
{
    if (interfaces.contains("org.bluez.Adapter1") && objectPath.path() == m_adapterPath) {
        qDebug() << "BluetoothManager: Adapter removed at" << m_adapterPath;
        m_adapterPath.clear();
        m_powerStateKnown = false;
        emit adapterPathChanged(m_adapterPath);
    }
    if (interfaces.contains("org.bluez.Device1")) {
        const QString removedPath = objectPath.path();
        for (const QVariant &item : m_devices) {
            if (item.toMap().value("path").toString() == removedPath) {
                refreshDevices();
                break;
            }
        }
    }
}

bool BluetoothManager::isAnyOtherDeviceConnected() const
{
    for (const QVariant &item : m_devices) {
        const QVariantMap map = item.toMap();
        if (map.value(QStringLiteral("connected")).toBool()) {
            const QString addr = map.value(QStringLiteral("address")).toString().trimmed().toUpper();
            if (!m_targetAddressesSet.contains(addr)) {
                return true;
            }
        }
    }
    return false;
}

