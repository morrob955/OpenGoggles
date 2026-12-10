# AnalG3N device deployment (Goggles 3, fw 01.00.1600 class / build 38460)

Deploy procedure for the AnalG3N analog stack (vendored read-only at
`analog_bundle/analg3n-src/`, commit `2365b05`, GPL-3.0-or-later — see
`THIRD-PARTY.md`). Executed live on 2026-12-10; this directory keeps the one
file that had to differ from upstream.

## `s2_rf_switch.sh` — the local adaptation

Upstream's on-device setup stages the **root** `/vendor/modem_firmware/sparrow2/`
image set. On this unit the root set is its native firmware build
(`ap.img` 265,792 B), while the hook and every upstream symbol check
(`OMC` slot `0x898` stock `0000a625`, `L1C` `0a8009eb`, the L1C2 continuous-RX
patch) were developed against the **`za530_pro` profile set** that ships in the
same directory (`ap.img` 317,344 B, `l1c.img` 644,736 B, `dsp.img` 255,648 B,
`scp.img` 46,816 B — the fw-1400 sizes recorded in upstream's findings).
Staging the root set fails the OMC gate (slot value `00020459`), and with the
gate relaxed the hooked AP enumerates but never answers `s2_usb3_ctl ping`.

The adaptation (marked `LOCAL ADAPTATION` in the file) adds
`resolve_img()`: za530_pro first, root fallback, for the seven profile images
(`scp`, `pwr`, `ipc`, `dsp`, `l1c`, `cp`, `ap`) plus the post-boot dsp
re-flash trigger. This mirrors `analog_bundle/bringup_on.sh`'s `resolve()`,
the known-good bring-up path on this unit. The vendored upstream tree is left
byte-faithful; this file is the deployed copy.

## Deploy sequence (as executed 2026-12-10)

1. Build from the vendored tree with the documented commands (NDK r27 clang
   for `s2_sdr_daemon`/`s2_usb3_ctl`/mods, Arm GNU 14.2 for the M7 hooks;
   entry symbol `odji_omc_hook` at `0x00051000` verified).
2. Suspend any watch rig that would re-run `bringup_on.sh` on daemon gaps.
3. Move the previous stack aside on-device (backup dir used:
   `/data/local/tmp/odji/bak_pre_analg3n/`).
4. Push to `/data/local/tmp/`: `s2_sdr_daemon`, `s2_usb3_ctl`; to
   `/data/local/tmp/odji/`: `s2_rf_switch.sh`, `s2_ap_hook_g3.bin`,
   `s2_ap_hook.bin`, `libodji_loader.so`, `mods/*.so` (8), themes, wallpapers
   (`bg/` + `bg.conf`). `chmod +x` the binaries and script.
5. `/system/bin/sh /data/local/tmp/odji/s2_rf_switch.sh setup`
   (auto-reverts to stock on any failure).
6. `nohup /data/local/tmp/s2_sdr_daemon --daemon > /data/local/tmp/odji/sdr-daemon.log 2>&1 &`
7. UI swap per upstream's `sdr/odji_analog_start.sh`: `setprop
   dji.glasses_service 0`; `pkill -x dji_glasses`; relaunch
   `/system/bin/dji_glasses -g -f` with `LD_PRELOAD` = display_hook,
   input_guard, sounds, background, loader and `ODJI_MODS_DIR` /
   `ODJI_STATE_DIR` = `/data/local/tmp/odji[/mods]`.

## Live operation notes

- Goggles UI: Status -> Switch Aircraft -> "Analog FPV"; hold Stick UP for the
  cascade menu; short BACK in the analog view reverts to stock O4 digital RF.
- `analog.cmd` commands (daemon tracks a read offset; the file keeps history):
  `search` / `search all` (band scan, needs the trailing space),
  `set-mode analog band <B> ch <N> freq <MHz>`, `set-standard 1|2`
  (NTSC/PAL), `set-antenna`, `set-gain`, `set-finetune -2..2`, `set-nf 0x...`,
  `set-invert 0|1`, `set-vmode`, `capture [cmask]`, `record-start|stop`.
  v9.1 has no `set-route` (upstream's `analog_ctl.sh` is stale on that point).
- The band scan auto-tunes to the best channel; the 2026-12-10 scan found the
  bench VTX at Raceband R3 5732 MHz (-37 dBm, 26x the noise floor).
- `s2_rf_switch.sh status` reports `STOCK_DIGITAL` while the daemon runs (its
  ping is blocked by the daemon's interface-10 claim); trust the daemon log
  and `analog.status` instead.

## Rollback

- Stock RF: `/system/bin/sh /data/local/tmp/odji/s2_rf_switch.sh revert`
  (hardware reset wipes the volatile hook), or power-cycle the goggles.
- Previous stack: the backup dir above plus `analog_bundle/bringup_on.sh`
  (repo-committed). The `hook-autostart` marker was moved into the backup, so
  `app/persist.sh` boot autostart will not re-fire the old stack after a
  reboot; restore the marker to re-enable it.