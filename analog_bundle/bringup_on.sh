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
SPLASH_ONLY=""
if [ "$1" = "--analog" ]; then
  FORCE_ANALOG=1
  TUNE_CMD="$2"
elif [ "$1" = "--splash" ]; then
  FORCE_ANALOG=1
  SPLASH_ONLY="$2"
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

# ---------- on-device waiting UI (analog.status + sdr-canvas.bin) ----------
# Updates analog.status (shown in the OpenGoggles menu status strip) and, when
# triggered on demand (--analog), renders a 640x360 progress card into
# sdr-canvas.bin (blitted fullscreen by mod_sdr_view.so) until s2_sdr_daemon
# takes over with live analog video.
UIPID=""

ui_stop_keepalive() {
  if [ -n "$UIPID" ]; then
    kill "$UIPID" 2>/dev/null
    UIPID=""
  fi
}

ui_start_keepalive() {
  [ -n "$UIPID" ] && return 0
  # Bump 1 byte of the canvas seq every 0.4 s so mod_sdr_view.so repaints over
  # any stock dji_glasses OSD refresh during the ~35 s bring-up.
  (
    b=1
    while [ -f "$ODJI/sdr-canvas.bin" ]; do
      sleep 0.4
      [ -f "$ODJI/sdr-canvas.bin" ] || break
      oct=$(printf '%03o' "$b")
      printf "\\$oct" | busybox dd of="$ODJI/sdr-canvas.bin" bs=1 seek=12 count=1 conv=notrunc 2>/dev/null
      b=$(( (b % 250) + 1 ))
    done
  ) &
  UIPID=$!
}

ui_write_splash() {
  mkdir -p "$ODJI"
  case "$1" in
    1)
      busybox base64 -d <<'SPLASH_EOF' | busybox gzip -dc > "$ODJI/sdr-canvas.bin.tmp" 2>/dev/null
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
SPLASH_EOF
      ;;
    2)
      busybox base64 -d <<'SPLASH_EOF' | busybox gzip -dc > "$ODJI/sdr-canvas.bin.tmp" 2>/dev/null
H4sIAAAAAAAC/+3dO44cVRSA4YYUiQQsJCI0ZETkTsktwSbYBeTO8CK8HaTZgyUnI+9gcGha0933
cc6pW9Uf0ifbMzXVt27XTP90PebNH7/9/vfXp9OfX51On//467PTv69Op3+en59PDf99/+03zwAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAbOf1Lz8DAJTSYPoP
ANB/1Pff0+MDAEAq/af/AAD9h/4DAPQf+g8A0H/E99/DD98BAKTSf/oPANB/6D8AQP+h/wAA/Yf+
AwD0H/oPANB/6D8AQP+h/wAA/af/9B8AoP/0HwCA/tN/AAD6T/8BAOg//QcAoP/0HwCg//Sf/gMA
9B/6DwDQf+g/AED/of8AAP2H/gMA9B/6DwDQf+g/AED/6T/7JACg//QfAID+038AAPpP/wEA6D/9
BwCg//QfZHh6fLhp5msz1nNpnS2P1bv8zHYddT29j5X9vGfsk6D/0H/oP/2n//Qf6D/0H/pP/+k/
/Qf6T//BHptvZvmt1tP72r+X7Trqeio70vc3+g/9B/pP/+k/0H/oP9B/uk3/gf5D/6H/jt0TUR/f
yzzvpbf0H+g//Qf6T//pP/0H+k//gf7Tf7pN/4H+03+wZv+tdh+ZmXMEZ7a3sv+ixpO9XZX3anHP
F/Qf+g/0n/7Tf/oP/Yf+A/2n//Qf6D/0H/rvPs9Lc9+WYzzvzhdE/6H/QP/pNv2n/9B/6D/Qf7pN
/+k/9B/6D/2n/3Sb/vPzAP2H/kP/6T/r0X+g/9B/6D/9Zz36D/Qf+o+jtmDG/VYy7gOS3Tdb3eOm
8p4pUfO8x/X4vkf/of/Qf/pP/+k/0H/oP/Sf/tN/+g/0H/oPANB/6D8AQP/pPwAA/af/AAD0n/4D
ANB/+g8AQP/pPwAA/af/AAD9h/4DAPQf+g8A0H/oPwBA/6H/AAD9h/4DAPQf+g8A0H/oPwBA/+k/
AAD9p/8AAPSf/oMYnz5+uKp1ufPlb33d6Diqx3Nr3kbXH/18VY9/dLt65ydrPnv3n9H9rHf+Qf/p
P9B/+k//6T/Qf/oPojsi6+t7Px+9vqjxt76+Z7/ej85n1viz5nuV+Vx9/KD/9B/oP/2n//Qf6D/9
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
SPLASH_EOF
      ;;
    3)
      busybox base64 -d <<'SPLASH_EOF' | busybox gzip -dc > "$ODJI/sdr-canvas.bin.tmp" 2>/dev/null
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
SPLASH_EOF
      ;;
    4)
      busybox base64 -d <<'SPLASH_EOF' | busybox gzip -dc > "$ODJI/sdr-canvas.bin.tmp" 2>/dev/null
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
AAAAAAAAAAAAAAAAAAAAAACAcf4C4rulPkAQDgA=
SPLASH_EOF
      ;;
    fail)
      busybox base64 -d <<'SPLASH_EOF' | busybox gzip -dc > "$ODJI/sdr-canvas.bin.tmp" 2>/dev/null
