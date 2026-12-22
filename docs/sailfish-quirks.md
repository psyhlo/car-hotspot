# Sailfish OS & SDK Quirks (Verified on Jolla Phone 2026 / SFOS 5.2.0.23 Finlayson)

This file records hard-won platform facts verified directly on hardware so future changes never reintroduce solved bugs.

---

## 1. Sailjail & D-Bus Permissions

- **Permitted system D-Bus services** under `Permissions=Bluetooth;Internet`:
  - `org.bluez` (`GetManagedObjects`, `Connect`, `Disconnect`, `Properties.Set` for `Trusted`, `Adapter1.StartDiscovery`/`StopDiscovery`/`Powered`)
  - `net.connman` (`Manager.GetProperties`, `GetTechnologies`, `GetTetheringClients`, `GetTetheringClientsDetails`, `TetheringClientsChanged` — read-only; `Technology.SetProperty` for `Tethering` returns `net.connman.Error.PermissionDenied` inside Sailjail and for ordinary unprivileged callers)
  - `org.ofono`, `com.nokia.mce`, `com.nokia.time`
- **`com.jolla.Connectiond` / `com.jolla.settings` inside Sailjail (verified on SFOS 5.2.0.23):**
  - Neither `com.jolla.Connectiond` nor `com.jolla.settings` is exposed under `Bluetooth;Internet` (or any Harbour-permitted Sailjail permission); both return `org.freedesktop.DBus.Error.ServiceUnknown` inside Sailjail, while ConnMan `Technology.SetProperty("Tethering", ...)` returns `net.connman.Error.PermissionDenied`.
  - Consequently, Jolla Store (Harbour) builds cannot programmatically toggle Wi-Fi Hotspot inside Sailjail. `HotspotManager` inspects reply errors via `QDBusPendingCallWatcher`, sets `sandboxBlocked`, stops retrying immediately, and surfaces an honest error/notification pointing users to the Top Menu toggle or the full GitHub Releases / OpenRepos build.
  - Outside Sailjail (the full GitHub / OpenRepos user service), `HotspotManager` calls `com.jolla.Connectiond` `startTethering`/`stopTethering` **asynchronously** via `QDBusPendingCallWatcher` (2s cap) and falls back to `net.connman.Technology` `SetProperty("Tethering", ...)` on error.
- **Cross-process UI ↔ Daemon IPC:**
  - `Base.permission` allows `org.sailfishos.coveraction.*` **signals** only, not method calls. Never add cross-process D-Bus method calls between UI and daemon.
- **No `QProcess` / shells / root in Harbour:**
  - Harbour validator rejects `QProcess`, `%post`/`%preun`, `/bin/sh` dependencies, and `ExecDBus` in `.desktop`.

---

## 2. Wi-Fi Hotspot Clients & OS Limits (No Root)

- **ConnMan `GetTetheringClientsDetails()`:**
  - Returns `a{sv}` where each outer map value is a `QDBusVariant` wrapping an inner `QDBusArgument` map (`Address`, `AddressType`, `Technology`, `Version`).
  - In Qt 5.6, `dbusArgToVariantMap()` MUST unwrap `QDBusVariant` first and read entries using `QString key; QDBusVariant val; arg >> key >> val;` (`operator>>(QVariant&)` does not deserialize nested `QDBusVariant` properly).
  - Fallback to `GetTetheringClients()` (`QStringList` of MACs) for older Sailfish OS releases.
- **Technology enum (`enum connman_service_type`):**
  - `2 = ethernet`, `3 = wifi`, `4 = bluetooth`, `8 = usb/gadget`.
- **Stale Wi-Fi DHCP leases:**
  - When Bluetooth tethering is active while Wi-Fi tethering is OFF, ConnMan can still report the previous Wi-Fi client's lease under `Technology = 3`. Always filter out `techCode == 3` when `!m_isHotspotActive`.
