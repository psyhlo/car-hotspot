#include "hotspotmanager.h"
#include <QtDBus/QDBusArgument>
#include <QtDBus/QDBusPendingCall>
#include <QtDBus/QDBusPendingCallWatcher>
#include <QtDBus/QDBusReply>
#include <QDateTime>
#include <QSettings>
#include <QUuid>

#include "carhotspotsettings.h"
#include <QTimer>
#include <QDebug>

static QVariantMap getWifiTechProperties(bool *ok = nullptr)
{
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("net.connman"),
        QStringLiteral("/net/connman/technology/wifi"),
        QStringLiteral("net.connman.Technology"),
        QStringLiteral("GetProperties")
    );
    QDBusReply<QVariantMap> reply = QDBusConnection::systemBus().call(msg, QDBus::Block, 2000);
    if (ok) {
        *ok = reply.isValid();
    }
    return reply.isValid() ? reply.value() : QVariantMap();
}

static bool isConnectiondDeniedError(const QString &errorName)
{
    return errorName == QLatin1String("org.freedesktop.DBus.Error.ServiceUnknown")
        || errorName == QLatin1String("org.freedesktop.DBus.Error.AccessDenied");
}

static bool isConnmanPermissionError(const QString &errorName)
{
    return errorName == QLatin1String("net.connman.Error.PermissionDenied")
        || errorName == QLatin1String("org.freedesktop.DBus.Error.AccessDenied");
}

static QVariantMap dbusArgToVariantMap(const QVariant &value)
{
    if (value.canConvert<QDBusVariant>()) {
        return dbusArgToVariantMap(value.value<QDBusVariant>().variant());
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

static QString tetheringTechName(int tech)
{
    switch (tech) {
    case 2: return QStringLiteral("ethernet");
    case 3: return QStringLiteral("wifi");
    case 4: return QStringLiteral("bluetooth");
    case 8: return QStringLiteral("usb");
    default: return QStringLiteral("other");
    }
}

static QString tetheringBandLabel(int tech, int version)
{
    if (tech != 3) {
        return QString();
    }
    switch (version) {
    case 2: return QStringLiteral("2.4 GHz");
    case 5: return QStringLiteral("5 GHz");
    case 6: return QStringLiteral("6 GHz");
    default: return QString();
    }
}

HotspotManager::HotspotManager(QObject *parent)
    : QObject(parent)
{
    m_wifiRestoreTimer = new QTimer(this);
    m_wifiRestoreTimer->setSingleShot(true);
    connect(m_wifiRestoreTimer, &QTimer::timeout, this, &HotspotManager::restoreWifiStateIfNeeded);

    // Load previously remembered Wi-Fi state if daemon/app was restarted while Hotspot was on
    QSettings settings(carhotspotSettingsFilePath(), QSettings::IniFormat);
    m_wifiWasPowered = settings.value("wifiWasPoweredBeforeTethering", false).toBool();

    // ConnMan technology interface for WiFi
    QDBusConnection::systemBus().connect(
        "net.connman",
        "/net/connman/technology/wifi",
        "net.connman.Technology",
        "PropertyChanged",
        this,
        SLOT(onPropertyChanged(QString, QDBusVariant))
    );

    // ConnMan Manager tethering client notifications (available to unprivileged clients)
    QDBusConnection::systemBus().connect(
        "net.connman",
        "/",
        "net.connman.Manager",
        "TetheringClientsChanged",
        this,
        SLOT(onTetheringClientsChanged(QStringList, QStringList))
    );

    checkStatus();
    refreshTetheringClients();
}

bool HotspotManager::queryWifiPoweredState()
{
    return getWifiTechProperties().value(QStringLiteral("Powered"), false).toBool();
}

void HotspotManager::setLastDbusError(const QString &error)
{
    if (m_lastDbusError != error) {
        m_lastDbusError = error;
        emit lastDbusErrorChanged(m_lastDbusError);
    }
}

void HotspotManager::markSandboxBlocked(const QString &dbusError)
{
    setLastDbusError(dbusError);
    if (!m_sandboxBlocked) {
        m_sandboxBlocked = true;
        emit sandboxBlockedChanged(true);
    }

    if (m_targetHotspotState && !m_isHotspotActive) {
        m_targetHotspotState = false;
        m_watchdogRetryCount = 0;
        if (m_wifiRestoreTimer && m_wifiRestoreTimer->isActive()) {
            m_wifiRestoreTimer->stop();
        }
        QSettings settings(carhotspotSettingsFilePath(), QSettings::IniFormat);
        if (settings.value(QStringLiteral("wifiStateNeedsRestoration"), false).toBool()) {
            settings.setValue(QStringLiteral("wifiStateNeedsRestoration"), false);
            settings.sync();
        }
        const QString nextStatus = QStringLiteral("Blocked by Sailjail sandbox");
        if (m_statusMessage != nextStatus) {
            m_statusMessage = nextStatus;
            emit statusMessageChanged(m_statusMessage);
        }
        if (!m_startFailureReported) {
            m_startFailureReported = true;
            const QString reason = QStringLiteral(
                "Sailfish OS Sailjail sandbox (Jolla Store) blocks Wi-Fi Hotspot control. "
                "Use the Top Menu toggle, or install the full version from GitHub / OpenRepos.");
            qWarning() << "HotspotManager:" << reason << "(" << dbusError << ")";
            emit hotspotStartFailed(reason);
        }
    }
}

void HotspotManager::setWifiTechPropertyAsync(const QString &name, const QVariant &value)
{
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("net.connman"),
        QStringLiteral("/net/connman/technology/wifi"),
        QStringLiteral("net.connman.Technology"),
        QStringLiteral("SetProperty")
    );
    msg << name << QVariant::fromValue(QDBusVariant(value));
    QDBusPendingCall call = QDBusConnection::systemBus().asyncCall(msg, 3000);
    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, name]() {
        if (watcher->isError()) {
            const QString errName = watcher->error().name();
            const QString errMsg = watcher->error().message();
            const QString fullErr = errMsg.isEmpty()
                ? errName
                : (errName + QStringLiteral(": ") + errMsg);
            qWarning() << "HotspotManager: ConnMan SetProperty(" << name << ") failed:" << fullErr;
            setLastDbusError(fullErr);

            if (isConnmanPermissionError(errName) && m_connectiondDenied) {
                markSandboxBlocked(fullErr);
            }
        } else if (name == QLatin1String("Tethering") && m_sandboxBlocked) {
            m_sandboxBlocked = false;
            emit sandboxBlockedChanged(false);
        }
        watcher->deleteLater();
    });
}

