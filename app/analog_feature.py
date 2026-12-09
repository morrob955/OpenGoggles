#!/usr/bin/env python3
"""
analog_feature.py — Analog FPV + OpenGoggles menu install feature for the
GogglesRoot GUI (DJI Goggles 3, ZV902 / E3T).

This module is only ever invoked by the GUI after persistent root has been
installed and verified; it assumes a rooted, reachable device over adb and
does no rooting itself.

What the install button does (one click, no PC-side orchestration scripts):
  1. waits for adb, flips SELinux permissive (guarded devmem, idempotent)
  2. pushes the analog runtime: die_probe, s2_usb3_ctl, the M7 modem hook,
     the SDR daemon and the on-device bring-up script
  3. runs /data/local/tmp/odji/bringup_on.sh ON THE GOGGLES — the same
     device-side script the boot hook uses — so the PC path and the boot path
     share one source of truth (skipped when the hook is already up)
  4. pushes the OpenGoggles mods + themes and restarts the stock UI under
     LD_PRELOAD (with a stock fallback check)
  5. (re)deploys the full persist.sh payload and arms the boot autostart
     marker so every future boot re-hooks and re-opens the menu with no PC
  6. verifies: daemon alive, UI alive, menu flag set

Everything the modem side does is RAM-volatile; a power cycle restores stock
and the boot hook brings it back. Nothing here writes to modem flash.

Artifact resolution: each artifact is looked up under GogglesRoot/analog_bundle/
first (the redistribution bundle layout), then under the parent dev tree
(../OpenDJI/sdr/..., ../analog_build/..., ../analog_run/...). pieces() reports
what is missing so the GUI can explain a not-ready state instead of failing.
"""
import os
import subprocess
import tempfile

BASE = os.path.dirname(os.path.abspath(__file__))      # .../GogglesRoot
PARENT = os.path.dirname(BASE)                          # .../DJI Stuff

ON_DEVICE_DIR = "/data/local/tmp/odji"
BUNDLE = os.path.join(BASE, "analog_bundle")

# Stock upgrade_test saved-command trigger, identical to the root installer.
ARMED_CMD = "/system/bin/sh /cache/upgrade_test/persist.sh # upgrade_test"

# The M7 hook and the staged modem images are built/verified against fw
# v01.00.1600, whose ro.build.version.incremental is 38460 (see
# ANALOG_1600_PORT.md). Any other build must update firmware first.
FW_BUILD = "38460"
FW_LABEL = "v01.00.1600"


def firmware_info(adb):
    """Firmware build of the connected goggles, for the GUI gate."""
    inc = _sh(adb, "getprop ro.build.version.incremental")
    return {"build": inc, "ok": inc == FW_BUILD, "label": FW_LABEL}

# key, on-device destination, chmod, candidate relative paths (bundle first).
ARTIFACTS = [
    ("die_probe",   "/data/local/tmp/die_probe",          "755",
     ["analog_bundle/die_probe", "OpenDJI/sdr/die-usb/die_probe"]),
    ("usb3ctl",     "/data/local/tmp/s2_usb3_ctl",        "755",
     ["analog_bundle/s2_usb3_ctl", "OpenDJI/sdr/s2_usb3_ctl"]),
    ("hook",        "/data/local/tmp/s2_ap_hook.bin",     "644",
     ["analog_bundle/s2_ap_hook.bin", "analog_run/s2_ap_hook_g3.bin"]),
    ("daemon",      "/data/local/tmp/s2_sdr_daemon",     "755",
     ["analog_bundle/s2_sdr_daemon", "analog_build/daemon/s2_sdr_daemon.ns"]),
    ("bringup",     ON_DEVICE_DIR + "/bringup_on.sh",    "755",
     ["analog_bundle/bringup_on.sh", "analog_run/bringup_on.sh"]),
    ("loader",      ON_DEVICE_DIR + "/libodji_loader.so", "644",
     ["analog_bundle/mods/libodji_loader.so",
      "analog_build/mods/build/libodji_loader.so"]),
    ("display_hook", ON_DEVICE_DIR + "/mods/mod_display_hook.so", "644",
     ["analog_bundle/mods/mod_display_hook.so",
      "analog_build/mods/build/mod_display_hook.so"]),
    ("input_guard", ON_DEVICE_DIR + "/mods/mod_input_guard.so", "644",
     ["analog_bundle/mods/mod_input_guard.so",
      "analog_build/mods/build/mod_input_guard.so"]),
    ("sdr_view",    ON_DEVICE_DIR + "/mods/mod_sdr_view.so", "644",
     ["analog_bundle/mods/mod_sdr_view.so",
      "analog_build/mods/build/mod_sdr_view.so"]),
    ("opengoggles", ON_DEVICE_DIR + "/mods/mod_opengoggles.so", "644",
     ["analog_bundle/mods/mod_opengoggles.so",
      "analog_build/mods/build/mod_opengoggles.so"]),
]

