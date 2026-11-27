#include "hotspotmanager.h"
#include <QtDBus/QDBusReply>
#include <QDateTime>
#include <QSettings>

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

static void setWifiTechPropertyAsync(const QString &name, bool value)
{
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("net.connman"),
        QStringLiteral("/net/connman/technology/wifi"),
        QStringLiteral("net.connman.Technology"),
        QStringLiteral("SetProperty")
    );
    msg << name << QVariant::fromValue(QDBusVariant(value));
    QDBusConnection::systemBus().asyncCall(msg);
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

    checkStatus();
}

bool HotspotManager::queryWifiPoweredState()
{
    return getWifiTechProperties().value(QStringLiteral("Powered"), false).toBool();
}

void HotspotManager::enableWifiTetheringDbus()
{
    const QVariantMap props = getWifiTechProperties();
    const bool isPowered = props.value(QStringLiteral("Powered"), false).toBool();
    const bool isTethering = props.value(QStringLiteral("Tethering"), false).toBool();

    if (isTethering) {
        return;
    }

    // 1. Ask Connectiond first (it also brings up cellular data + DHCP/NAT for the
    // shared connection). Inside a Sailjail sandbox com.jolla.Connectiond is not part
    // of the Bluetooth/Internet permission set, so this call usually fails there; that
    // is fine because ConnMan's own Tethering property below does the actual work and
    // Wi-Fi power restoration is handled by restoreWifiStateIfNeeded().
    if (m_watchdogRetryCount == 0 && (isPowered == m_wifiWasPowered)) {
        QDBusMessage startMsg = QDBusMessage::createMethodCall(
            QStringLiteral("com.jolla.Connectiond"),
            QStringLiteral("/Connectiond"),
            QStringLiteral("com.jolla.Connectiond"),
            QStringLiteral("startTethering")
        );
        startMsg << QStringLiteral("wifi");
        QDBusMessage connReply = QDBusConnection::sessionBus().call(startMsg, QDBus::Block, 2000);
        if (connReply.type() == QDBusMessage::ErrorMessage) {
            qDebug() << "HotspotManager: Connectiond startTethering unavailable ("
                     << connReply.errorName() << "), relying on ConnMan Tethering property";
        }
    }

    // 2. Direct D-Bus call to ConnMan Wi-Fi Technology (permitted by Internet/Connman permission)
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
}

void HotspotManager::checkStatus()
{
    const bool tethering = getWifiTechProperties().value(QStringLiteral("Tethering"), false).toBool();

    if (m_isHotspotActive != tethering) {
        m_isHotspotActive = tethering;
        emit hotspotActiveChanged(m_isHotspotActive);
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

        // 1. Ask Connectiond to stop tethering, telling it whether Wi-Fi should stay
        // powered. Best-effort only: it is not reachable from a sandboxed process.
        QDBusMessage stopMsg = QDBusMessage::createMethodCall(
            QStringLiteral("com.jolla.Connectiond"),
            QStringLiteral("/Connectiond"),
            QStringLiteral("com.jolla.Connectiond"),
            QStringLiteral("stopTethering")
        );
        stopMsg << QStringLiteral("wifi") << m_wifiWasPowered;
        QDBusMessage connReply = QDBusConnection::sessionBus().call(stopMsg, QDBus::Block, 2000);
        if (connReply.type() == QDBusMessage::ErrorMessage) {
            qDebug() << "HotspotManager: Connectiond stopTethering unavailable ("
                     << connReply.errorName() << "), Wi-Fi power handled by restoration logic";
        }

        // 2. Direct D-Bus call to ConnMan Wi-Fi Technology as fallback
        setWifiTechPropertyAsync(QStringLiteral("Tethering"), false);

        // Single scheduled restoration check; restoreWifiStateIfNeeded retries with bounded cap
        if (!m_wifiWasPowered) {
            scheduleWifiRestore(1200);
        }
    }

    // Check status after initial 2000ms delay to give ConnMan time to change states
    QTimer::singleShot(2000, this, &HotspotManager::checkStatus);
}

void HotspotManager::restoreWifiStateIfNeeded()
{
    // Guard 1: NEVER restore (turn off) Wi-Fi if Hotspot is currently active or being enabled!
    if (m_isHotspotActive || m_targetHotspotState) {
        qDebug() << "HotspotManager: restoreWifiStateIfNeeded skipped: Hotspot is currently active.";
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
        }
    } else if (name == "Powered") {
        bool powered = value.variant().toBool();
        if (powered && !m_isHotspotActive && !m_targetHotspotState
                && m_wifiRestoreRetries < MAX_WIFI_RESTORE_RETRIES) {
            // If ConnMan/Connectiond re-powered Wi-Fi right after AP teardown while restoration is pending, turn it back off
            scheduleWifiRestore(500);
        }
    }
}
