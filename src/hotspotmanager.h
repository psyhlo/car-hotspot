#ifndef HOTSPOTMANAGER_H
#define HOTSPOTMANAGER_H

#include <QObject>
#include <QVariantList>
#include <QtDBus/QDBusConnection>
#include <QtDBus/QDBusMessage>
#include <QtDBus/QDBusVariant>

class QDBusPendingCallWatcher;
class QTimer;

class HotspotManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool isHotspotActive READ isHotspotActive NOTIFY hotspotActiveChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(bool wifiWasPoweredBefore READ wifiWasPoweredBefore NOTIFY wifiWasPoweredBeforeChanged)
    Q_PROPERTY(QVariantList tetheringClients READ tetheringClients NOTIFY tetheringClientsChanged)
    Q_PROPERTY(int tetheringClientsCount READ tetheringClientsCount NOTIFY tetheringClientsChanged)
    Q_PROPERTY(QString tetheringIdentifier READ tetheringIdentifier NOTIFY tetheringConfigChanged)
    Q_PROPERTY(QString tetheringPassphrase READ tetheringPassphrase NOTIFY tetheringConfigChanged)
    Q_PROPERTY(bool sandboxBlocked READ isSandboxBlocked NOTIFY sandboxBlockedChanged)
    Q_PROPERTY(QString lastDbusError READ lastDbusError NOTIFY lastDbusErrorChanged)

public:
    explicit HotspotManager(QObject *parent = nullptr);

    bool isHotspotActive() const { return m_isHotspotActive; }
    bool isWifiClientConnected() const { return m_wifiConnected && !m_isHotspotActive; }
    // An enable request that ConnMan has not confirmed yet (AP initializing / watchdog retries)
    bool startPending() const { return m_targetHotspotState && !m_isHotspotActive; }
    QString statusMessage() const { return m_statusMessage; }
    bool wifiWasPoweredBefore() const { return m_wifiWasPowered; }
    QVariantList tetheringClients() const { return m_tetheringClients; }
    int tetheringClientsCount() const { return m_tetheringClients.size(); }
    QString tetheringIdentifier() const { return m_tetheringIdentifier; }
    QString tetheringPassphrase() const { return m_tetheringPassphrase; }
    bool isSandboxBlocked() const { return m_sandboxBlocked; }
    QString lastDbusError() const { return m_lastDbusError; }

public slots:
    void setHotspotActive(bool active);
    void checkStatus();
    void updateHotspotState(bool active);
    bool queryWifiPoweredState();
    void refreshTetheringClients();
    QString rotateTetheringPassphrase();

signals:
    void hotspotActiveChanged(bool active);
    void statusMessageChanged(const QString &msg);
    void restoreWifiRequested(bool powered);
    void wifiWasPoweredBeforeChanged(bool powered);
    void hotspotStartFailed(const QString &reason);
    void tetheringClientsChanged();
    void tetheringConfigChanged();
    void wifiClientConnectedChanged(bool connected);
    void sandboxBlockedChanged(bool blocked);
    void lastDbusErrorChanged(const QString &error);

private slots:
    void onPropertyChanged(const QString &name, const QDBusVariant &value);
    void onTetheringClientsChanged(const QStringList &changed, const QStringList &removed);
    void onTetheringDetailsFinished(QDBusPendingCallWatcher *watcher);
    void onTetheringClientsFallbackFinished(QDBusPendingCallWatcher *watcher);

private:
    bool m_startFailureReported = false;
    void setWifiTechPropertyAsync(const QString &name, const QVariant &value);
    void markSandboxBlocked(const QString &dbusError);
    void setLastDbusError(const QString &error);
    void enableWifiTetheringDbus();
    void restoreWifiStateIfNeeded();
    void scheduleWifiRestore(int delayMs);

    static const int MAX_WIFI_RESTORE_RETRIES = 5;

    bool m_isHotspotActive = false;
    bool m_wifiConnected = false;
    bool m_wifiWasPowered = false;
    bool m_wifiStateRestored = false;
    bool m_targetHotspotState = false;
    bool m_sandboxBlocked = false;
    bool m_connectiondDenied = false;
    QString m_lastDbusError;
    int m_watchdogRetryCount = 0;
    int m_wifiRestoreRetries = 0;
    qint64 m_lastStopTimestamp = 0;
    QTimer *m_wifiRestoreTimer = nullptr;
    QString m_statusMessage = "Ready";
    QVariantList m_tetheringClients;
    bool m_clientsRefreshInFlight = false;
    QString m_tetheringIdentifier;
    QString m_tetheringPassphrase;
};

#endif // HOTSPOTMANAGER_H