void HotspotManager::enableWifiTetheringDbus()
{
    const QVariantMap props = getWifiTechProperties();
    const bool isPowered = props.value(QStringLiteral("Powered"), false).toBool();
    const bool isTethering = props.value(QStringLiteral("Tethering"), false).toBool();

    if (isTethering) {
        return;
    }

    auto fallbackEnableConnman = [this, isPowered]() {
        if (!isPowered) {
            setWifiTechPropertyAsync(QStringLiteral("Powered"), true);
            // Give Wi-Fi chip 650ms to power on before enabling Access Point mode
            QTimer::singleShot(650, this, [this]() {
                if (!m_targetHotspotState || m_isHotspotActive)
                    return;
                setWifiTechPropertyAsync(QStringLiteral("Tethering"), true);
            });
        } else {
            setWifiTechPropertyAsync(QStringLiteral("Tethering"), true);
        }
    };

    // 1. Ask Connectiond asynchronously first (it also brings up cellular data + DHCP/NAT for
    // the shared connection). Inside a Sailjail sandbox com.jolla.Connectiond is not part of
    // the Bluetooth/Internet permission set, so it fails immediately and the watcher falls back
    // to ConnMan's own Tethering property without blocking for 2s or sending competing calls.
    if (m_watchdogRetryCount == 0 && (isPowered == m_wifiWasPowered)) {
        QDBusMessage startMsg = QDBusMessage::createMethodCall(
            QStringLiteral("com.jolla.Connectiond"),
            QStringLiteral("/Connectiond"),
            QStringLiteral("com.jolla.Connectiond"),
            QStringLiteral("startTethering")
        );
        startMsg << QStringLiteral("wifi");
        QDBusPendingCall call = QDBusConnection::sessionBus().asyncCall(startMsg, 2000);
        QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this,
                [this, watcher, fallbackEnableConnman]() {
            const bool failed = watcher->isError();
            if (failed) {
                const QString errName = watcher->error().name();
                const QString errMsg = watcher->error().message();
                m_connectiondDenied = isConnectiondDeniedError(errName);
                setLastDbusError(errMsg.isEmpty() ? errName : (errName + QStringLiteral(": ") + errMsg));
                qDebug() << "HotspotManager: Connectiond startTethering unavailable ("
                         << errName << "), falling back to ConnMan Tethering";
            } else {
                m_connectiondDenied = false;
                if (m_sandboxBlocked) {
                    m_sandboxBlocked = false;
                    emit sandboxBlockedChanged(false);
                }
            }
            watcher->deleteLater();
            if (failed && m_targetHotspotState && !m_isHotspotActive) {
                fallbackEnableConnman();
            }
        });
        return;
    }

    // 2. Direct D-Bus fallback to ConnMan Wi-Fi Technology on retries
    fallbackEnableConnman();
}