H4sIAAAAAAAC/+3dPY7kRBiAYUOKBAEgJCIEGRE5aedIcAluAflm7CH2OpwCiWj2BsNqpQ1YTbfr
5/uqyvaD9Ijdnm63XfZMv9vu8vzy2+3XPz/dtt8/2bYvtu2Pd3/c/v562/56fn7eCv776vPPngEA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAmOfnH38AABhKg+k/
AED/Mb7/brcnAIBU+k//AQD6D/0HAOg/9B8AoP+I77/vv/kSACCV/tN/AID+Q/8BAPoP/QcA6D/0
HwCg/9B/AID+Q/8BAPoP/QcA6D/9p/8AAP2n/wAA9J/+AwDQf/oPAED/6T8AAP2n/wAA/af/9B8A
oP/QfwCA/kP/AQD6D/0HAOg/9B8AoP/QfwCA/kP/AQD6T/85JgEA/af/AAD0n/4DANB/+g8AQP/p
PwAA/af/aHO7Pe0qeWztc62wPtnjk7Gckdt1b91qHztyv49cTva+W22cV/s+jRqf1b430X/6D/2n
//Sf/tN/+g/9p//Qf/pP/+k//af/0H/6j56fmz33j/q5n7E+q41PxvNmb9escVttnFdo9CPul9W2
K+rfpV5D9B/6T//pP/2n//Sf/kP/of/0n/7Tf/pP/+k/9J/+039X6L+M26/Wf0fpCf2n/67Wf1pQ
/6H/9J/+03/6T//pP/2n/9B/+k//6T/9p//0H/oP/Xf0a77UXjeh9rlmrc9qfTzrehMZ65BxDZGM
42e1bj76dW1W6L/VrmOF/tN/+k//6T/9p//0n/5D/+k/9J/+03/6T//pP/Sf/uNMn/9z/ZdzvK4c
5XNjqx0PPv/n83/oP/2n//Sf/tN/+k//6T/0n/5D/+k//af/9J/+Q//pP/Sf/tN/eeN89M//6b+5
y9F8+g/9p//0n/7Tf/pP/6H/0H/6T//pP/2n//Qf+g/9p//mLmfktTNGXqtihetlHLH/jtjlK/ff
CtejGbkcrxv6D/2n//Sf/tN/+k//of/Qf/pP/+k//af/9B/6D/0HAOg//QcAoP/0HwCA/tN/AAD6
T/8BAOg//QcAoP/0HwCg/zSY/gMA9B/6DwDQf+g/AED/of8AAP2H/gMA9B/6DwDQf+g/AED/6T8A
AP2n/wAA9J/+AwDQf/oPXvL233/eq/36h9s/1nq/vfvfe3zr+teOT+/2tm736P2Vffy0jk/U/upd
n1H7N2t8QP/pP9B/+k//6T/Qf/qP6/bf3uti7+t9badkrf+ovonu7dLtmtXHo8and31Gr/9q4wP6
T/+B/tN/+k//gf7Tfzj/W/v30a9/vet/lv4btf36T/+h/9B/6D/9p//0n/5D/6H/0H8Zr3+t8yGy
+m/U5/ej5nfUju+o+Tez53/Muv8q4wP6T/+B/tN/+k//gf7Tf+i/1c9/RZ9PzR6f0dtz9Pkf2cfz
audrZ5+/B/2n/9B/+k//6T/9h/7Tf/oP/XeU67+s3jfZ53/1X+zxk3171vED+k//gf7Tf/pP/4H+
03+QNd/A738bO55Ry8+edzG6Y0bNX1lt/4L+03+g//Sf/tN/oP/0HwCA/tN/AAD6T/8BAPpPg+k/
AED/of8AAP2H/gMA9B/6DwDQf+g/AED/of8AAP2H/gMA9J/+AwDQf/oPAED/6T8AAP2n/wAA9J/+
AwDQf/oPANB/Gkz/AQD6D/0HAOg/9B8AoP/QfwCA/kP/AQD6D/0HAOg/9B8AoP/0HwCA/tN/AAD6
T/8BAOg//QcAoP/0HwCA/tN/AID+Q/8BAPoP/QcA6D/0HwCg/9B/AID+Q/8BAPoP/QcA6D/0HwCg
//Qfq3nz+tVDtY+7d7+95ZSuT+39s8epd3ujl1+7f3vHqXX5Wfsraj16HzdqfEZtb9Z+GHX8ZH//
ov/Qf/pP/+k//af/9B/6T//pvyP0X22fzbr/6J/XZx+f2cfT6vtr9vrNPn6it++o46P79B/6T//p
P/2n//Sf/kP/of/033X7b/Triv7Tf/pv3P7VffoP/af/9J/+03/6T/+h/9B/V5z/0fvzt/TvWZ9/
P9rrWfb8j7P2X/bx0zqeWX2zyvfLquPTut5eI/Qf+k//6T/9p//0n/5D/6H/rnD+d1b/rXK+5iz9
d9Xzv6Ov55G9/b3fP7O7Zvb4OP+r/9B/6D/9p//0n/7Tf/oP/af/8vqv9vbe9Rl1/vdor2dXnf8x
6roeqxwPq17HZLXvF9d/0X/oP/2n//Sf/tN/+k//6T/0n/7r/3z3qN//lt0/WZ9nbx3P7N+vlX08
zZqvM/v3DWYdD1nbmz3/ZtTx4/e/6T/0H/pP/+k//af/9J/+Q/8BAPoP/QcA6D/0HwCg/9B/AID+
Q/8BAPpP/zkmAQD9p/8AAPSf/gMA0H/6DwBA/+k/AAD9p/8AAP2n//QfAKD/0H8AgP5D/wEA+g/9
BwDoP/QfAKD/0H8AgP5D/wEA+k//AQDoP/0HAKD/9B8AgP7TfwAA+k//AQDoP/0HAOg/Dab/AAD9
h/4DAPQf+g8A0H/oPwBA/3HN/vuwHQBwZvoP/af/ANB/+o+r999P330LAKej/9B/+g8A/af/0H/6
DwD9p//QfwCg//Qf+g8A9J/+03/6DwD0n/7Tf/oPAPSf/tN/+g8A9J/+03/6DwD0n/7Tf/oPAPSf
/tN/+g8A9J/+03/6DwD0H/pP/wGA/kP/6T8A9J/+Q//pPwD0n/5D/+k/APSf/kP/AYD+03/oPwDQ
f/pP/+k/ANB/+k//6T8A0H/6T//pPwDQf/pP/+k/ANB/+k//6T8A0H/6T//pPwDQf/pP/8UfTwBw
ZvoP/af/ANB/+o+r9h8AoP/QfwCA/kP/AQD6T//pPwBA/+k/AAD9p/8AAPSf/gMA0H/6DwBA/+k/
AAD9p/8AAP2H/gP23G5PRUofV/s89+6Xtf616w3oP/Qf6D/9B+g/9B+cof+i7p/99az760DQf+g/
0H/6D9B/6D/Qf+ftPx0I+g/9B/pP/wH6D/0HV5z/ETVfJLv/ouaX6D/Qf+g/0H/6D9B/6D9w/tf5
X0D/of9A/+k/QP/pP8ck6D/XfwH0n/4D9J/+A/Sf/gOu0H9Z80v8/jfQf/pP/wH6T/+B/kP/AQD6
D/0HAOg/9B8AoP/QfwCA/kP/AQD6D/0HAOg//eeYBAD0n/4DANB/+g8AQP/pPwAA/af/AAD0n/4D
APSf/tN/AID+Q/8BAPoP/QcA6D/0HwCg/9B/AID+Q/8BAPoP/QcA6D/9BwCg//QfAID+038AAPpP
/wEA6D/9BwCg//QfAKD/NJj+AwD0H/qPc3rz+tX/vHTb3u01z/Xxch6tz711vPe1kuctGYfW20vH
o2ScS+6/t/yS8Swdi9pxLtmPteNZsl0949azPnv7ofd4A/2n/yCy/SJur32ukj9H/H1v+SXd0HN7
6Rjea4CX/tyzvS8tp2Zf1zRnzbiVjEPkfqnttpf2RU//Ra0n6D/9B0ftv94+GNl/rfdv6b9H/4/s
v5rWm9F/JeMQ3VW96xF9vIH+03+Qef537zxd67nfmtf5vXOEj85dt/Rha/+VnLeN6oHS85i1PRXV
f3v7pfT4KTnf++hzBLXnf1vOv997bzJ6fzsHjP7TfzD6/cDI9/9a3u+KeP+vt1+i37+p+VrU8kf0
X8/7mdH9GvW+Wtb7iM7/ov/Qf+i/3M//ZfRfT2es2n+l+yKy/2ofd4T+K3n/Wf+h/9B/rDr3N3L+
b8380sj+qz1v2zvPt3Y+b3T/1c4zLZl/3TIftuS4ipjPW3rs9v67pWV9Io83/Yf+038AAPpP/wEA
6D/9BwCg//QfAID+038AAPpP/wEA+g/9BwDoP/QfAKD/0H8AgP5D/wEA+g/9BwDoP/QfAKD/9J/+
AwD0n/4DANB/+g8AQP/pPwAA/af/AAD0n/4DANB/+g8A0H/oPwBA/6H/AAD9h/4DAPQf+g8A0H/o
PwBA/6H/AAD9p//0HwCg//QfAID+O3f/AQCMosH0HwCg/wAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAGOc/evSsLUAQDgA=
SPLASH_EOF
      ;;
    *) return 1 ;;
  esac
  if [ -s "$ODJI/sdr-canvas.bin.tmp" ]; then
    mv "$ODJI/sdr-canvas.bin.tmp" "$ODJI/sdr-canvas.bin"
  else
    rm -f "$ODJI/sdr-canvas.bin.tmp"
  fi
}