# Theme dirs shipped with the menu mod (pushed recursively).
THEMES = ["dji-dark", "ember", "ice", "kestrel", "mono", "opengoggles",
          "violet"]
THEME_SRC = ["analog_bundle/themes",
             "analog_build/mods/mods/analog-menu/themes"]

STEP_TITLES = [
    "Check goggles + firmware",
    "Unlock SELinux",
    "Push analog runtime",
    "Bring up Sparrow2 hook",
    "Install OpenGoggles menu + UI",
    "Arm boot persistence",
    "Verify analog stack",
]

UNROOT_STEP_TITLES = [
    "Check connection",
    "Stop analog + restore stock agent",
    "Stop modded UI",
    "Remove analog files",
    "Restore stock UI",
    "Remove boot persistence",
    "Verify stock state",
]


def _wait_adb(adb, log, timeout=90):
    """Block until adb lists a device; returns True on success."""
    import time
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            lst = subprocess.run([adb, "devices"],
                                 capture_output=True, text=True,
                                 timeout=10).stdout
        except Exception:
            lst = ""
        if any(l.strip().endswith("device") for l in lst.splitlines()[1:]):
            return True
        time.sleep(2)
    return False


def _resolve(cands):
    for rel in cands:
        p = os.path.join(PARENT, rel)
        if os.path.exists(p):
            return p
    return None


def resolve(key):
    for k, _dst, _mode, cands in ARTIFACTS:
        if k == key:
            return _resolve(cands)
    return None


def theme_src_dir():
    for rel in THEME_SRC:
        p = os.path.join(PARENT, rel)
        if os.path.isdir(p):
            return p
    return None


def pieces():
    """Presence map of every artifact the install needs."""
    out = {k: (_resolve(c) is not None) for k, _d, _m, c in ARTIFACTS}
    out["themes"] = theme_src_dir() is not None
    return out


def ready():
    return all(pieces().values())


def missing():
    return [k for k, v in pieces().items() if not v]


def _sh(adb, cmd, timeout=30):
    try:
        r = subprocess.run([adb, "shell", cmd],
                           capture_output=True, text=True, timeout=timeout)
        return r.stdout.strip()
    except Exception:
        return ""


def device_state(adb):
    """Live on-device analog state over adb (one shell round-trip)."""
    d = ON_DEVICE_DIR
    out = _sh(adb,
              "echo D:$(pidof s2_sdr_daemon); "
              "echo O:$([ -f %s/analog-on ] && echo 1); "
              "echo A:$([ -f %s/hook-autostart ] && echo 1); "
              "echo M:$([ -f %s/mods/mod_opengoggles.so ] && echo 1); "
              "echo U:$(pidof dji_glasses)" % (d, d, d))
    st = {"daemon": "", "analog_on": False, "autostart": False,
          "mods": False, "ui": ""}
    for line in out.splitlines():
        line = line.strip()
        if line.startswith("D:"):
            st["daemon"] = line[2:].strip()
        elif line.startswith("O:"):
            st["analog_on"] = line[2:].strip() == "1"
        elif line.startswith("A:"):
            st["autostart"] = line[2:].strip() == "1"
        elif line.startswith("M:"):
            st["mods"] = line[2:].strip() == "1"
        elif line.startswith("U:"):
            st["ui"] = line[2:].strip()
    return st