void HotspotManager::checkStatus()
{
    const bool prevClientConnected = isWifiClientConnected();
    const QVariantMap props = getWifiTechProperties();
    const bool tethering = props.value(QStringLiteral("Tethering"), false).toBool();
    const bool wifiConn = props.value(QStringLiteral("Connected"), false).toBool();
    const QString identifier = props.value(QStringLiteral("TetheringIdentifier")).toString();
    const QString passphrase = props.value(QStringLiteral("TetheringPassphrase")).toString();
    if (!identifier.isEmpty() || !passphrase.isEmpty()) {
        if (m_tetheringIdentifier != identifier || m_tetheringPassphrase != passphrase) {
            m_tetheringIdentifier = identifier;
            m_tetheringPassphrase = passphrase;
            emit tetheringConfigChanged();
        }
    }

    m_wifiConnected = wifiConn;
    if (m_isHotspotActive != tethering) {
        m_isHotspotActive = tethering;
        emit hotspotActiveChanged(m_isHotspotActive);
    }
    if (prevClientConnected != isWifiClientConnected()) {
        emit wifiClientConnectedChanged(isWifiClientConnected());
    }
    const QString nextStatus = m_isHotspotActive ? QStringLiteral("Hotspot is ON") : QStringLiteral("Hotspot is OFF");
    if (m_statusMessage != nextStatus) {
        m_statusMessage = nextStatus;
        emit statusMessageChanged(m_statusMessage);
    }

    // Watchdog: Allow up to 4 retries (~8-10 seconds total) for ConnMan and the Wi-Fi chip
    // to bring up the Access Point. Do NOT trigger a false alarm while AP is initializing.
    if (m_targetHotspotState && !m_isHotspotActive) {
        if (m_watchdogRetryCount < 4) {
            m_watchdogRetryCount++;
            qDebug() << "HotspotManager: Hotspot AP initializing (retry" << m_watchdogRetryCount << "/4)...";
            enableWifiTetheringDbus();
            QTimer::singleShot(2000, this, &HotspotManager::checkStatus);
        } else if (!m_startFailureReported) {
            // All retries exhausted (>8-10 seconds elapsed) and tethering is genuinely not running
            m_startFailureReported = true;
            bool wifiOn = queryWifiPoweredState();
            QString reason = wifiOn
                ? QStringLiteral("Wi-Fi was turned on in client mode instead of Hotspot. Try toggling Wi-Fi off/on or restart the Wi-Fi module.")
                : QStringLiteral("Hotspot failed to start and Wi-Fi is off. Check that mobile data/SIM is available.");
            qWarning() << "HotspotManager:" << reason;
            emit hotspotStartFailed(reason);
        }
    } else if (m_isHotspotActive) {
        m_watchdogRetryCount = 0;
        m_startFailureReported = false;
    } else if (!m_targetHotspotState && !m_isHotspotActive) {
        QSettings settings(carhotspotSettingsFilePath(), QSettings::IniFormat);
        if (settings.value("wifiStateNeedsRestoration", false).toBool()) {
            scheduleWifiRestore(100);
        }
    }
}