ui_step() { # step_id die_label
  mkdir -p "$ODJI"
  printf 'link=0\narmed=0\nsignal_db=-110\ntemp_c=0\nframes=0\nuptime_s=0\ndie=%s\nair_model=OpenGoggles-Bringup\n' "$2" > "$ODJI/analog.status.tmp"
  mv "$ODJI/analog.status.tmp" "$ODJI/analog.status"
  [ "$FORCE_ANALOG" = "1" ] || return 0
  if [ "$1" = "1" ] && [ -f "$ODJI/analog-on" ]; then
    rm -f "$ODJI/analog-on"
    sleep 0.25
  fi
  ui_write_splash "$1"
  if [ "$1" = "fail" ]; then
    ui_stop_keepalive
  else
    ui_start_keepalive
  fi
}

if [ -n "$SPLASH_ONLY" ]; then
  ui_step "$SPLASH_ONLY" "STARTING ANALOG"
  ui_stop_keepalive
  exit 0
fi

cleanup() {
  [ -n "$CATPID" ] && kill "$CATPID" 2>/dev/null
  ui_stop_keepalive
}

fail() {
  log "FAIL: $1"
  cleanup
  ui_step fail "HOOK FAILED"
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

BOOT_IDX=$(getprop persist.sys.boot_index)
if [ -f "$PIDF" ]; then
  OLD=$(cat "$PIDF" 2>/dev/null)
  case "$OLD" in
    "${BOOT_IDX}:"*)
      OLDPID=${OLD#*:}
      if [ -n "$OLDPID" ] && kill -0 "$OLDPID" 2>/dev/null; then
        log "already running (pid $OLDPID); skip"
        exit 0
      fi
      ;;
  esac
fi
echo "${BOOT_IDX}:$$" > "$PIDF"

log "=== bring-up start (boot $(getprop persist.sys.boot_index), build $(getprop ro.build.version.incremental), enforce $(getenforce)) ==="

ui_step 1 "HOOKING 1/4 RESET"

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

ui_step 2 "HOOKING 2/4 STAGING"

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

ui_step 3 "HOOKING 3/4 AP HOOK"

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
  ui_step 4 "HOOKING 4/4 DAEMON"
  # Hand sdr-canvas.bin cleanly to s2_sdr_daemon (95% card stays up until frame 1)
  ui_stop_keepalive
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
    [ "$FORCE_ANALOG" = "1" ] || touch "$ODJI/analog-on" 2>/dev/null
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