def _push(adb, src, dst, log):
    r = subprocess.run([adb, "push", src, dst],
                       capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        log("push failed %s: %s" % (src, (r.stderr or r.stdout).strip()[:160]))
        return False
    return True


def _arm_trigger(adb, log):
    """(Re-)write the stock upgrade_test saved-command trigger files so the
    next boot runs persist.sh. The loader deletes the block file after
    system() returns; persist.sh re-arms it from a delayed subshell."""
    cmd_bytes = ARMED_CMD.encode()
    tag = "upgrade_tag:client_saved_cmd_size\nvalue:0x%x\n" % len(cmd_bytes)
    tmp = os.path.join(tempfile.gettempdir(), "g3_analog_arm")
    os.makedirs(tmp, exist_ok=True)
    p_tag = os.path.join(tmp, "upgrade_info")
    p_blk = os.path.join(tmp, "UP_INFO_BLK_UP_TEST_SAVED_CMD")
    with open(p_tag, "w", newline="\n") as f:
        f.write(tag)
    with open(p_blk, "wb") as f:
        f.write(cmd_bytes)
    ok = True
    for src, dst in ((p_tag, "/cache/upgrade_test/upgrade_info"),
                     (p_blk, "/cache/upgrade_test/UP_INFO_BLK_UP_TEST_SAVED_CMD")):
        if not _push(adb, src, dst, log):
            ok = False
    return ok


def install(adb, log, step, done, force=False, persist_sh=None):
    """Run the whole analog install. Callbacks: log(msg), step(i, state, msg),
    done(ok, msg). Runs in the caller's thread (GUI spawns it)."""
    import time
    try:
        # -- 0: connection ---------------------------------------------------
        step(0, "run", "Looking for the goggles on adb...")
        if not _wait_adb(adb, log):
            step(0, "fail", "No adb connection")
            done(False, "Goggles not reachable on adb. Plug them in, power them "
                       "on, and make sure root is installed first.")
            return
        step(0, "ok", "Goggles reachable")
        log("Goggles reachable on adb.")

        # Firmware gate: the hook + staged images are for v01.00.1600 only.
        fw = firmware_info(adb)
        if not fw["ok"]:
            step(0, "fail", "Firmware %s" % (fw["build"] or "unknown"))
            done(False, "FIRMWARE: goggles are on build %s; the analog hook is "
                       "built for %s (build %s). Update the firmware with DJI "
                       "Assistant 2 first, then reinstall."
                       % (fw["build"] or "unknown", FW_LABEL, FW_BUILD))
            return
        log("Firmware %s (build %s) - OK for the analog hook."
            % (FW_LABEL, FW_BUILD))

        if not ready():
            miss = ", ".join(missing())
            step(0, "fail", "Missing artifacts: " + miss)
            done(False, "Analog artifacts are missing from the bundle: "
                       + miss + ". Re-download the GogglesRoot package.")
            return

        # -- 1: SELinux ------------------------------------------------------
        step(1, "run", "Unlocking SELinux if needed...")
        v = _sh(adb, "busybox devmem 0x17B6648 32")
        if v == "0x01000100":
            _sh(adb, "busybox devmem 0x17B6649 8 0x00")
        enforce = _sh(adb, "getenforce")
        if enforce not in ("Permissive", "0"):
            step(1, "fail", "SELinux still enforcing")
            done(False, "Could not unlock SELinux (state: %s)." % enforce)
            return
        step(1, "ok", "Permissive")
        log("SELinux: %s." % enforce)

        # -- 2: runtime artifacts --------------------------------------------
        step(2, "run", "Pushing analog runtime to the goggles...")
        _sh(adb, "mkdir -p %s/mods %s/themes /data/local/tmp"
             % (ON_DEVICE_DIR, ON_DEVICE_DIR))
        for key, dst, mode, _c in ARTIFACTS:
            src = resolve(key)
            log("push %s -> %s" % (os.path.basename(src), dst))
            if not _push(adb, src, dst, log):
                step(2, "fail", "Push failed: " + key)
                done(False, "Failed to push %s to the goggles." % key)
                return
        _sh(adb, "chmod 755 /data/local/tmp/die_probe /data/local/tmp/"
                 "s2_usb3_ctl /data/local/tmp/s2_sdr_daemon "
                 + ON_DEVICE_DIR + "/bringup_on.sh; chmod 644 "
                 + ON_DEVICE_DIR + "/s2_ap_hook.bin "
                 + ON_DEVICE_DIR + "/libodji_loader.so "
                 + ON_DEVICE_DIR + "/mods/*.so")
        tdir = theme_src_dir()
        for th in THEMES:
            src = os.path.join(tdir, th)
            if os.path.isdir(src):
                _push(adb, src, "%s/themes/%s" % (ON_DEVICE_DIR, th), log)
        step(2, "ok", "Runtime installed")
        log("Analog runtime + mods pushed.")

        # -- 3: bring-up -----------------------------------------------------
        st = device_state(adb)
        if st["daemon"] and not force:
            step(3, "ok", "Hook already up (daemon running)")
            log("Sparrow2 hook already up (daemon pid %s) - skipping "
                "bring-up; the boot hook handles it after a power cycle."
                % st["daemon"])
        else:
            step(3, "run", "Bringing up the Sparrow2 hook (~1 min)...")
            log("Running on-device bring-up (gpio reset + modem re-flash)...")
            try:
                r = subprocess.run(
                    [adb, "shell",
                     "/system/bin/sh %s/bringup_on.sh" % ON_DEVICE_DIR],
                    capture_output=True, text=True, timeout=420)
            except Exception as e:
                r = None
                log("bringup exception: %s" % e)
            tail = _sh(adb, "tail -n 8 %s/bringup-on.log" % ON_DEVICE_DIR)
            for line in tail.splitlines():
                if line.strip():
                    log("  bringup: " + line.strip())
            ok = r is not None and r.returncode == 0 and "bring-up OK" in tail
            if not ok:
                step(3, "fail", "Bring-up failed")
                done(False, "Modem bring-up failed. The goggles are safe: a "
                            "power cycle restores stock. See the log above.")
                return
            step(3, "ok", "Hook up")
            log("Bring-up OK; daemon + tune queued by bringup_on.sh.")

        # -- 4: UI swap ------------------------------------------------------
        step(4, "run", "Installing OpenGoggles UI + restarting...")
        log("Restarting the stock UI under the mod loader...")
        _sh(adb, "pid=$(pidof dji_glasses); setprop dji.glasses_service 0; "
                 "[ -n \"$pid\" ] && kill $pid; "
                 "i=0; while pidof dji_glasses >/dev/null && [ $i -lt 50 ]; "
                 "do sleep 0.1; i=$((i+1)); done; "
                 "pidof dji_glasses >/dev/null && { kill -9 "
                 "$(pidof dji_glasses); sleep 1; }; true")
        _sh(adb, "ODJI_MODS_DIR=%s/mods "
                 "LD_PRELOAD=%s/libodji_loader.so:%s/mods/"
                 "mod_display_hook.so:%s/mods/mod_input_guard.so "
                 "setsid /system/bin/dji_glasses -g -f "
                 ">>%s/odji-ui.log 2>&1 </dev/null &"
                 % (ON_DEVICE_DIR, ON_DEVICE_DIR, ON_DEVICE_DIR,
                    ON_DEVICE_DIR, ON_DEVICE_DIR))
        time.sleep(6)
        if not _sh(adb, "pidof dji_glasses"):
            step(4, "fail", "Mod UI failed to start")
            done(False, "The mod UI failed to start (see odji-ui.log on the "
                       "goggles). Stock digital may need a power cycle.")
            return
        step(4, "ok", "OpenGoggles menu live")
        log("OpenGoggles UI running.")

        # -- 5: boot persistence ---------------------------------------------
        step(5, "run", "Arming boot persistence...")
        _sh(adb, "mkdir -p /cache/upgrade_test")
        armed = (_sh(adb, "[ -f /cache/upgrade_test/UP_INFO_BLK_UP_TEST_SAVED_"
                          "CMD ] && echo Y") == "Y" and
                 _sh(adb, "[ -s /cache/upgrade_test/upgrade_info ] && echo Y")
                 == "Y")
        if persist_sh:
            tmp = os.path.join(tempfile.gettempdir(), "g3_analog_persist.sh")
            with open(tmp, "w", newline="\n") as f:
                f.write(persist_sh)
            if not _push(adb, tmp, "/cache/upgrade_test/persist.sh", log):
                step(5, "fail", "persist.sh push failed")
                done(False, "Failed to deploy persist.sh.")
                return
            _sh(adb, "chmod 755 /cache/upgrade_test/persist.sh")
        if not armed:
            log("Root trigger files missing - re-arming the boot trigger.")
            if not _arm_trigger(adb, log):
                step(5, "fail", "Trigger re-arm failed")
                done(False, "Boot trigger files were missing and the re-arm "
                            "failed. Click Root Goggles again.")
                return
        _sh(adb, "touch %s/hook-autostart" % ON_DEVICE_DIR)
        _sh(adb, "sync")
        step(5, "ok", "Boot hook armed")
        log("Boot persistence: persist.sh + hook-autostart marker in place.")

        # -- 6: verify -------------------------------------------------------
        step(6, "run", "Verifying...")
        time.sleep(3)
        st = device_state(adb)
        _sh(adb, "touch %s/analog-on" % ON_DEVICE_DIR)
        if not st["daemon"] or not st["ui"]:
            step(6, "fail", "Verify failed")
            done(False, "Analog installed but verification failed "
                       "(daemon=%s ui=%s). Check the log."
                       % (st["daemon"] or "none", st["ui"] or "none"))
            return
        step(6, "ok", "Analog stack verified")
        done(True, "Analog FPV + OpenGoggles menu installed and running. "
                   "On the goggles: HOLD the BACK button to open the menu. "
                   "The boot hook re-arms itself every power cycle - no PC "
                   "needed after this click.")
    except Exception as e:
        log("ERROR: %s" % e)
        done(False, "Unexpected error: %s" % e)


# On-device paths the install created (everything under the odji dir plus the
# loose tools in /data/local/tmp).
def _unroot_paths():
    return [ON_DEVICE_DIR,
            "/data/local/tmp/die_probe",
            "/data/local/tmp/s2_usb3_ctl",
            "/data/local/tmp/s2_ap_hook.bin",
            "/data/local/tmp/s2_sdr_daemon",
            "/data/local/tmp/s2_sdr_daemon.fix30"]


# Payload files the root installer wrote into the stock upgrade_test dir.
def _unroot_cache_paths():
    return ["/cache/upgrade_test/persist.sh",
            "/cache/upgrade_test/upgrade_info",
            "/cache/upgrade_test/UP_INFO_BLK_UP_TEST_SAVED_CMD",
            "/cache/upgrade_test/persist_proof_ok",
            "/cache/upgrade_test/upgrade_info_temp",
            "/cache/upgrade_test/persist.log",
            "/cache/upgrade_test/stock-ui.log"]


def unroot(adb, log, step, done):
    """Undo the whole install: stop analog, delete every file the root and
    analog installers wrote, put the stock UI back, and disarm the boot
    trigger. The modem hook lives in RAM only, so the done message tells the
    user to power-cycle for a fully clean stock state."""
    import time
    try:
        step(0, "run", "Looking for the goggles on adb...")
        if not _wait_adb(adb, log):
            step(0, "fail", "No adb connection")
            done(False, "Goggles not reachable on adb. Plug them in and power "
                       "them on.")
            return
        step(0, "ok", "Goggles reachable")
        log("Goggles reachable on adb.")

        step(1, "run", "Stopping the analog daemon...")
        _sh(adb, "pkill -x s2_sdr_daemon 2>/dev/null; "
                 "rm -f %s/analog-on %s/sdr-canvas.bin %s/analog.cmd "
                 "%s/analog.keycmd %s/analog-shot" % ((ON_DEVICE_DIR,) * 5))
        # Restore the stock Sparrow2 agent so digital video works again.
        _sh(adb, "setprop dji.sdrs_agent_service 1")
        step(1, "ok", "Analog stopped")
        log("Daemon stopped; stock SDR agent service restored.")

        step(2, "run", "Stopping the modded UI...")
        # Kill the UI BEFORE deleting files: while the mod loader is resident
        # the mods keep writing odji/frames + odji/input-guard.state and would
        # repopulate the directory right after the rm.
        _sh(adb, "pid=$(pidof dji_glasses); setprop dji.glasses_service 0; "
                 "[ -n \"$pid\" ] && kill $pid; "
                 "i=0; while pidof dji_glasses >/dev/null && [ $i -lt 50 ]; "
                 "do sleep 0.1; i=$((i+1)); done; "
                 "pidof dji_glasses >/dev/null && { kill -9 "
                 "$(pidof dji_glasses); sleep 1; }; true")
        step(2, "ok", "UI stopped")
        log("UI stopped so the mods cannot rewrite the analog files.")

        step(3, "run", "Removing analog files...")
        _sh(adb, "rm -rf %s" % " ".join(_unroot_paths()))
        step(3, "ok", "Files removed")
        log("Analog runtime, mods, themes and flags deleted.")

        step(4, "run", "Restoring the stock UI...")
        _sh(adb, "setsid /system/bin/dji_glasses -g -f "
                 ">/dev/null 2>&1 </dev/null &")
        time.sleep(5)
        if not _sh(adb, "pidof dji_glasses"):
            step(4, "fail", "Stock UI failed to start")
            done(False, "Could not restart the stock UI. Power-cycle the "
                       "goggles to get it back.")
            return
        step(4, "ok", "Stock UI running")
        log("Stock UI relaunched without the mod loader.")

        step(5, "run", "Removing boot persistence...")
        _sh(adb, "rm -f %s" % " ".join(_unroot_cache_paths()))
        _sh(adb, "sync")
        step(5, "ok", "Boot trigger disarmed")
        log("persist.sh, trigger files and logs deleted from /cache.")

        step(6, "run", "Verifying...")
        # Name the survivors instead of just counting them. The stock boot
        # loader recreates a 0-byte /cache/upgrade_test/upgrade_info, so only
        # a NON-EMPTY upgrade_info counts as a persistence leftover.
        odji_left = _sh(adb, "ls %s 2>/dev/null" % ON_DEVICE_DIR)
        cache_left = _sh(
            adb, "[ -f /cache/upgrade_test/persist.sh ] && echo persist.sh; "
                 "[ -f /cache/upgrade_test/UP_INFO_BLK_UP_TEST_SAVED_CMD ] "
                 "&& echo trigger_blk; "
                 "[ -s /cache/upgrade_test/upgrade_info ] && echo upgrade_info; "
                 "[ -f /cache/upgrade_test/persist.log ] && echo persist.log; "
                 "[ -f /cache/upgrade_test/persist_proof_ok ] && echo proof; "
                 "[ -f /cache/upgrade_test/stock-ui.log ] && echo stock-ui.log")
        daemon = _sh(adb, "pidof s2_sdr_daemon")
        ui = _sh(adb, "pidof dji_glasses")
        if odji_left.strip() or cache_left.strip() or daemon or not ui:
            step(6, "fail", "Verify failed")
            done(False, "Something survived the cleanup (odji=[%s] cache=[%s] "
                       "daemon=%s ui=%s). Re-run unroot or power-cycle."
                       % (odji_left.replace("\n", " ").strip() or "-",
                          cache_left.replace("\n", " ").strip() or "-",
                          daemon or "none", ui or "none"))
            return
        step(6, "ok", "Stock state verified")
        done(True, "Unrooted: root payload, analog stack and boot trigger "
                   "removed; stock UI restored. The modem hook is RAM-only - "
                   "power-cycle the goggles once for a fully clean stock "
                   "state.")
    except Exception as e:
        log("ERROR: %s" % e)
        done(False, "Unexpected error: %s" % e)