void HotspotManager::scheduleWifiRestore(int delayMs)
{
    if (!m_wifiRestoreTimer)
        return;
    if (m_wifiRestoreTimer->isActive()) {
        if (m_wifiRestoreTimer->remainingTime() <= delayMs)
            return;
        m_wifiRestoreTimer->stop();
    }
    m_wifiRestoreTimer->start(delayMs);
}

void HotspotManager::updateHotspotState(bool active)
{
    if (m_isHotspotActive != active) {
        m_isHotspotActive = active;
        emit hotspotActiveChanged(m_isHotspotActive);
        m_statusMessage = m_isHotspotActive ? "Hotspot is ON" : "Hotspot is OFF";
        emit statusMessageChanged(m_statusMessage);
    }
}

void HotspotManager::setHotspotActive(bool active)
{
    bool wasTargetingActive = m_targetHotspotState;
    m_targetHotspotState = active;
    m_watchdogRetryCount = 0;
    m_startFailureReported = false;
    m_statusMessage = active ? "Enabling Hotspot..." : "Disabling Hotspot...";
    emit statusMessageChanged(m_statusMessage);

    QSettings settings(carhotspotSettingsFilePath(), QSettings::IniFormat);

    if (active) {
        if (m_wifiRestoreTimer && m_wifiRestoreTimer->isActive()) {
            m_wifiRestoreTimer->stop();
        }
        m_wifiRestoreRetries = 0;

        // Only capture Wi-Fi powered state if tethering wasn't already running or starting
        if (!m_isHotspotActive && !wasTargetingActive) {
            bool pendingRestore = settings.value("wifiStateNeedsRestoration", false).toBool();
            if (pendingRestore) {
                // Previous hotspot session had Wi-Fi OFF and hadn't finished powering down yet
                m_wifiWasPowered = false;
            } else {
                m_wifiWasPowered = queryWifiPoweredState();
            }
            settings.setValue("wifiWasPoweredBeforeTethering", m_wifiWasPowered);
            settings.setValue("wifiStateNeedsRestoration", !m_wifiWasPowered);
            settings.sync();
            emit wifiWasPoweredBeforeChanged(m_wifiWasPowered);
            qDebug() << "HotspotManager: Wi-Fi was powered before tethering:" << m_wifiWasPowered;
        }

        enableWifiTetheringDbus();
    } else {
        // When turning off, clear failure flag and reset watchdog
        m_watchdogRetryCount = 0;
        m_startFailureReported = false;
        m_wifiRestoreRetries = 0;
        m_lastStopTimestamp = QDateTime::currentMSecsSinceEpoch();

        m_wifiWasPowered = settings.value("wifiWasPoweredBeforeTethering", false).toBool();
        if (!m_wifiWasPowered) {
            settings.setValue("wifiStateNeedsRestoration", true);
            settings.sync();
        }

        // 1. Ask Connectiond asynchronously to stop tethering, telling it whether Wi-Fi should
        // stay powered. Falls back to ConnMan Tethering=false if Connectiond is unavailable.
        QDBusMessage stopMsg = QDBusMessage::createMethodCall(
            QStringLiteral("com.jolla.Connectiond"),
            QStringLiteral("/Connectiond"),
            QStringLiteral("com.jolla.Connectiond"),
            QStringLiteral("stopTethering")
        );
        stopMsg << QStringLiteral("wifi") << m_wifiWasPowered;
        QDBusPendingCall stopCall = QDBusConnection::sessionBus().asyncCall(stopMsg, 2000);
        QDBusPendingCallWatcher *stopWatcher = new QDBusPendingCallWatcher(stopCall, this);
        connect(stopWatcher, &QDBusPendingCallWatcher::finished, this, [this, stopWatcher]() {
            const bool failed = stopWatcher->isError();
            if (failed) {
                const QString errName = stopWatcher->error().name();
                const QString errMsg = stopWatcher->error().message();
                m_connectiondDenied = isConnectiondDeniedError(errName);
                setLastDbusError(errMsg.isEmpty() ? errName : (errName + QStringLiteral(": ") + errMsg));
                qDebug() << "HotspotManager: Connectiond stopTethering unavailable ("
                         << errName << "), falling back to ConnMan";
            } else {
                m_connectiondDenied = false;
                if (m_sandboxBlocked) {
                    m_sandboxBlocked = false;
                    emit sandboxBlockedChanged(false);
                }
            }
            stopWatcher->deleteLater();
            if (failed && !m_targetHotspotState) {
                setWifiTechPropertyAsync(QStringLiteral("Tethering"), false);
            }
        });

        // Single scheduled restoration check; restoreWifiStateIfNeeded retries with bounded cap
        if (!m_wifiWasPowered) {
            scheduleWifiRestore(1200);
        }
    }

    // Check status after initial delay to give ConnMan/Connectiond time to bring up or stop AP
    QTimer::singleShot(active ? 3000 : 2000, this, &HotspotManager::checkStatus);
}

