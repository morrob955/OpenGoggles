#!/system/bin/sh
# bringup_on.sh — device-side Sparrow2 hook bring-up for DJI Goggles 3.
#
# Port of the PC-side orchestrator (analog_run/s2_ap_bringup.py, za530_pro
# profile) to pure on-device I/O so the goggles can hook their own modem at
# boot with no PC attached:
#   - gpio0 sysfs reset pulse            -> BootROM 2ca3:0040
#   - die_probe brload / fbflash / fbdownload over USB
#   - Little Kernel console on /dev/ttyS1 (921600 raw)
#   - s2_usb3_ctl ping + dji.sdrs_agent_service restore
#
# Wired into boot by /cache/upgrade_test/persist.sh section 4, gated by the
# marker file /data/local/tmp/odji/hook-autostart (delete the marker to
# disable). NOTE: pigeon_current_type on this unit reads wa520 but the
# working bring-up forces the za530_pro stage dir (requested profile wins
# over detection in s2_ap_bringup.py) — mirrored here; do NOT gate on
# pigeon. Hardware gate is ro.product.device == e3t_zv902.
#
# FAILURE POLICY: every staged image is RAM-volatile. Abort at any gate ->
# log, restore agent service, exit 1. A failed run can leave the modem
# parked in Little Kernel; a goggles power cycle clears it, or re-run from
# the PC with go_analog.sh. Nothing persistent is modified by this script.

FORCE_ANALOG=0
TUNE_CMD=""
if [ "$1" = "--analog" ]; then
  FORCE_ANALOG=1
  TUNE_CMD="$2"
fi

ODJI=/data/local/tmp/odji
LOG=$ODJI/bringup-on.log
RX=$ODJI/lk_rx.log
DIE=/data/local/tmp/die_probe
CTL=/data/local/tmp/s2_usb3_ctl
HOOK=/data/local/tmp/s2_ap_hook.bin
DAEMON=/data/local/tmp/s2_sdr_daemon
VB=/vendor/modem_firmware/sparrow2
PROF=$VB/za530_pro
NVR=/cali/sdr/nvram
TTY=/dev/ttyS1
PIDF=$ODJI/bringup-on.pid

log() { echo "[$(date +%H:%M:%S)] $*" >> "$LOG"; }

CATPID=""
OFF=0
RESP=""

cleanup() {
  [ -n "$CATPID" ] && kill "$CATPID" 2>/dev/null
}

fail() {
  log "FAIL: $1"
  cleanup
  setprop dji.sdrs_agent_service 1 2>/dev/null
  rm -f "$PIDF"
  exit 1
}

# ---------- preflight (read-only) ----------
[ "$(getprop ro.product.device)" = "e3t_zv902" ] || fail "product $(getprop ro.product.device) != e3t_zv902"
# Firmware gate: hook + staged images are for v01.00.1600 (build 38460) only.
FW=$(getprop ro.build.version.incremental)
[ "$FW" = "38460" ] || fail "firmware build $FW != 38460 (v01.00.1600); update with DJI Assistant 2 first"
[ -x "$DIE" ]  || fail "$DIE missing (push tools once from PC: go_analog.sh)"
[ -x "$CTL" ]  || fail "$CTL missing"
[ -f "$HOOK" ] || fail "$HOOK missing"
[ -f "$VB/bootarea.img" ] || fail "$VB/bootarea.img missing"
[ -d "$PROF" ] || fail "$PROF stage dir missing"

if [ -f "$PIDF" ] && kill -0 "$(cat "$PIDF" 2>/dev/null)" 2>/dev/null; then
  log "already running (pid $(cat "$PIDF" 2>/dev/null)); skip"
  exit 0
fi
echo $$ > "$PIDF"

log "=== bring-up start (boot $(getprop persist.sys.boot_index), build $(getprop ro.build.version.incremental), enforce $(getenforce)) ==="

# ---------- phase 0: kill stale daemon + quiesce stock agent ----------
# The daemon must NOT be alive during bring-up: when 2ca3:1020 re-enumerates
# it re-claims the USB interface, so s2_usb3_ctl ping dies with
# CLAIMINTERFACE(10); and its own startup ping-check makes it exit outright
# on a transitional USB error. Phase 9 restarts it. (Verified 2026-12-08.)
pkill -x s2_sdr_daemon 2>/dev/null
i=0
while pidof s2_sdr_daemon >/dev/null && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
setprop dji.sdrs_agent_service 0
i=0
svc=""
while [ $i -lt 34 ]; do
  svc=$(getprop init.svc.dji_sdrs_agent)
  if [ "$svc" = "stopped" ] || [ -z "$svc" ]; then break; fi
  sleep 0.15
  i=$((i+1))
