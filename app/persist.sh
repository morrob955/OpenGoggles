#!/system/bin/sh
# Goggles 3 self-rearming boot persistence + OpenGoggles autostart
# Armed command: /system/bin/sh /cache/upgrade_test/persist.sh # upgrade_test
# sh-prefix is required: SELinux blocks EXEC of cache_file, but read+interpret
# is allowed (sh lives on verity /system).

# 1) Flip SELinux permissive (guarded devmem)
V=$(busybox devmem 0x17B6648 32)
if [ "$V" = "0x01000100" ]; then busybox devmem 0x17B6649 8 0x00; fi

# Immediate evidence of execution
BOOT=$(getprop persist.sys.boot_index)
echo "persist_ran_boot_${BOOT}_$(date +%s)" >> /cache/upgrade_test/persist.log
touch /cache/upgrade_test/persist_proof_ok

# 2) DELAYED re-arm: the loader rm's the block file AFTER system() returns,
# so write the tags from an orphaned background subshell once it has exited.
(
  sleep 8
  CMD="/system/bin/sh /cache/upgrade_test/persist.sh # upgrade_test"
  LEN=$(printf '%s' "$CMD" | busybox wc -c)
  printf '%s' "$CMD" > /cache/upgrade_test/UP_INFO_BLK_UP_TEST_SAVED_CMD
  printf 'upgrade_tag:client_saved_cmd_size\nvalue:0x%x\n' "$LEN" > /cache/upgrade_test/upgrade_info
  sync
  echo "rearmed_boot_${BOOT}_$(date +%s)" >> /cache/upgrade_test/persist.log
) &

# 3) OpenGoggles autostart: once the stock UI is up, swap it for the
# mod-loaded UI (loader + display-hook + input-guard; sdr-view/opengoggles
# come from ODJI_MODS_DIR) and pop the menu. Fallback to stock UI if the
# mod launch dies within 10 s.
(
  sleep 25
  ODJI=/data/local/tmp/odji
  [ -f "$ODJI/mods/mod_opengoggles.so" ] || exit 0
  i=0; while ! pidof dji_glasses >/dev/null && [ $i -lt 60 ]; do sleep 1; i=$((i+1)); done
  pidof dji_glasses >/dev/null || exit 0
  setprop dji.glasses_service 0
  kill $(pidof dji_glasses) 2>/dev/null
  i=0; while pidof dji_glasses >/dev/null && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
  pidof dji_glasses >/dev/null && { kill -9 $(pidof dji_glasses); sleep 1; }
  # Respect analog.conf: only auto-open the menu on boot if no conf exists yet
  # (fresh install) or startup=1 (REMEMBER) with mode=1 (ANALOG).
  WANT_ANALOG=1
  if [ -f "$ODJI/analog.conf" ]; then
    ST=0; MD=0
    while IFS='=' read -r k v; do
      case "$k" in
        startup) ST="$v" ;;
        mode)    MD="$v" ;;
      esac
    done < "$ODJI/analog.conf"
    [ "$ST" = "1" ] && [ "$MD" = "1" ] || WANT_ANALOG=0
  fi
  [ "$WANT_ANALOG" = "1" ] || rm -f "$ODJI/analog-on"
  # Env assignments BEFORE setsid: toybox setsid execs its first arg as the
  # program, so a trailing VAR=value would be exec'd as a filename.
  ODJI_MODS_DIR=$ODJI/mods LD_PRELOAD=$ODJI/libodji_loader.so:$ODJI/mods/mod_display_hook.so:$ODJI/mods/mod_input_guard.so setsid /system/bin/dji_glasses -g -f >> $ODJI/odji-ui.log 2>&1 < /dev/null &
  sleep 10
  if ! pidof dji_glasses >/dev/null; then
    echo "mod_ui_failed_boot_${BOOT} fallback stock" >> /cache/upgrade_test/persist.log
    setsid /system/bin/dji_glasses -g -f >> /cache/upgrade_test/stock-ui.log 2>&1 < /dev/null &
  else
    [ "$WANT_ANALOG" = "1" ] && touch "$ODJI/analog-on"
    echo "mod_ui_up_boot_${BOOT}_analog_${WANT_ANALOG}" >> /cache/upgrade_test/persist.log
  fi
) &

