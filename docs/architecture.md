# Architecture — Car Hotspot (`harbour-carhotspot`)

## Repository Map

| Path | Purpose |
|---|---|
| `src/main.cpp` | Entry point: GUI mode (`QGuiApplication` + `SailfishApp`), `--daemon` headless mode (`QCoreApplication`), `--selftest` CLI self-test, optional `CARHOTSPOT_DEV_SHOTS` screenshot harness. |
| `src/appcontroller.{h,cpp}` | Central coordinator: settings (`carhotspot.ini`), `QFileSystemWatcher`, D-Bus signal IPC, safety guards, bounded car paging, grace-period timer + `timed` RTC wakeup, Hotspot MAC blocklist enforcement. |
| `src/bluetoothmanager.{h,cpp}` | Async BlueZ `GetManagedObjects` + `PropertiesChanged` / `InterfacesAdded` / `InterfacesRemoved`, auto-`Trusted=true`, LE-only device filter, bounded discovery pulse, subsystem recovery. |
| `src/hotspotmanager.{h,cpp}` | Async `Connectiond` `startTethering`/`stopTethering` with ConnMan `net.connman.Technology` fallback, bounded Wi-Fi power restoration, live `GetTetheringClientsDetails` + `TetheringClientsChanged`, passphrase rotation. |
| `src/systemmonitor.{h,cpp}` | D-Bus monitors for MCE (display/charging), UPnP/UPower/BME battery level, oFono roaming & active voice calls, ConnMan cellular state, `usb0` PC detection, and NGF haptic feedback. |
| `src/dbusadapter.{h,cpp}` | Narrow D-Bus adapter on `org.sailfishos.coveraction.carhotspot` (`openApp`, `activate`, `backgroundStatus`, and UI↔daemon broadcast signals). |
| `src/timeddbus.h` | `com.nokia.time` RTC deep-sleep wakeup helper (`TIMED_EVENT_FLAG_BOOT | TIMED_EVENT_FLAG_KEEP_ALIVE` + `next_bootup_event`). |
| `src/carhotspotsettings.h` | Canonical settings path (`QStandardPaths::AppConfigLocation/carhotspot.ini`) shared by UI and daemon inside Sailjail. |
| `qml/pages/MainPage.qml` | Status banner, car selector (single/multi-car), auto-toggle & grace period sliders, battery/roaming/cellular guards, activity log. |
| `qml/pages/ToolsPage.qml` | Manual Control & Diagnostics: BT subsystem recovery, Hotspot ON/OFF/Restart/New Password, Connected Hotspot Clients list + MAC blocklist, diagnostics log. |
| `qml/cover/CoverPage.qml` | Active cover showing car/hotspot status and quick toggle action. |
| `harbour-carhotspot.desktop` | Harbour Sailjail profile (`Permissions=Bluetooth;Internet`). |
| `harbour-carhotspot-service.desktop` | OpenRepos UI Sailjail profile (`Permissions=Bluetooth;Internet;AppLaunch`). |
| `service/harbour-carhotspot-daemon.desktop` | OpenRepos daemon Sailjail profile (`Permissions=Bluetooth;Internet`). |
| `service/harbour-carhotspot.service` | `systemd --user` unit running `harbour-carhotspot --daemon`. |
| `service/90-harbour-carhotspot-ap0.rules` | OpenRepos-only `udev` rule triggering `/usr/libexec/harbour-carhotspot-ap0-mac` on `ap0` creation. |
| `service/harbour-carhotspot-ap0-mac` | OpenRepos-only helper script that fixes `ap0` MAC to `02:<wlan0-tail>` when `fixedHotspotMac=true` in `carhotspot.ini`. |
| `rpm/harbour-carhotspot.spec` | Unified spec supporting `%with_service 0` (Harbour) and `%with_service 1` (OpenRepos). |
| `build-hotspot.sh` | Master build, validation (`sfdk check`), packaging, and device deploy script. |

---

## Dual-Flavour Design

One codebase builds two non-coinstallable variants of `harbour-carhotspot`:

| Aspect | Jolla Harbour (`with_service=0`) | OpenRepos (`with_service=1`) |
|---|---|---|
| `Release` | `1` | `1or` (SFOS 5.1) / `1sfos50or` (SFOS 5.0) |
| Sailjail Permissions | `Bluetooth;Internet` | `Bluetooth;Internet;AppLaunch` |
| Background Service | None (automation runs in app process) | `systemd --user` `harbour-carhotspot.service` |
| RPM Scriptlets | None (Harbour requirement) | `%post` / `%preun` enable/disable unit + settings migration |
| Output Directory | `RPMS/` (and `RPMS-store/`) | `RPMS-openrepos/` |

### UI ↔ Daemon Synchronization
Inside Sailjail (`Base.permission`), apps on `org.sailfishos.coveraction.*` can **broadcast signals** to each other, **not** call methods. Therefore:
- Authoritative state (`carhotspot.ini` in `QStandardPaths::AppConfigLocation`) is watched via `QFileSystemWatcher` on both directory and file, gated by `mtime + size` (`hasSettingsFileChanged()`).
- Fast-path notifications use `CarHotspotDBusAdapter` signals (`manualToggleRequested`, `settingsChanged`, `logChanged`, `daemonStateChanged`).
- Only one process owns automation at a time (`AppController::handlesAutomation()`): the daemon when `--daemon` or when `isDaemonActive` in OpenRepos, or the UI process in Harbour.

---

## Automation State Machine

1. **Car Detection:** By default, Car Hotspot runs in **100% passive D-Bus mode** (`activeCarScan = false`): BlueZ emits `PropertiesChanged` (`Connected=true`) -> `BluetoothManager` updates target status -> `AppController::onTargetConnectionChanged(true)`. Active Bluetooth scanning/paging is strictly opt-in via the *Active Bluetooth scanning* toggle for car kits that never initiate connections themselves.
2. **Safety Guards (`checkSafetyConditions`):**
   - Minimum battery level (5–50%, bypassed while charging).
   - Roaming guard (`blockInRoaming`).
   - `ensureCellularConnected()`: skips `connectToType("cellular")` if cellular is already `Powered && Connected`.
3. **Hotspot Enable (`HotspotManager`):**
   - Captures `wifiWasPoweredBeforeTethering` once per session.
   - Calls `com.jolla.Connectiond.startTethering("wifi")` asynchronously with `net.connman.Technology.SetProperty("Tethering", true)` fallback.
   - Watchdog retries up to 4 times (`3000ms` initial, `2000ms` interval).
4. **Car Disconnect & Grace Period:**
   - 7s disconnect debounce (`m_disconnectDebounceTimer`).
   - Starts `m_delayedStopTimer` (`stopDelayMinutes * 60000 ms`) AND schedules a `timed` RTC wakeup (`m_graceDeadlineMs`) so deep sleep does not freeze the timer.
5. **Hotspot Disable & Wi-Fi Restoration:**
   - Calls `Connectiond.stopTethering("wifi", m_wifiWasPowered)` asynchronously with ConnMan fallback.
   - Bounded `m_wifiRestoreTimer` (max 5 attempts) turns Wi-Fi `Powered=false` if it was off before tethering.

---

## Manual Control & Diagnostics (`ToolsPage.qml`)

- **Bluetooth Subsystem Recovery:** Resets BlueZ / rfkill / ConnMan when BT hangs.
- **Hotspot Manual Control:** Turn ON/OFF, **Restart Hotspot**, **New Password** (`rotateTetheringPassphrase()` via ConnMan `TetheringPassphrase`), plus live SSID/password display.
- **Connected Hotspot Clients (`GetTetheringClientsDetails` + `TetheringClientsChanged`):**
  - Lists active tethered clients (IP, MAC, technology, Wi-Fi band `2.4 GHz` / `5 GHz` / `6 GHz`).
  - **MAC Blocklist (`blockedHotspotMacs`):** marks blocked MACs, sends notification, and optionally auto-stops Hotspot (`autoStopOnBlockedClient`) in both UI and 24/7 OpenRepos daemon.
  - *Note:* Bluetooth device blocking was deliberately omitted because the user pairs and connects Bluetooth devices to the phone intentionally; only Wi-Fi hotspot clients need access control.