void HotspotManager::restoreWifiStateIfNeeded()
{
    // Guard 1: NEVER restore (turn off) Wi-Fi if Hotspot is currently active or being enabled!
    if (m_isHotspotActive || m_targetHotspotState) {
        qDebug() << "HotspotManager: restoreWifiStateIfNeeded skipped: Hotspot is currently active.";
        return;
    }

    if (m_sandboxBlocked) {
        QSettings settings(carhotspotSettingsFilePath(), QSettings::IniFormat);
        if (settings.value("wifiStateNeedsRestoration", false).toBool()) {
            settings.setValue("wifiStateNeedsRestoration", false);
            settings.sync();
        }
        return;
    }

    // Guard 2: Query ConnMan directly for both Tethering and Powered states
    bool ok = false;
    const QVariantMap props = getWifiTechProperties(&ok);
    const bool tethering = ok && props.value(QStringLiteral("Tethering"), false).toBool();
    const bool powered = ok && props.value(QStringLiteral("Powered"), false).toBool();
    if (tethering) {
        qDebug() << "HotspotManager: restoreWifiStateIfNeeded aborted: ConnMan reports Tethering is still active!";
        m_isHotspotActive = true;
        emit hotspotActiveChanged(m_isHotspotActive);
        return;
    }

    // Guard 3: Only restore if a restoration was explicitly scheduled by Car Hotspot
    QSettings settings(carhotspotSettingsFilePath(), QSettings::IniFormat);
    bool needsRestoration = settings.value("wifiStateNeedsRestoration", false).toBool();
    if (!needsRestoration) {
        return;
    }

    // Guard 4: Check if Wi-Fi was powered before tethering
    bool wifiWasPowered = settings.value("wifiWasPoweredBeforeTethering", false).toBool();
    if (wifiWasPowered) {
        qDebug() << "HotspotManager: Wi-Fi was originally ON before tethering, leaving it ON.";
        settings.setValue("wifiStateNeedsRestoration", false);
        settings.sync();
        return;
    }

    qint64 elapsedSinceStop = QDateTime::currentMSecsSinceEpoch() - m_lastStopTimestamp;

    // If Wi-Fi is already OFF and at least 3.5s have passed since tethering stopped
    // (so ConnMan has finished its AP -> station mode transition), restoration is complete!
    if (!powered) {
        if (m_lastStopTimestamp == 0 || elapsedSinceStop >= 3500) {
            settings.setValue("wifiStateNeedsRestoration", false);
            settings.sync();
            m_wifiRestoreRetries = 0;
            qDebug() << "HotspotManager: Confirmed Wi-Fi is OFF after tethering. Restoration complete.";
        } else {
            scheduleWifiRestore(int(3500 - elapsedSinceStop) + 200);
        }
        return;
    }

    m_wifiRestoreRetries++;
    if (m_wifiRestoreRetries > MAX_WIFI_RESTORE_RETRIES) {
        qWarning() << "HotspotManager: Exceeded Wi-Fi power-off retries (" << MAX_WIFI_RESTORE_RETRIES
                   << "), clearing restoration flag to prevent infinite loop.";
        settings.setValue("wifiStateNeedsRestoration", false);
        settings.sync();
        if (m_wifiRestoreTimer) {
            m_wifiRestoreTimer->stop();
        }
        return;
    }

    qDebug() << "HotspotManager: Wi-Fi was OFF before tethering but is currently ON (attempt"
             << m_wifiRestoreRetries << "/" << MAX_WIFI_RESTORE_RETRIES << "). Powering off Wi-Fi...";

    setWifiTechPropertyAsync(QStringLiteral("Powered"), false);
    scheduleWifiRestore(1500);

    emit restoreWifiRequested(false);
}

