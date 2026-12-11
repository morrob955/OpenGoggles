# OpenGoggles

**One-click persistent root + analog 5.8 GHz FPV + a proper menu for the DJI Goggles 3.**

Built by **Sluggy** — ☕ [buymeacoffee.com/sluggy](https://buymeacoffee.com/sluggy)

## Quick start

**Before you start:** a Windows PC with Python 3.9+, a USB-C cable, DJI Assistant 2
installed (it provides the USB drivers), and goggles on firmware **v01.00.1600**.
On any other firmware, update first via DJI Assistant 2 — this package intentionally
includes ZERO proprietary DJI firmware images, and the installer aborts safely on a
version mismatch.

1. **Download everything** — green **Code** button → **Download ZIP**, then extract the folder anywhere.
2. **Power on the goggles and plug them in** by USB-C.
3. **Double-click `Start OpenGoggles.bat`** — that's the whole PC side. It finds your
   Python, bootstraps `pyusb` into a local venv on first run, uses the bundled adb,
   and drives the one-click installer: firmware guard → session root over the DUML
   handshake → SELinux pre-flight → persistent root + the full analog stack → verify.
4. **On the goggles** — hold the **5D stick UP** (~0.6 s) to open the OpenGoggles
   menu, jump into **ANALOG FPV**, and run **AUTO SEARCH** to lock your drone's VTX.
   The found band/channel is saved automatically.

No PC needed afterwards. Power-cycle and the goggles come back into OpenGoggles on
their own: with analog mode remembered, every boot goes straight to your saved
channel — no searching, no clicking.

*For use on hardware you own. No warranty — you are responsible for your own goggles.*

## Using the menu

- **Hold 5D stick UP** (~0.6 s) opens the OpenGoggles menu; **hold BACK** (~1.2 s)
  toggles it closed again.
- In live analog video: a short **OK (center)** press opens the Analog Quick HUD
  instantly; a short **BACK** press jumps back to digital O4.
- UP / DOWN move through the rail and rows; LEFT / RIGHT tune values and are active
  inside the channel grid.
- Six categories: **ANALOG FPV** (bands A-X, channel grid, AUTO SEARCH, DVR),
  **ANALOG HUD**, **AUDIO & BEEPS** (volume, sound packs), **DISPLAY & UI** (themes,
  wallpapers, brightness), **WARNINGS & QOL**, **SYSTEM & LOGS** (stats, log cleaner,
  about).

## What the installer does

- **Session root, no permanent unlock:** ADB root comes up over the DUML diagnostic
  handshake (VID 2ca3, PID 0020); the SELinux pre-flight picks a writable domain and
  only touches `/vendor`.
- **Persistent root:** the stock `/vendor/lib64/gps.default.so` gets a surgical
  18-byte DT_NEEDED patch that loads `/vendor/odji/b.so` at boot, which runs
  `/vendor/odji/odji_boot.sh` in the `dji_services` domain. A full local + on-device
  backup of the stock file is taken first.
- **The stack:** modem hook, SDR daemon, UI mods (cascade menu, analog source view,
  sounds, wallpapers), themes — all installed under `/vendor/odji` and
  `/data/local/tmp/odji`. Zero `/system` writes, zero proprietary DJI blobs shipped.
- **Self-healing:** a black-screen watchdog restores the stock UI if the modded UI
  dies, and the boot script re-arms everything on every power cycle.
- **Maintenance:** `analog_bundle/analg3n-src/installer/installer.py --menu` offers
  Uninstall / Reinstall-Repair / Emergency Backup Restore / Status on the PC side.

## How persistence works

- The analog hook runs in the modem's **RAM**, never in its flash: power off and the
  modem is stock again, until the boot hook re-injects it automatically a few seconds
  into the next boot. Nothing is ever written to modem firmware, so removing the
  payload always leaves clean stock goggles.
- Every boot the patched `gps.default.so` loads `/vendor/odji/b.so`, which runs
  `odji_boot.sh`: bring-up, UI mod swap, watchdog — and **auto-launch**: if analog
  mode was remembered (`mode=1`, `startup=1` in `analog.conf`), it queues
  `set-mode analog` and the daemon restores your saved band/channel directly.
- A factory reset or firmware update wipes the installed files — run the installer
  again.

## Firmware

The analog hook and staged modem images are built and verified against
**v01.00.1600 (build 38460)** only. On any other build the installer aborts before
rooting and points you at DJI Assistant 2 to update first (or pass `--skip-fw-check`
at your own risk).

## Repo layout

| Path | Purpose |
|---|---|
| `Start OpenGoggles.bat` | Windows one-click launcher |
| `analog_bundle/analg3n-src/` | The shipped stack: vendored AnalG3N tree (`sdr/`, `mods/`, `installer/` + `payload/`) |
| `analog_bundle/` (top level) | Original MIT-era tooling: old daemon/hook binaries, `bringup_on.sh`, `observer.sh`, themes |
| `app/` | Helper tools: `enable_adb.py` (DUML session root), `libusb0.dll`, legacy GUI |
| `docs/` | Screenshots |

## Credits

**From [AnalG3N](https://codeberg.org/yi5/AnalG3N) (GPL-3.0-or-later).** The shipped
analog stack — persistent-root mechanism, boot hook, SDR daemon lineage, cascade
menu and installer — is based on AnalG3N. The OpenGoggles layer on top (branding,
wallpapers, channel memory across reboots, boot auto-launch, queue-replay and
wallpaper-cleanup fixes) is our work on that base. Full provenance, patch notes and
per-file licenses: **`THIRD-PARTY.md`**.

**From [OpenDJI](https://github.com/lap87/OpenDJI) by LAP87 (MIT).** AnalG3N itself
builds on OpenDJI's Sparrow2 SDR stack and on-device UI mod framework; every
OpenDJI-derived component is itemized in `THIRD-PARTY.md`.

**Original to this repo:** the Windows one-click launcher, the `enable_adb.py` DUML
tool, the on-device observer/replay rig, and the legacy GUI flow under `app/`.

## License

The repo `LICENSE` (MIT) covers the original work. The bundle ships GPL-3.0-or-later
components (AnalG3N lineage) and MIT components (OpenDJI lineage), and carries one
open AGPL question (the daemon's calm stage) — see `THIRD-PARTY.md` for the
component-by-component breakdown and the maintainer decision on the combined bundle.