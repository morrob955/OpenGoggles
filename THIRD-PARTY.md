# Third-party components

OpenGoggles bundles binaries and code derived from other projects. This file
lists provenance and licenses so the bundle can be shipped legally.

## OpenDJI — MIT, Copyright (c) 2026 LAP87

Source: https://github.com/lap87/OpenDJI (open-source DJI Goggles research:
internal Sparrow2 SDR stack and on-device UI mod framework; its published DUML
findings informed the session-handshake command used by `enable_adb.py`).

The persistent root and boot-persistence mechanism in this repo (the
`upgrade_test` saved-command payload, self-rearming trigger, guarded SELinux
flip, M7 modem hook and on-device bring-up) is independent original work,
developed before this project was aware of OpenDJI; nothing in that path is
derived from OpenDJI.

MIT-licensed components bundled here:

| Bundle file | Origin |
|---|---|
| `analog_bundle/die_probe` | OpenDJI `sdr/die-usb/die_probe` |
| `analog_bundle/s2_usb3_ctl` | OpenDJI `sdr/s2_usb3_ctl` |
| `analog_bundle/s2_sdr_daemon` | OpenDJI `sdr/s2_sdr_daemon`, patched locally (fix30: set-nosig etc.) |
| `analog_bundle/mods/libodji_loader.so` | OpenDJI mod loader |
| `analog_bundle/mods/mod_display_hook.so` | OpenDJI display-hook mod |
| `analog_bundle/mods/mod_input_guard.so` | OpenDJI input-guard mod |
| `analog_bundle/mods/mod_sdr_view.so` | OpenDJI sdr-view mod, fullscreen analog canvas |
| `app/enable_adb.py` | DUML session-handshake command/seq follows OpenDJI's published findings and tools (`tools/root`, `tools/duml`) |

The OpenGoggles menu (`analog_bundle/mods/mod_opengoggles.so`) and the
`analog-menu` mod framework it builds on are derived from OpenDJI's
`analog-menu` mod; the OpenGoggles redesign, layout, navigation and themes
are original work in this repo.

## Original to this project (MIT, this repo)

- `app/goggles_gui.py`, `app/analog_feature.py`, `app/persist.sh`
- `analog_bundle/s2_ap_hook.bin` — M7 hook binary built here for the Sparrow2
  modem on fw v01.00.1600
- `analog_bundle/bringup_on.sh` — on-device modem bring-up script
- `analog_bundle/themes/*` — theme definitions

## Bundled DLLs

- `app/libusb0.dll` — libusb-win32 user-mode DLL (LGPL-2.1), 64-bit,
  md5 `1d8215f7f8cd02a553499b534ccfb4d5`; copy sourced from the visor_lead
  toolchain tree. Upstream: https://sourceforge.net/projects/libusb-win32/
  Required because the goggles' vendor interfaces MI_03–MI_07 are bound to
  the libusb-win32 driver (Zadig / DJI Assistant): only the libusb0 backend
  can read their descriptors. Without this DLL pyusb falls back to libusb-1.0,
  which sees the nodes but cannot open them, and the DUML handshake fails
  with "none expose the MI_04 bulk pipe". Include the LGPL-2.1 license text
  alongside the repo when publishing.

## Not bundled

- **USB drivers / firmware updater**: DJI Assistant 2 (DJI). The GUI links to
  DJI's download page; nothing from it is bundled. "DJI", "Goggles" and
  related names are trademarks of SZ DJI Technology Co., Ltd. This project is
  not affiliated with or endorsed by DJI.
- **libusb-1.0**: not bundled. Only needed if the goggles' MI_03–MI_07 nodes
  are bound to WinUSB instead of libusb-win32; then
  `pip install libusb-package` provides a working backend.

If you redistribute this bundle, keep this file and the upstream licenses
intact.