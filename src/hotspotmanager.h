#ifndef HOTSPOTMANAGER_H
#define HOTSPOTMANAGER_H

#include <QObject>
#include <QtDBus/QDBusConnection>
#include <QtDBus/QDBusMessage>
#include <QtDBus/QDBusVariant>

class QTimer;

class HotspotManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool isHotspotActive READ isHotspotActive NOTIFY hotspotActiveChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(bool wifiWasPoweredBefore READ wifiWasPoweredBefore NOTIFY wifiWasPoweredBeforeChanged)

public:
    explicit HotspotManager(QObject *parent = nullptr);

    bool isHotspotActive() const { return m_isHotspotActive; }
    // An enable request that ConnMan has not confirmed yet (AP initializing / watchdog retries)
    bool startPending() const { return m_targetHotspotState && !m_isHotspotActive; }
    QString statusMessage() const { return m_statusMessage; }
    bool wifiWasPoweredBefore() const { return m_wifiWasPowered; }

public slots:
    void setHotspotActive(bool active);
    void checkStatus();
    void updateHotspotState(bool active);
    bool queryWifiPoweredState();

signals:
    void hotspotActiveChanged(bool active);
    void statusMessageChanged(const QString &msg);
    void restoreWifiRequested(bool powered);
    void wifiWasPoweredBeforeChanged(bool powered);
    void hotspotStartFailed(const QString &reason);

private slots:
    void onPropertyChanged(const QString &name, const QDBusVariant &value);

private:
    bool m_startFailureReported = false;
    void enableWifiTetheringDbus();
    void restoreWifiStateIfNeeded();
    void scheduleWifiRestore(int delayMs);

    static const int MAX_WIFI_RESTORE_RETRIES = 5;

    bool m_isHotspotActive = false;
    bool m_wifiWasPowered = false;
    bool m_wifiStateRestored = false;
    bool m_targetHotspotState = false;
    int m_watchdogRetryCount = 0;
    int m_wifiRestoreRetries = 0;
    qint64 m_lastStopTimestamp = 0;
    QTimer *m_wifiRestoreTimer = nullptr;
    QString m_statusMessage = "Ready";
};

#endif // HOTSPOTMANAGER_H
