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
| `analog_bundle/s2_sdr_daemon` | OpenDJI `sdr/s2_sdr_daemon`, patched locally — full diff in `analog_bundle/daemon-src/s2_sdr_daemon.patch` (see note below) |
| `analog_bundle/observer.sh` | original to this project: on-device watch rig (hook-death recovery + lock captures) |
| `analog_bundle/daemon-src/pkph_analyze.c` | original to this project: offline replay harness for the vendored demod (`pkphdump` rings); also see the tinkerglass note below |
| `analog_bundle/mods/libodji_loader.so` | OpenDJI mod loader |
| `analog_bundle/mods/mod_display_hook.so` | OpenDJI display-hook mod |
| `analog_bundle/mods/mod_input_guard.so` | OpenDJI input-guard mod |
| `analog_bundle/mods/mod_sdr_view.so` | OpenDJI sdr-view mod, fullscreen analog canvas |
| `analog_bundle/mods-src/api.h` | OpenDJI `mods/api.h` (odji-mods framework API header; MIT, original work) |
| `analog_bundle/mods-src/mods/analog-menu/*` | OpenGoggles menu source: `opengoggles.c` + `build.sh` + `mod.json` (MIT, original work; byte-for-byte reproducible build of `mod_opengoggles.so`, see note below) |
| `app/enable_adb.py` | DUML session-handshake command/seq follows OpenDJI's published findings and tools (`tools/root`, `tools/duml`) |

### Daemon patch note

