#!/usr/bin/env python3
"""
analog_feature.py — Analog FPV + OpenGoggles menu install feature for the
GogglesRoot GUI (DJI Goggles 3, ZV902 / E3T).

This module is only ever invoked by the GUI after persistent root has been
installed and verified; it assumes a rooted, reachable device over adb and
does no rooting itself.

What the install button does (one click, no PC-side orchestration scripts):
  1. waits for adb, flips SELinux permissive (guarded devmem, idempotent)
  2. runs the v1 installer (analog_bundle/analg3n-src/installer/installer.py
     --yes) against the rooted goggles: that is the single source of truth for
     the shipped package — payload verification, stock backups, /vendor/odji
     payload (daemon, M7 hooks, rf-switch, boot launcher, the eight UI mods,
     themes, wallpapers), the gps.default.so boot hook, the volatile RF
     bring-up and the modded UI relaunch all live in installer.py, so the GUI
     and the command line can never drift apart
  3. verifies: daemon alive, modded UI alive, menu mod present, boot hook armed

Uninstall delegates to installer.py --uninstall and additionally sweeps the
loose /data/local/tmp files and boot-trigger files left by older installs.

Everything the modem side does is RAM-volatile; a power cycle restores stock
and the boot hook brings it back. Nothing here writes to modem flash.

Artifact presence: pieces() checks the v1 payload tree under
analog_bundle/analg3n-src/installer/payload so the GUI can explain a
not-ready state instead of failing.
"""
import os
import subprocess

BASE = os.path.dirname(os.path.abspath(__file__))      # .../GogglesRoot
PARENT = os.path.dirname(BASE)                          # .../DJI Stuff

ON_DEVICE_DIR = "/data/local/tmp/odji"
BUNDLE = os.path.join(BASE, "analog_bundle")

# The M7 hook and the staged modem images are built/verified against fw
# v01.00.1600, whose ro.build.version.incremental is 38460 (see
# ANALOG_1600_PORT.md). Any other build must update firmware first.
FW_BUILD = "38460"
FW_LABEL = "v01.00.1600"


def firmware_info(adb):
    """Firmware build of the connected goggles, for the GUI gate."""
    inc = _sh(adb, "getprop ro.build.version.incremental")
    return {"build": inc, "ok": inc == FW_BUILD, "label": FW_LABEL}

# The v1 installer is the single source of truth for the shipped package.
INSTALLER_REL = "analog_bundle/analg3n-src/installer/installer.py"
PAYLOAD_REL = "analog_bundle/analg3n-src/installer/payload"

# Mirrors installer.py REQUIRED_PAYLOAD (presence gate only; the installer
# re-verifies sizes/hashes itself when it runs).
PAYLOAD_REQUIRED = [
    "s2_ap_hook_g3.bin", "s2_ap_hook.bin", "s2_sdr_daemon", "s2_usb3_ctl",
    "die_probe", "b.so", "libodji_loader.so", "s2_rf_switch.sh",
    "odji_boot.sh", "uninstall.sh", "test_dlopen_gps",
    "mods/mod_display_hook.so", "mods/mod_input_guard.so",
    "mods/mod_analog_menu.so", "mods/mod_sdr_view.so",
    "mods/mod_switch_aircraft.so", "mods/mod_sounds.so",
    "mods/mod_background.so", "mods/mod_cal_hide.so",
]

STEP_TITLES = [
    "Check goggles + firmware",
    "Unlock SELinux",
    "Run v1 installer (payload + RF + UI + boot)",
    "Analog runtime",
    "OpenGoggles menu + UI",
    "Boot persistence",
    "Verify analog stack",
]