# 4) ON-DEVICE HOOK BRING-UP:
# - If startup wants analog (fresh install, or startup=1 & mode=1 in
#   analog.conf), hook Sparrow2 automatically at boot + 55 s.
# - Otherwise (ALWAYS DIGITAL / mode=0), do NOT reset or touch the Sparrow2
#   modem at boot at all — keep stock digital untouched for safe flight, and
#   watch analog.cmd to run bringup_on.sh on demand only when the user
#   explicitly selects Analog in the OpenGoggles menu.
# Gated by /data/local/tmp/odji/hook-autostart (delete to disable completely).
(
  ODJI=/data/local/tmp/odji
  [ -f "$ODJI/hook-autostart" ] || exit 0
  [ -f "$ODJI/bringup_on.sh" ] || exit 0
  WANT_ANALOG=1
  if [ -f "$ODJI/analog.conf" ]; then
    ST=0; MD=0
    while IFS='=' read -r k v; do
      case "$k" in
        startup) ST="$v" ;;
        mode)    MD="$v" ;;
      esac
    done < "$ODJI/analog.conf"
    [ "$ST" = "1" ] && [ "$MD" = "1" ] || WANT_ANALOG=0
  fi
  B=$(getprop persist.sys.boot_index)
  if [ "$WANT_ANALOG" = "1" ]; then
    sleep 55
    /system/bin/sh "$ODJI/bringup_on.sh" >> /cache/upgrade_test/persist.log 2>&1
    echo "bringup_rc_$?_boot_${B}" >> /cache/upgrade_test/persist.log
  else
    # Clear stale status/canvas from previous boot so stock digital starts clean.
    rm -f "$ODJI/analog.status" "$ODJI/sdr-canvas.bin"
    touch "$ODJI/analog.cmd"
    OFF=$(wc -c < "$ODJI/analog.cmd" 2>/dev/null)
    OFF=${OFF:-0}
    WPIDF="$ODJI/ondemand-watch.pid"
    if [ -f "$WPIDF" ]; then
      OLD=$(cat "$WPIDF" 2>/dev/null)
      case "$OLD" in
        "${B}:"*)
          OLDPID=${OLD#*:}
          if [ -n "$OLDPID" ] && kill -0 "$OLDPID" 2>/dev/null; then
            exit 0
          fi
          ;;
      esac
    fi
    echo "${B}:$$" > "$WPIDF"
    echo "ondemand_watch_boot_${B}_off_${OFF}" >> /cache/upgrade_test/persist.log
    while :; do
      sleep 1
      pidof s2_sdr_daemon >/dev/null && { rm -f "$WPIDF"; exit 0; }
      [ -f "$ODJI/hook-autostart" ] || { rm -f "$WPIDF"; exit 0; }
      SZ=$(wc -c < "$ODJI/analog.cmd" 2>/dev/null)
      SZ=${SZ:-0}
      [ "$SZ" -lt "$OFF" ] && OFF=0
      if [ "$SZ" -gt "$OFF" ]; then
        sleep 0.5
        SZ=$(wc -c < "$ODJI/analog.cmd" 2>/dev/null)
        SZ=${SZ:-0}
        NEW=$(tail -c +$((OFF+1)) "$ODJI/analog.cmd" 2>/dev/null)
        OFF=$SZ
        LAST_MODE=$(printf '%s\n' "$NEW" | grep '^set-mode ' | tail -n 1)
        case "$LAST_MODE" in
          "set-mode analog"*)
            echo "ondemand_bringup_boot_${B}_${LAST_MODE}" >> /cache/upgrade_test/persist.log
            /system/bin/sh "$ODJI/bringup_on.sh" --analog "$LAST_MODE" >> /cache/upgrade_test/persist.log 2>&1
            RC=$?
            echo "ondemand_bringup_rc_${RC}_boot_${B}" >> /cache/upgrade_test/persist.log
            if [ "$RC" -eq 0 ]; then
              rm -f "$WPIDF"
              exit 0
            fi
            OFF=$(wc -c < "$ODJI/analog.cmd" 2>/dev/null)
            OFF=${OFF:-0}
            ;;
        esac
      fi
    done
  fi
) &