done
if [ "$svc" != "stopped" ] && [ -n "$svc" ]; then
  log "warn: init.svc.dji_sdrs_agent='$svc' after 5s (continuing)"
fi

# ---------- phase 1: gpio0 reset pulse -> BootROM ----------
echo 0 > /sys/class/gpio/gpio0/value 2>/dev/null || {
  echo 0 > /sys/class/gpio/export 2>/dev/null
  echo out > /sys/class/gpio/gpio0/direction 2>/dev/null
  echo 0 > /sys/class/gpio/gpio0/value 2>/dev/null
}
usleep 20000
echo 1 > /sys/class/gpio/gpio0/value || fail "gpio0 pulse failed"

# ---------- phase 2: BootROM brload, then LK fastboot node ----------
find_node() {
  for d in /sys/bus/usb/devices/*; do
    [ -f "$d/idVendor" ] || continue
    [ "$(cat "$d/idVendor" 2>/dev/null)" = "$1" ] || continue
    [ "$(cat "$d/idProduct" 2>/dev/null)" = "$2" ] || continue
    b=$(cat "$d/busnum" 2>/dev/null)
    a=$(cat "$d/devnum" 2>/dev/null)
    if [ -n "$b" ] && [ -n "$a" ]; then
      printf '/dev/bus/usb/%03d/%03d' "$b" "$a"
      return 0
    fi
  done
  return 1
}

wait_node() { # vid pid tries(0.25s each) -> node on stdout
  i=0
  while [ $i -lt "$3" ]; do
    n=$(find_node "$1" "$2") && { printf '%s' "$n"; return 0; }
    sleep 0.25
    i=$((i+1))
  done
  return 1
}

BR=$(wait_node 2ca3 0040 32) || fail "BootROM 2ca3:0040 never enumerated (8s)"
out=$(DIE_PROBE_ALLOW_SEND=1 "$DIE" "$BR" brload "$VB/bootarea.img" 2>&1)
case "$out" in
  *"brload OK"*) ;;
  *) fail "brload failed: $out" ;;
esac
LK=$(wait_node 18d1 d00d 32) || fail "LK fastboot 18d1:d00d never enumerated (8s)"
log "brload OK; LK node $LK"

# ---------- phase 3: LK console on /dev/ttyS1 ----------
stty -F "$TTY" 921600 raw -echo -iuclc || fail "stty $TTY failed"
: > "$RX"
cat "$TTY" >> "$RX" &
CATPID=$!

lk_send() { printf '%s\r' "$1" > "$TTY"; }

# drain: sleep $1 seconds, put newly received bytes in RESP, advance OFF
lk_drain() {
  sleep "$1"
  sz=$(wc -c < "$RX" 2>/dev/null)
  sz=${sz:-0}
  if [ "$sz" -gt "$OFF" ]; then
    RESP=$(tail -c +$((OFF+1)) "$RX")
    OFF=$sz
  else
    RESP=""
  fi
}

lk_cmd() { # cmd [wait-secs]
  lk_send "$1"
  lk_drain "${2:-0.3}"
}

lk_sync() { # up to 5 empty lines until ']' prompt seen
  i=0
  while [ $i -lt 5 ]; do
    lk_drain 0.15
    lk_send ""
    lk_drain 0.35
    case "$RESP" in
      *"]"*) return 0 ;;
    esac
    i=$((i+1))
  done
  return 1
}

lk_drain 0.3
lk_sync || log "warn: LK ']' prompt not confirmed (continuing; gates will catch a dead console)"

# ---------- phase 4: stage the 12 stock images ----------
lk_cmd "mb 0x6110bcc9 0x57" 0.2

resolve() { # za530_pro subdir first, root fallback
  if [ -f "$PROF/$1" ]; then printf '%s' "$PROF/$1"; else printf '%s' "$VB/$1"; fi
}

stage_fail=0
do_stage() { # partition path
  out=$(DIE_PROBE_ALLOW_SEND=1 "$DIE" "$LK" fbflash "$1" "$2" 2>&1)
  case "$out" in
    *OKAY*) lk_drain 0.15 ;;
    *) log "fbflash $1 <- $2 FAILED: $out"; stage_fail=1 ;;
  esac
}

do_stage modem-pub_key         "$VB/bootarea.img"
do_stage modem-sparrow-scp     "$(resolve scp.img)"
do_stage modem-sparrow-info    "$NVR/share_info.bin"
do_stage modem-sparrow-amt     "$NVR/amt.bin"
do_stage modem-sparrow-pwr     "$(resolve pwr.bin)"
do_stage modem-sparrow-cpnvram "$NVR/cp_nvram.bin"
do_stage modem-sparrow-rfnvram "$NVR/rf_nvram.bin"
do_stage modem-sparrow-ipc     "$(resolve ipc.bin)"
DSP="$(resolve dsp.img)"
do_stage modem-sparrow-dsp     "$DSP"
do_stage modem-sparrow-l1c     "$(resolve l1c.img)"
do_stage modem-sparrow-cp      "$(resolve cp.img)"
do_stage modem-sparrow-ap      "$(resolve ap.img)"
[ "$stage_fail" -eq 0 ] || fail "staging incomplete; modem left in LK (power cycle = stock)"
lk_sync || log "warn: no ']' prompt after staging"
log "all 12 stock images staged"

# ---------- phase 5: OMC gate + hook injection ----------
lk_cmd "dw 0x894 8" 0.3
if ! printf '%s' "$RESP" | grep -qi "0000a625"; then
  fail "OMC gate 0x894 != 0000a625 (ap.img mismatch?): $(printf '%s' "$RESP" | tr '\n' ' ')"
fi
out=$(DIE_PROBE_ALLOW_SEND=1 "$DIE" "$LK" fbdownload "$HOOK" 2>&1)
case "$out" in
  *OKAY*) ;;
  *) fail "fbdownload hook failed: $out" ;;
esac
lk_drain 0.15
lk_sync || log "warn: no ']' prompt after fbdownload"

HSZ=$(wc -c < "$HOOK")
CSZ=$(( (HSZ + 4095) / 4096 * 4096 ))
lk_cmd "mc 0x61128000 0x51000 0x$(printf '%x' "$CSZ")" 0.3
lk_cmd "dw 0x51000 16" 0.3
log "hook @0x51000 ($HSZ B, copy 0x$(printf '%x' "$CSZ")): $(printf '%s' "$RESP" | tr '\n' ' ')"
lk_cmd "mw 0x898 0x00051001" 0.2

# ---------- phase 6: L1C band-4 expansion (conditional) ----------
lk_cmd "dw 0x71047084 4" 0.3
if printf '%s' "$RESP" | grep -qi "0a8009eb"; then
  lk_cmd "mw 0x71047078 0x00000000" 0.05
  lk_cmd "mw 0x71047084 0x0ADF08EC" 0.05
  lk_cmd "mw 0x71047088 0x00537924" 0.05
  lk_cmd "mw 0x71047090 0x00000000" 0.05
  lk_cmd "mw 0x710493F4 0x00000888" 0.05
  lk_cmd "mw 0x710493F8 0x000008EC" 0.05
  lk_cmd "mw 0x71049408 0x01F40000" 0.05
  lk_cmd "mw 0x7104940C 0x02270000" 0.05
  log "L1C band 4 expanded to full 5470.5..5969.5 MHz"
else
  log "warn: L1C 0x71047084 mismatch (skip band expansion): $(printf '%s' "$RESP" | tr '\n' ' ')"
fi

# ---------- phase 7: mailbox go + stock AP boot trigger ----------
for a in 6110bcca 6110bccb 6110bccc 6110bccd 6110bcce 6110bcd0 6110bcd1; do
  lk_cmd "mb 0x$a 0x06" 0.05
done
out=$(DIE_PROBE_ALLOW_SEND=1 "$DIE" "$LK" fbflash modem-sparrow-dsp "$DSP" 2>&1)
log "trigger fbflash dsp: $(printf '%s' "$out" | tr '\n' ' ')"
lk_drain 2.5
log "LK boot tail: $(printf '%s' "$RESP" | tr '\r\n' '  ' | tail -c 300)"
cleanup
CATPID=""

# ---------- phase 8: hooked AP enumeration + agent restore ----------
NODE=$(wait_node 2ca3 1020 32) || fail "hooked AP never enumerated 2ca3:1020 (see LK boot tail above)"
log "hooked AP enumerated at $NODE"
sleep 0.5
"$CTL" ping > "$ODJI/ping_pre.txt" 2>&1
PRC=$?
log "pre-agent ping rc=$PRC: $(tr '\n' ' ' < "$ODJI/ping_pre.txt" 2>/dev/null)"
setprop dji.sdrs_agent_service 1
sleep 3.5
i=0
ping_ok=0
while [ $i -lt 5 ]; do
  if "$CTL" ping > "$ODJI/ping_post.txt" 2>&1; then ping_ok=1; break; fi
  sleep 0.6
  i=$((i+1))
done
if [ "$ping_ok" -ne 1 ]; then
  fail "post-agent ping never OK (hooked but USB3 link down): $(tr '\n' ' ' < "$ODJI/ping_post.txt" 2>/dev/null)"
fi
log "POST ping OK: $(tr '\n' ' ' < "$ODJI/ping_post.txt")"

# ---------- phase 9: daemon restart + tune (mirrors go_analog.sh 4+6) ----------
# Respect analog.conf: only enter analog mode and open the menu if no conf
# exists yet (fresh install) or startup=1 (REMEMBER) with mode=1 (ANALOG).
# When startup=0 (ALWAYS DIGITAL) or mode=0, keep the daemon ready in digital
# mode so it does not hijack an active digital (O4/O3) link or pop open the menu.
want_analog() {
  [ "$FORCE_ANALOG" = "1" ] && return 0
  conf="$ODJI/analog.conf"
  [ -f "$conf" ] || return 0
  st=0; md=0
  while IFS='=' read -r k v; do
    case "$k" in
      startup) st="$v" ;;
      mode)    md="$v" ;;
    esac
  done < "$conf"
  [ "$st" = "1" ] && [ "$md" = "1" ]
}

resolve_tune_cmd() {
  case "$TUNE_CMD" in
    "set-mode analog band "*)
      printf '%s' "$TUNE_CMD"
      return 0
      ;;
  esac
  if [ -f "$ODJI/analog.conf" ]; then
    cb=""; cc=""; cf=""
    while IFS='=' read -r k v; do
      case "$k" in
        band)     cb="$v" ;;
        channel)  cc="$v" ;;
        freq_mhz) cf="$v" ;;
      esac
    done < "$ODJI/analog.conf"
    if [ -n "$cb" ] && [ -n "$cc" ] && [ -n "$cf" ]; then
      printf 'set-mode analog band %s ch %d freq %s' "$cb" "$((cc + 1))" "$cf"
      return 0
    fi
  fi
  printf 'set-mode analog band D ch 7 freq 5584'
}

if [ -x "$DAEMON" ]; then
  pkill -x s2_sdr_daemon 2>/dev/null
  i=0
  while pidof s2_sdr_daemon >/dev/null && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
  mkdir -p "$ODJI"
  if [ -s "$ODJI/analog.cmd" ]; then
    mv "$ODJI/analog.cmd" "$ODJI/analog.cmd.$(date +%Y%m%d-%H%M%S)"
  fi
  touch "$ODJI/analog.cmd"
  setsid "$DAEMON" --daemon > "$ODJI/sdr-daemon.log" 2>&1 < /dev/null &
  sleep 3
  if want_analog; then
    TUNE_LINE=$(resolve_tune_cmd)
    {
      printf 'set-amask 0x04\n'
      printf '%s\n' "$TUNE_LINE"
      printf 'set-nosig 1\n'
    } >> "$ODJI/analog.cmd"
    sleep 3
    echo 'set-demod radio' >> "$ODJI/analog.cmd"; sleep 1
    for c in "set-presend 1" "set-sleep 0" "set-window 30" "set-workers 2" "set-gate 0"; do
      echo "$c" >> "$ODJI/analog.cmd"
      sleep 1
    done
    echo 'set-amask 0x04' >> "$ODJI/analog.cmd"
    touch "$ODJI/analog-on" 2>/dev/null
    log "daemon restarted + tuned ($TUNE_LINE)"
  else
    {
      printf 'set-amask 0x04\n'
      printf 'set-nosig 1\n'
      printf 'set-demod radio\n'
      printf 'set-presend 1\n'
      printf 'set-sleep 0\n'
      printf 'set-window 30\n'
      printf 'set-workers 2\n'
      printf 'set-gate 0\n'
      printf 'set-mode digital\n'
    } >> "$ODJI/analog.cmd"
    rm -f "$ODJI/analog-on" 2>/dev/null
    log "daemon restarted in digital mode (respecting analog.conf)"
  fi
else
  log "warn: $DAEMON missing; hook is up but no daemon/tune (PC go_analog.sh for full stack)"
fi
rm -f "$PIDF"
log "=== bring-up OK ==="
exit 0