UNROOT_STEP_TITLES = [
    "Check connection",
    "Run v1 uninstaller (payload + stock restore)",
    "Sweep legacy files",
    "Restore stock UI",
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


def _installer_path():
    return os.path.join(PARENT, *INSTALLER_REL.split("/"))


def _payload_dir():
    return os.path.join(PARENT, *PAYLOAD_REL.split("/"))


def pieces():
    """Presence map of everything the v1 install needs: the installer itself
    plus every payload file (the GUI gate only; installer.py re-verifies)."""
    out = {"installer": os.path.exists(_installer_path())}
    pay = _payload_dir()
    for rel in PAYLOAD_REQUIRED:
        out[rel] = os.path.exists(os.path.join(pay, *rel.split("/")))
    out["themes"] = os.path.isdir(os.path.join(pay, "themes"))
    out["bg"] = os.path.isdir(os.path.join(pay, "bg"))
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
    """Live on-device analog state over adb (one shell round-trip).
    A = v1 boot persistence: gps.default.so DT_NEEDED-patched to load
    /vendor/odji/b.so (the legacy hook-autostart marker is gone)."""
    d = ON_DEVICE_DIR
    out = _sh(adb,
              "echo D:$(pidof s2_sdr_daemon); "
              "echo O:$([ -f %s/analog-on ] && echo 1); "
              "echo A:$(busybox grep -qa '/vendor/odji/b.so' "
              "/vendor/lib64/gps.default.so 2>/dev/null && echo 1); "
              "echo M:$([ -f /vendor/odji/mods/mod_analog_menu.so ] "
              "&& echo 1); "
              "echo U:$(pidof dji_glasses)" % d)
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


def _run_installer(adb, extra_args, log, timeout=900):
    """Run installer.py --yes [extra_args] with the GUI's adb directory on
    PATH (the installer discovers adb via shutil.which). Streams every output
    line into the GUI log. Returns the process return code."""
    import sys
    import time
    env = dict(os.environ)
    adb_dir = os.path.dirname(adb)
    if adb_dir:
        env["PATH"] = adb_dir + os.pathsep + env.get("PATH", "")
    # The installer prints spinner glyphs; force UTF-8 on its side so the pipe
    # decodes cleanly instead of filling the GUI log with U+FFFD.
    env["PYTHONIOENCODING"] = "utf-8"
    env["PYTHONUTF8"] = "1"
    py = sys.executable or "python3"
    cmd = [py, "-u", _installer_path(), "--yes"] + list(extra_args)
    log("running: %s" % " ".join(cmd))
    deadline = time.time() + timeout
    try:
        proc = subprocess.Popen(cmd, cwd=os.path.dirname(_installer_path()),
                                stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT,
                                text=True, encoding="utf-8", errors="replace",
                                bufsize=1, env=env)
    except Exception as e:
        log("installer launch failed: %s" % e)
        return 127
    while True:
        if time.time() > deadline:
            proc.kill()
            log("installer timed out after %d s - killed" % timeout)
            return 124
        line = proc.stdout.readline()
        if not line:
            if proc.poll() is not None:
                break
            time.sleep(0.05)
            continue
        line = line.rstrip("\r\n")
        if line.strip():
            log(line)
        if proc.poll() is not None:
            # Drain whatever is left in the pipe after the last newline.
            rest = proc.stdout.read()
            for l in rest.splitlines():
                if l.strip():
                    log(l)
            break
    return proc.wait()


def install(adb, log, step, done, force=False, persist_sh=None):
    """Run the whole analog install by delegating to the v1 installer
    (analog_bundle/analg3n-src/installer/installer.py) - the exact package
    that ships in the payload tree. Callbacks: log(msg), step(i, state, msg),
    done(ok, msg). Runs in the caller's thread (GUI spawns it).
    force/persist_sh are legacy parameters kept for GUI compatibility: the v1
    installer manages re-install and boot persistence (gps patch) itself."""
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
            step(0, "fail", "Missing payload: " + miss)
            done(False, "The v1 installer payload is incomplete: " + miss
                       + ". Restore analog_bundle/analg3n-src/installer/"
                         "payload and try again.")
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

        # -- 2: the v1 installer does everything else: payload verification,
        #    stock backups, /vendor/odji install, RF bring-up, modded UI and
        #    the gps patch boot hook. Its full output streams into this log.
        step(2, "run", "Running v1 installer (~2-4 min)...")
        rc = _run_installer(adb, [], log)
        if rc != 0:
            step(2, "fail", "Installer exited %d" % rc)
            done(False, "The v1 installer failed (exit %d). The goggles are "
                       "safe: a power cycle restores stock. See the log above."
                       % rc)
            return
        step(2, "ok", "Installer finished")
        log("v1 installer completed.")

        # -- 3/4/5: confirm the installer's three outcomes on-device ---------
        st = device_state(adb)
        if st["daemon"]:
            step(3, "ok", "Analog runtime up (daemon pid %s)" % st["daemon"])
            log("Analog daemon running (pid %s)." % st["daemon"])
        else:
            step(3, "fail", "Daemon not running after install")
            done(False, "The installer finished but the SDR daemon is not "
                       "running. Check the log above; a power cycle restores "
                       "stock.")
            return

        if st["mods"] and st["ui"]:
            step(4, "ok", "OpenGoggles menu live")
            log("Modded UI running with the analog menu.")
        else:
            step(4, "fail", "Modded UI not running")
            done(False, "The installer finished but the modded UI is not "
                       "running (mods=%s ui=%s). Power-cycle the goggles; "
                       "the boot hook brings it back."
                       % (st["mods"], st["ui"] or "none"))
            return

        if st["autostart"]:
            step(5, "ok", "Boot hook armed (gps patch)")
            log("Boot persistence: gps.default.so loads /vendor/odji/b.so.")
        else:
            step(5, "fail", "Boot hook not armed")
            done(False, "The installer finished but the gps.default.so boot "
                       "hook is not patched. Re-run the installer.")
            return

        # -- 6: verify -------------------------------------------------------
        step(6, "run", "Verifying...")
        time.sleep(3)
        st = device_state(adb)
        _sh(adb, "touch %s/analog-on" % ON_DEVICE_DIR)
        if not st["daemon"] or not st["ui"] or not st["mods"]:
            step(6, "fail", "Verify failed")
            done(False, "Analog installed but verification failed "
                       "(daemon=%s ui=%s mods=%s). Check the log."
                       % (st["daemon"] or "none", st["ui"] or "none",
                          st["mods"]))
            return
        step(6, "ok", "Analog stack verified")
        done(True, "Analog FPV + OpenGoggles menu installed and running. "
                   "On the goggles: HOLD the BACK button to open the menu. "
                   "The boot hook re-arms itself every power cycle - no PC "
                   "needed after this click.")
    except Exception as e:
        log("ERROR: %s" % e)
        done(False, "Unexpected error: %s" % e)


# Leftovers from older (legacy) installs that the v1 uninstaller does not
# know about: the loose tools it used to push, the state dir, and the files
# the root flow wrote into the stock upgrade_test dir.
def _unroot_paths():
    return [ON_DEVICE_DIR,
            "/data/local/tmp/die_probe",
            "/data/local/tmp/s2_usb3_ctl",
            "/data/local/tmp/s2_ap_hook.bin",
            "/data/local/tmp/s2_sdr_daemon",
            "/data/local/tmp/s2_sdr_daemon.fix30",
            "/data/dji/odji_restore_stage"]


def _unroot_cache_paths():
    return ["/cache/upgrade_test/persist.sh",
            "/cache/upgrade_test/upgrade_info",
            "/cache/upgrade_test/UP_INFO_BLK_UP_TEST_SAVED_CMD",
            "/cache/upgrade_test/persist_proof_ok",
            "/cache/upgrade_test/upgrade_info_temp",
            "/cache/upgrade_test/persist.log",
            "/cache/upgrade_test/stock-ui.log"]


def unroot(adb, log, step, done):
    """Undo the whole install: run installer.py --uninstall (removes
    /vendor/odji, restores stock gps.default.so, reverts RF to stock digital
    and brings the stock UI back), then sweep the legacy loose files older
    installs left behind. The modem hook lives in RAM only, so the done
    message tells the user to power-cycle for a fully clean stock state."""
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

        # -- 1: the v1 uninstaller -------------------------------------------
        step(1, "run", "Running v1 uninstaller (~1 min)...")
        rc = _run_installer(adb, ["--uninstall"], log)
        if rc != 0:
            step(1, "fail", "Uninstaller exited %d" % rc)
            done(False, "The v1 uninstaller failed (exit %d). The goggles are "
                       "safe: a power cycle restores stock. You can also run "
                       "installer.py --recover from a command line." % rc)
            return
        step(1, "ok", "v1 stack removed")
        log("v1 uninstaller completed.")

        # -- 2: sweep legacy leftovers ----------------------------------------
        step(2, "run", "Sweeping legacy files...")
        _sh(adb, "rm -rf %s" % " ".join(_unroot_paths()))
        _sh(adb, "rm -f %s" % " ".join(_unroot_cache_paths()))
        _sh(adb, "sync")
        step(2, "ok", "Legacy files removed")
        log("Legacy runtime files, state dir and boot triggers deleted.")

        # -- 3: stock UI ------------------------------------------------------
        step(3, "run", "Checking stock UI...")
        time.sleep(3)
        if not _sh(adb, "pidof dji_glasses"):
            # The uninstaller normally leaves the stock UI running via init;
            # relaunch it if it did not.
            _sh(adb, "setsid /system/bin/dji_glasses -g -f "
                     ">/dev/null 2>&1 </dev/null &")
            time.sleep(5)
        if not _sh(adb, "pidof dji_glasses"):
            step(3, "fail", "Stock UI failed to start")
            done(False, "Could not restart the stock UI. Power-cycle the "
                       "goggles to get it back.")
            return
        step(3, "ok", "Stock UI running")
        log("Stock UI running without the mod loader.")

        # -- 4: verify ---------------------------------------------------------
        step(4, "run", "Verifying...")
        # Name the survivors instead of just counting them. The stock boot
        # loader recreates a 0-byte /cache/upgrade_test/upgrade_info, so only
        # a NON-EMPTY upgrade_info counts as a persistence leftover.
        vendor_left = _sh(adb, "ls /vendor/odji 2>/dev/null")
        patch_left = _sh(adb, "busybox grep -qa '/vendor/odji/b.so' "
                              "/vendor/lib64/gps.default.so 2>/dev/null "
                              "&& echo gps-patch")
        tmp_left = _sh(adb, "ls %s 2>/dev/null" % ON_DEVICE_DIR)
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
        if (vendor_left.strip() or patch_left.strip() or tmp_left.strip()
                or cache_left.strip() or daemon or not ui):
            step(4, "fail", "Verify failed")
            done(False, "Something survived the cleanup (vendor/odji=[%s] "
                       "gps=[%s] tmp=[%s] cache=[%s] daemon=%s ui=%s). "
                       "Re-run unroot or power-cycle."
                       % (vendor_left.replace("\n", " ").strip() or "-",
                          patch_left.strip() or "-",
                          tmp_left.replace("\n", " ").strip() or "-",
                          cache_left.replace("\n", " ").strip() or "-",
                          daemon or "none", ui or "none"))
            return
        step(4, "ok", "Stock state verified")
        done(True, "Uninstalled: /vendor/odji payload, gps boot hook, analog "
                   "stack and legacy boot triggers removed; stock UI restored. "
                   "The modem hook is RAM-only - power-cycle the goggles once "
                   "for a fully clean stock state.")
    except Exception as e:
        log("ERROR: %s" % e)
        done(False, "Unexpected error: %s" % e)