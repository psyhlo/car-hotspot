# Car Hotspot (`harbour-carhotspot`) — Project Handbook

Car Hotspot is a Sailfish OS application (current version `0.6.3`, GPLv3) that automatically turns the phone's Wi-Fi hotspot on when a designated car Bluetooth device connects, and turns it off after a configurable grace period when the car disconnects.

---

## Golden Rules & Invariants

1. **Always use `build-hotspot.sh` for building & packaging** — run it through Git Bash on Windows:
   ```powershell
   & "C:\Program Files\Git\bin\bash.exe" build-hotspot.sh <command>
   ```
   **NEVER** manually edit `rpm/harbour-carhotspot.spec` to toggle `%define with_service` or `Release` when building OpenRepos packages; `build-hotspot.sh build-openrepos` handles toggling, per-target builds, restoring `rpm/harbour-carhotspot.spec` back to `with_service 0` / `Release: 1`, and restoring Harbour RPMs from `RPMS-store/`.
2. **Keep `rpm/harbour-carhotspot.spec` in Harbour state by default:**
   - `%define with_service 0`
   - `Release: 1`
   - `rpm/harbour-carhotspot.spec` is the **single source of truth** for `Version` (`harbour-carhotspot.pro` parses it automatically). Always update `%changelog` to match `Version-Release`.
3. **Jolla Harbour Compliance (`with_service=0`) is mandatory:**
   - **Zero** `QProcess`, shell scripts, SUID helpers, root calls, `%post`/`%preun` scriptlets, or non-Harbour D-Bus/Sailjail permissions.
   - Official Harbour RPMs (`RPMS/harbour-carhotspot-<ver>-1.aarch64.rpm` and `.armv7hl.rpm`) MUST pass `sfdk check` + `rpmlint` with **0 errors and 0 warnings**.
4. **Line endings & Git hygiene:**
   - Keep **Unix LF (`\n`)** on all source, QML, spec, desktop, and script files.
   - Never run `git push` unless the user explicitly asks.
   - Always communicate with the user in **Bulgarian**.

---

## Quick Command Reference (Windows PowerShell)

```powershell
# 1. Build Harbour packages (aarch64 + armv7hl) and populate RPMS/ & RPMS-store/
& "C:\Program Files\Git\bin\bash.exe" build-hotspot.sh build-all

# 2. Build all 4 OpenRepos packages (SFOS 5.1 + 5.0, aarch64 + armv7hl) into RPMS-openrepos/
& "C:\Program Files\Git\bin\bash.exe" build-hotspot.sh build-openrepos

# 3. Validate a Harbour RPM manually (use forward slashes in path + -c no-fix-version)
& "E:\SailfishOS\bin\sfdk.exe" -c no-fix-version -c target=SailfishOS-5.1.0.11-aarch64 -c device= check RPMS/harbour-carhotspot-0.6.3-1.aarch64.rpm
```

### Sailfish SDK Build Engine Recovery
If `sfdk` hangs or times out connecting to the VirtualBox VM:
```powershell
& "D:\Program Files\Oracle\VirtualBox\VBoxManage.exe" controlvm "Sailfish SDK Build Engine" poweroff
Start-Sleep -Seconds 3
& "E:\SailfishOS\bin\sfdk.exe" engine start
```

### Connected Jolla Phone (`192.168.2.15`)
- User: `defaultuser` (`uid=100000`), Developer Mode password: `1234`
- SSH via PuTTY: `plink.exe -batch -pw 1234 defaultuser@192.168.2.15 "tr -d '\r' | bash -s"`
- SCP via PuTTY: `pscp.exe -batch -pw 1234 <local_file> defaultuser@192.168.2.15:/tmp/`
- Root commands require a PTY for `devel-su` (e.g. `python3` `pty.fork()` or `ssh -tt`).

---

## Further Documentation

- [docs/architecture.md](docs/architecture.md) — Repository layout, dual-flavour IPC, C++/QML modules, automation state machine, and manual diagnostics.
- [docs/sailfish-quirks.md](docs/sailfish-quirks.md) — Sailjail, ConnMan, `timed` RTC wakeups, BlueZ / Android AppSupport coexistence, Qt 5.6, and Windows SDK pitfalls.