void HotspotManager::onPropertyChanged(const QString &name, const QDBusVariant &value)
{
    if (name == "Tethering") {
        const bool prevClientConnected = isWifiClientConnected();
        bool tethering = value.variant().toBool();
        if (m_isHotspotActive != tethering) {
            m_isHotspotActive = tethering;
            if (m_isHotspotActive) {
                m_watchdogRetryCount = 0;
                m_startFailureReported = false;
                m_wifiRestoreRetries = 0;
                if (m_wifiRestoreTimer && m_wifiRestoreTimer->isActive()) {
                    m_wifiRestoreTimer->stop();
                }
            } else {
                m_lastStopTimestamp = QDateTime::currentMSecsSinceEpoch();
            }
            emit hotspotActiveChanged(m_isHotspotActive);
            m_statusMessage = m_isHotspotActive ? "Hotspot is ON" : "Hotspot is OFF";
            emit statusMessageChanged(m_statusMessage);

            if (!tethering && !m_targetHotspotState) {
                m_wifiRestoreRetries = 0;
                scheduleWifiRestore(1000);
            }
            refreshTetheringClients();
        }
        if (prevClientConnected != isWifiClientConnected()) {
            emit wifiClientConnectedChanged(isWifiClientConnected());
        }
    } else if (name == "Connected") {
        const bool prevClientConnected = isWifiClientConnected();
        m_wifiConnected = value.variant().toBool();
        if (prevClientConnected != isWifiClientConnected()) {
            emit wifiClientConnectedChanged(isWifiClientConnected());
        }
    } else if (name == "Powered") {
        bool powered = value.variant().toBool();
        if (powered && !m_isHotspotActive && !m_targetHotspotState
                && m_wifiRestoreRetries < MAX_WIFI_RESTORE_RETRIES) {
            // If ConnMan/Connectiond re-powered Wi-Fi right after AP teardown while restoration is pending, turn it back off
            scheduleWifiRestore(500);
        }
    } else if (name == "TetheringIdentifier") {
        const QString id = value.variant().toString();
        if (m_tetheringIdentifier != id) {
            m_tetheringIdentifier = id;
            emit tetheringConfigChanged();
        }
    } else if (name == "TetheringPassphrase") {
        const QString pass = value.variant().toString();
        if (m_tetheringPassphrase != pass) {
            m_tetheringPassphrase = pass;
            emit tetheringConfigChanged();
        }
    }
}

void HotspotManager::onTetheringClientsChanged(const QStringList &, const QStringList &)
{
    refreshTetheringClients();
}

void HotspotManager::refreshTetheringClients()
{
    if (m_clientsRefreshInFlight) {
        return;
    }
    m_clientsRefreshInFlight = true;

    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("net.connman"),
        QStringLiteral("/"),
        QStringLiteral("net.connman.Manager"),
        QStringLiteral("GetTetheringClientsDetails")
    );
    QDBusPendingCall call = QDBusConnection::systemBus().asyncCall(msg, 2000);
    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);
    connect(watcher, &QDBusPendingCallWatcher::finished,
            this, &HotspotManager::onTetheringDetailsFinished);
}