- **Why single-client Wi-Fi kick / `iptables` MAC drop is not available without root:**
  - `net.connman.Manager` and `net.connman.Technology` have no kick/deauth/MAC-filter D-Bus methods (Jolla's own `TetheringClientsPage.qml` is read-only).
  - `fi.w1.wpa_supplicant1` returns `org.freedesktop.DBus.Error.AccessDenied` for `defaultuser` (`uid=100000`).
  - `iw` and `iptables` require `CAP_NET_ADMIN` (`root`), and Sailjail sets `NoNewPrivs` + drops capabilities.
  - Therefore, Wi-Fi client enforcement uses **MAC blocklist alerts + optional Hotspot auto-stop**, plus one-tap **Restart Hotspot** and **New Password** (`TetheringPassphrase` rotation).

---

## 3. `timed` Deep-Sleep RTC Wakeups (`src/timeddbus.h`)

- `com.nokia.time` **rejects** `APPLICATION` attribute values containing hyphens (`"harbour-carhotspot"` fails silently/errors). Always use `"carhotspot"`.
- `com.nokia.time` has **no** `cookie(uint)` signal for wakeup callbacks.
- Hardware RTC wakeup requires `flags = TIMED_EVENT_FLAG_BOOT (0x040) | TIMED_EVENT_FLAG_KEEP_ALIVE (0x800)` (= `2112`) with **empty `actions`** (no shell `Run_Command` action!).
- Listen to `next_bootup_event(int32, int32)` on `com.nokia.time` and compare wall-clock `QDateTime::currentMSecsSinceEpoch()` against `m_graceDeadlineMs`.

---

## 4. Bluetooth & Android AppSupport (Garmin Watch) Coexistence

- The combo Wi-Fi/BT chip is shared with `com.android.bluetooth`. Aggressive paging starves Android BLE connections (e.g., Garmin watch sync).
- **Rules:**
  - **Passive by default (`activeCarScan = false`):** no blind discovery pulses or `Connect()` paging unless the user explicitly enables *Active Bluetooth scanning* in `MainPage`.
  - Never page or connect **LE-only** devices (`isConnectableDevice` skips them).
  - Never page while Hotspot is active or starting (`startPending()`).
  - Never page while connected to a client Wi-Fi network (`isWifiClientConnected()`) or during an active voice call (`oFono VoiceCallManager.GetCalls`).
  - Never re-arm paging on charger attach while Hotspot, client Wi-Fi, PC USB (`usb0`), or a voice call is active.
  - Pause blind overnight scans (`00:00–06:00`).
  - Keep `m_pageOnWake = false` by default (screen wake != near car).
  - Sequence discovery cleanly: `StartDiscovery` (6s) → `StopDiscovery` → `Connect()` (never `Connect()` during active discovery).
  - Bounding: `2` attempts on real triggers (car charger / BT power-on / car pick), `1` attempt on passive timer re-arms (`30 min -> 1 h -> 2 h` backoff).

---

## 5. Qt 5.6 (Sailfish OS Target) Compatibility

- **No `QDateTime::currentSecsSinceEpoch()`** -> use `QDateTime::currentMSecsSinceEpoch() / 1000`.
- **No `QRandomGenerator`** -> use `QUuid::createUuid().toRfc4122()` bytes.
- **`QFileInfo::lastModified()` has 1-second resolution** -> always track both `lastModified()` and `size()`, and watch both the parent directory and `carhotspot.ini` in `QFileSystemWatcher`.
- **Never call `.toMap()` or `.toStringList()` directly on `QDBusMessage::arguments()` entries** for `a{sv}` / `as` (e.g., `org.freedesktop.DBus.Properties.PropertiesChanged`) -> in Qt 5.6 they are wrapped in `QDBusArgument`, so `.toMap()` silently returns an empty map! Always deserialize via `QDBusArgument` + `QDBusVariant`.
- **Never use blocking `QDBusInterface` constructors** in hot paths -> use `QDBusMessage::createMethodCall` + `asyncCall` or bounded `call(..., timeoutMs)`.

---

## 6. Windows + `sfdk` + Device SSH Traps

- **Use `build-hotspot.sh` via Git Bash** (`C:\Program Files\Git\bin\bash.exe`), never raw `sfdk` without `-c no-fix-version` (otherwise `sfdk` appends git snapshot `+main...` versions that fail Harbour's `RPM file name` check).
- **Forward slashes for `sfdk check`:** pass `RPMS/file.rpm`, not `RPMS\file.rpm`.
- **Clean `*.o moc_* Makefile harbour-carhotspot`** when switching between `aarch64` and `armv7hl` (or let `build-hotspot.sh` do it).
- **`plink.exe` CRLF:** always pipe PowerShell here-strings through `-replace "\`r\`n","\`n"` and `tr -d '\r' | bash -s`.
- **`devel-su` needs a PTY:** piping password via plain `stdin` fails; use `ssh -tt` (as in `build-hotspot.sh`) or `python3` `pty.fork()`.
- **No `timeout` binary on Sailfish OS:** use background PID + `sleep` + `kill` for timed test runs.