`analog_bundle/s2_sdr_daemon` is built from the OpenDJI daemon source with a
small local patch series; the complete diff ships as
`analog_bundle/daemon-src/s2_sdr_daemon.patch` (apply with `patch -p1` from
the pristine `sdr/` dir; covers `s2_sdr_daemon.c`, `fm_cvbs_demod.c`,
`fm_cvbs_demod.h`, `analog_routes.h` and `analog_routes.c`, and adds
`iq_pack.h` and `shim/string.h`). Applying the patch to a pristine OpenDJI
`sdr/` tree and building with the documented command reproduces the bundled
binary byte-for-byte (md5 `4d37feda2b2a75a5bc891f682e421f49`, 231320 B);
this was verified end-to-end on 2026-12-10. The base is pinned: the series
applies cleanly (`git apply --check -p1 --directory=sdr` in a detached
worktree) to OpenDJI main @ `d796a45` (2026-12-10) and does NOT apply to
`9151bf2` or any earlier commit (their `s2_sdr_daemon.c` /
`fm_cvbs_demod.c` context diverges at `:32` / `:2237` / `:1`).
The patches: full 16 ms capture window on Goggles 3 (the upstream half-window
tore every field), a mid-line fix for the analog.cmd queue reader, an ap8
on-die FM-demod command fallback (16 -> 18 -> 15: hook v2 names the demod
cmds 16/18, upstream's 15 is rejected with an empty response), loop-failure
tracing, and three picture fixes: the FM-CVBS demod no longer resets its line
staging and H/V-sync state at every capture window (each window re-locked
from zero and its rows landed at the wrong vertical offset - band tearing);
the i16 capture path forces its 15.36 MSPS demod rate the way the i8/phase
paths do (after a route switch from host8 the 15.36 MSPS stream was demodded
at half rate and the whole field tore); and the color-killer gate is
tightened (burst SNR K 3.0 -> 4.5, chroma gain cap 8 -> 4) because the old
cap amplified burst-band noise into rainbow speckle on a shaky link. Build
inputs are `s2_sdr_daemon.c fm_cvbs_demod.c analog_routes.c` plus their
headers; everything OpenDJI-derived is unmodified except through the patch
file. The patch adds two files the pristine tree lacks: `iq_pack.h` (the
1 B/sample phase-transport header the pk route needs — see the provenance
note below) and `shim/string.h` (a freestanding build shim, original to this
project, declaring the `memcpy`/`memset` the daemon implements itself).

Since that note the local series also carries: the pk-route transport fix
(IQP_F_CACHED plus the double-submit `continue`, lost=0 at ~30 ms chunks); the
field_calm temporal-mix and torn-line-hold stage (see the tinkerglass note
below); flywheel lines held from the previous field instead of decoded noise;
chroma ACC gain cap plus a burst-amplitude saturation ramp for weak links; the
canvas gate's sync-recency and RF-level tests so a silent drone shows dark
static instead of a frozen washed field (with the `ODJI_ROUTE_PK` enum and its
name strings in `analog_routes.h/.c`); and a mode-switch teardown fix that
stops the pk pool before the digital-restore / re-tune control writes land
(they wedged the hook on about half of all analog->digital->analog cycles). A
recalibrated noise detector (0.25-turn floor -> 0.39 turn) was built and
tested on-device, then reverted: on a live video stream the higher floor
starved the blanking-reference tracker and the demod never locked H-sync,
while the upstream threshold decodes; the ring-based diagnosis that motivated
it turned out to be a replay artifact of a gap-corrupted capture.
`observer.sh` and
`pkph_analyze.c` ship alongside as the on-device rig and its replay ground
truth.

Upstream was re-reviewed on 2026-12-10 at `d796a45` (the two Dec 9 commits
`9151bf2` and `61f3ecc`): read-only clone, no code adopted from it. Their
rewritten `fm_cvbs_demod.c` geometry was A/B-tested offline against this
project's pkph rings and found incompatible with the 1 B/sample PHASE8
transport (it fails to lock H-sync: 0 and 59 syncs per 12 fields vs ~400 per
field for the vendored lineage), so it is not a picture fix for this bundle.
The transport-side fixes in `61f3ecc` (truthful capture length, `CMD_SET_BW`
re-apply after recovery, 1.5 MB contiguous AP8 phase windows) and the
envelope-holder span design in `9151bf2` are recorded as future candidates
only. The same session's offline gray-wash analysis ruled out the demod span
as the wash cause under the current hook state: the wash-era rings predate
the recovery reflashes and post-reflash captures render with blacks.

The previous bundled binary carried a separate local "fix30" patch series
(`set-m7`, `set-window`, `set-workers`, `set-gate`, `set-presend`, `set-sleep`,
`set-amask`, `set-nosig`, `set-demod` knobs) kept in git history. The patched
build does not include those knobs, so the menu's gain/nosig rows are inert
with it; every other menu control maps onto the portable command set.

### tinkerglass-derived stages (AGPL-3.0-or-later)

The `calm()` / `field_calm()` stage in `fm_cvbs_demod.c` (per-pixel temporal
mix against the previous field, weighted by the local mean inter-field
difference, plus the torn-line hold) is a port of `mods/analog/view/picture.c`
from [tinkerglass PR #84](https://github.com/tinkerglass-org/tinkerglass/pull/84),
which is AGPL-3.0-or-later and SPDX-tagged in source; the in-file comment at
the stage names the reference and the constants' origin. That code is compiled
into the bundled daemon binary. This repository is MIT-licensed and carries no
copyleft grant; the licensing status of those specific functions is an open
question for the maintainer to resolve (isolate them, relicense the file, or
drop the stage) before public distribution of the binary. The same PR's tree
also supplied `iq_pack.h` (byte-identical to its `mods/analog/view/iq_pack.h`),
but that file carries its own SPDX MIT banner (c) 2026 LAP87 and contributors
(OpenDJI `sdr/`), so it ships under the MIT components table above; the AGPL
question in this section concerns only the calm/field_calm functions. The
replay harness `pkph_analyze.c` is original to this project.

Legacy note (2026-12-10): this paragraph describes the pre-adoption menu. The menu
the installer ships today is the reskinned AnalG3N `analog-menu` mod
(GPL-3.0-or-later — see the OpenGoggles reskin section below); the
`analog_bundle/mods/` and `mods-src/` trees are kept as the original MIT-era
sources.

The OpenGoggles menu (`analog_bundle/mods/mod_opengoggles.so`) and the
`analog-menu` mod framework it builds on are derived from OpenDJI's
`analog-menu` mod; the OpenGoggles redesign, layout, navigation and themes
are original work (MIT). Its source is now vendored at
`analog_bundle/mods-src/`, mirroring the mod-tree layout the build script
expects: `api.h` (the odji-mods framework API header - MIT, original work
written for OpenDJI) plus `mods/analog-menu/{opengoggles.c,build.sh,
mod.json}`. Building `opengoggles.c` with the command documented in
`build.sh` (NDK r27 clang, `--target=aarch64-linux-android28 -O2 -Wall
-Wextra -fPIC -fvisibility=hidden -shared`, include path at the `mods-src`
root) reproduces the bundled `.so` byte-for-byte (md5
`2417a2a5e93e7954b0067a0d8ce23a3a`, 83488 B); verified end-to-end on
2026-12-10. Two honest footnotes: the `mod.json` `"so"` field is stale (it
names `mod_analog_menu.so`; the build emits `mod_opengoggles.so`), and the
`mods/LICENSE` / `mods/NOTICE` files that `api.h`'s header comment
references are absent from the source tree. The bundled
`analog_bundle/themes/*` are byte-identical to the working tree's theme
directory. With the source vendored and reproducible, the calm-stage
licensing question above is the only open pre-distribution item for this
bundle.

## AnalG3N — GPL-3.0-or-later fork of LAP87/OpenDJI

Source: https://codeberg.org/yi5/AnalG3N (mirrored at
github.com/0x796935/AnalG3N), v9.1 series, vendored read-only on 2026-12-10
at commit `2365b05` into `analog_bundle/analg3n-src/` (sdr/, mods/,
installer/, tools/, findings/). An independent GPL-3.0-or-later fork of
LAP87/OpenDJI: the odji-mods loader architecture and the Sparrow2 die
research belong to LAP87 (MIT table above); AnalG3N's own changes are
GPL-3.0-or-later (`LICENSE`), unmodified OpenDJI-derived pieces carry
`LICENSE.MIT` (MIT, (c) 2026 LAP87), and `mods/NOTICE` attributes the
loader *pattern* to natartos/toolya (AGPL-3.0) with no code copied.

Adoption scope (user direction, 2026-12-10): AnalG3N's analog load/select
flow replaces this project's on-device bringup and menu surface — their
`sdr/odji_analog_start.sh` launcher, `sdr/analog_ctl.sh`, daemon, hook and
mod set — instead of our `bringup_on.sh` + vendored `analog-menu` mod. The
vendored tree is build input only; every bundled binary is built locally
from it with the documented commands (NDK r27 clang for the aarch64 engine
and mods; Arm GNU Toolchain 14.2 `arm-none-eabi` for the Cortex-M7 hook,
entry symbol verified at 0x00051000). Prebuilt untrusted blobs are NOT
vendored (`installer/payload/b.so` excluded; `odji_boot.c` builds from
source); upstream offensive root tooling under `tools/duml/` is vendored
for own-device use only and `exp_blackbox_rce.py` was excluded.

Distributing the combined work inherits GPL-3.0-or-later for the
AnalG3N-derived components; this repository's license status for the
combined bundle is a maintainer decision, the same open-question class as
the tinkerglass calm/field_calm stage above.

Device adaptation (2026-12-10, deployed and live-verified on this rig):
upstream's on-device `s2_rf_switch.sh setup` stages the root
`/vendor/modem_firmware/sparrow2/` image set, but this unit's root set is
its native firmware build (`ap.img` 265,792 B), while the hook and every
upstream symbol check (OMC slot `0x898` stock `0000a625`, L1C `0a8009eb`,
the L1C2 continuous-RX patch) were developed against the `za530_pro`
profile set shipped in the same directory (`ap.img` 317,344 B — the
fw-1400 sizes recorded in upstream's findings). Staging the root set fails
the OMC gate and, with the gate relaxed, the hooked AP enumerates but never
answers ping. The deployed copy therefore resolves the seven profile
images (scp, pwr, ipc, dsp, l1c, cp, ap) za530_pro-first with root
fallback, mirroring `bringup_on.sh`'s `resolve()`; the adapted script and
the full deploy/rollback procedure ship at `analog_bundle/analg3n-deploy/`,
and the vendored tree stays byte-faithful to upstream.

Device-firmware note: the AP hook's symbol set carries the historical
define name `TARGET_G3_1400` (in-source comments record verification on
01.00.1400), but upstream's supported-hardware table and CHANGELOG put the
verified G3 firmware at 01.00.1600, matching this rig (fw internal 38460 =
the 01.00.1600 class); the maintainer confirmed 1600 to the user on
2026-12-10. Hook injection on this firmware is therefore a documented
operation; rollback remains this project's own `analog_bundle/s2_ap_hook.bin`
+ `bringup_on.sh`, and AnalG3N's `s2_rf_switch.sh revert` hardware-resets
the modem RAM as a second recovery path.

## OpenGoggles reskin of the vendored AnalG3N tree (2026-12-10)

The user-facing brand of this bundle is **OpenGoggles**. The reskin is a text-and-asset
layer over the vendored AnalG3N tree (upstream commit `2365b05`); every modified file
stays an AnalG3N derivative and ships GPL-3.0-or-later. This section is the documented
deviation from the byte-faithful policy above: the upstream tree remains at `2365b05`
and all reskin changes are committed in this repo.

Device-facing paths are deliberately unchanged (`/vendor/odji`, `/data/local/tmp/odji`,
`b.so`, `libodji_loader.so`, `mod_analog_menu.so`, `analog.conf`, …) because compiled
binaries and the boot hook reference them. Only user-visible strings, wallpaper file
names and recording paths moved:

- **Menu** (`analog_bundle/analg3n-src/mods/mods/analog-menu/analog_menu.c`): brand
  strings (about, telemetry row, rail wordmark, beep toast, worker logs), default
  wallpaper `og_topo.jpg`, and a settings-validate wallpaper heal (missing home/idle
  background falls back to the default / stock).
- **sdr-view** (`.../mods/mods/sdr-view/sdr_view.c`): popup title "OpenGoggles ANALOG
  SOURCE".
- **Daemon** (`.../sdr/s2_sdr_daemon.c`): DVR recording dir `DCIM/AnalG3N` →
  `DCIM/OpenGoggles` (clip filename prefix included). Two behavior fixes ride in the
  same build: `persist_analog_channel()` writes the last found band/channel/frequency
  into `analog.conf` after a scan/search so reboots restore the saved channel without
  re-searching, and the command-queue drain fix (the search flush now advances the
  read offset to EOF instead of reading the backlog; the old code could push the
  offset past EOF, trip the rotation reset and replay the whole command file).
- **Boot script** (`.../sdr/odji_boot.sh` = `installer/payload/odji_boot.sh`):
  OpenGoggles header, default wallpaper `og_topo.jpg`, a boot-time auto-launch step
  (queues `set-mode analog` when `mode=1` and `startup=1` are remembered), and legacy
  wallpaper cleanup that removes superseded `analg3n_*.jpg` while keeping `og_*` and
  user images.
- **Wallpapers**: `analg3n_*.jpg` renamed to `og_*.jpg` in the menu tree and
  `installer/payload/bg/` (`build_payload.sh` copies from the menu tree).
- **Menu edge-case hardening** (same file, later commit): `am_paint` restores the
  captured stock pixels when live analog starts with the menu panel open (the
  early-return path used to drop the panel without restoring, ghosting the menu
  region over the UI); the 2 s maps rescan drops captured surface backups when the
  UI surface addresses move (stale backups would restore old pixels onto new
  surfaces); conf read/write buffers unified at 4096 B (write side was 1536 B,
  read side 2048 B, device conf ~566 B); `am_ppm_load` sanity-caps dimensions at
  8192 px so corrupt headers cannot wrap the pixel-buffer allocation.

All bundled binaries were rebuilt from the modified tree with the documented commands
(NDK r27 clang for the aarch64 engine and mods) and are verified by the installer at
install time: `mod_analog_menu.so` md5 `7e46440b2bc54f5ac012d716a8e3ca16` (116,776 B),
`mod_sdr_view.so` md5 `c5324278788cd4607dfce742c228947c` (66,808 B), `s2_sdr_daemon`
md5 `725258d9e89c89a98ce92e96d1a8e335` (346,000 B; adds the noise-referenced
color killer gate to `fm_cvbs_demod.c` plus a gated live I/Q dump debug path),
`odji_boot.sh` md5
`9366ef7c1091470a92383231dbc674ce`.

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