void HotspotManager::onTetheringDetailsFinished(QDBusPendingCallWatcher *watcher)
{
    if (!watcher) {
        m_clientsRefreshInFlight = false;
        return;
    }

    if (watcher->isError()) {
        watcher->deleteLater();
        // Fallback for older ConnMan versions without GetTetheringClientsDetails
        QDBusMessage msg = QDBusMessage::createMethodCall(
            QStringLiteral("net.connman"),
            QStringLiteral("/"),
            QStringLiteral("net.connman.Manager"),
            QStringLiteral("GetTetheringClients")
        );
        QDBusPendingCall call = QDBusConnection::systemBus().asyncCall(msg, 2000);
        QDBusPendingCallWatcher *fbWatcher = new QDBusPendingCallWatcher(call, this);
        connect(fbWatcher, &QDBusPendingCallWatcher::finished,
                this, &HotspotManager::onTetheringClientsFallbackFinished);
        return;
    }

    m_clientsRefreshInFlight = false;
    const QDBusMessage reply = watcher->reply();
    watcher->deleteLater();

    QVariantList nextClients;
    if (!reply.arguments().isEmpty()) {
        const QVariantMap detailsMap = dbusArgToVariantMap(reply.arguments().at(0));
        for (auto it = detailsMap.constBegin(); it != detailsMap.constEnd(); ++it) {
            const QString mac = it.key().trimmed().toUpper();
            if (mac.isEmpty()) {
                continue;
            }
            const QVariantMap info = dbusArgToVariantMap(it.value());
            const int techCode = info.value(QStringLiteral("Technology"), 3).toInt();
            // ConnMan may keep stale Wi-Fi DHCP leases on the bridge while Wi-Fi tethering is OFF
            if (techCode == 3 && !m_isHotspotActive) {
                continue;
            }
            const int version = info.value(QStringLiteral("Version"), 0).toInt();
            QVariantMap entry;
            entry.insert(QStringLiteral("mac"), mac);
            entry.insert(QStringLiteral("address"), info.value(QStringLiteral("Address")).toString());
            entry.insert(QStringLiteral("technology"), tetheringTechName(techCode));
            entry.insert(QStringLiteral("band"), tetheringBandLabel(techCode, version));
            nextClients.append(entry);
        }
    }

    if (m_tetheringClients != nextClients) {
        m_tetheringClients = nextClients;
        emit tetheringClientsChanged();
    }
}

void HotspotManager::onTetheringClientsFallbackFinished(QDBusPendingCallWatcher *watcher)
{
    m_clientsRefreshInFlight = false;
    if (!watcher) {
        return;
    }

    QVariantList nextClients;
    if (!watcher->isError()) {
        const QDBusReply<QStringList> reply = watcher->reply();
        if (reply.isValid()) {
            for (const QString &rawMac : reply.value()) {
                const QString mac = rawMac.trimmed().toUpper();
                if (mac.isEmpty()) {
                    continue;
                }
                QVariantMap entry;
                entry.insert(QStringLiteral("mac"), mac);
                entry.insert(QStringLiteral("address"), QString());
                entry.insert(QStringLiteral("technology"), QStringLiteral("wifi"));
                entry.insert(QStringLiteral("band"), QString());
                nextClients.append(entry);
            }
        }
    }
    watcher->deleteLater();

    if (m_tetheringClients != nextClients) {
        m_tetheringClients = nextClients;
        emit tetheringClientsChanged();
    }
}

QString HotspotManager::rotateTetheringPassphrase()
{
    static const char kAlphabet[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
    const int alphabetLen = int(sizeof(kAlphabet) - 1);
    const QByteArray seed = QUuid::createUuid().toRfc4122();
    QString nextPass;
    nextPass.reserve(10);
    for (int i = 0; i < 10; ++i) {
        const unsigned char b = static_cast<unsigned char>(seed.at(i % seed.size()));
        nextPass.append(QLatin1Char(kAlphabet[b % alphabetLen]));
    }

    setWifiTechPropertyAsync(QStringLiteral("TetheringPassphrase"), nextPass);
    m_tetheringPassphrase = nextPass;
    emit tetheringConfigChanged();
    return nextPass;
}
