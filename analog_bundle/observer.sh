#!/system/bin/sh
# observer.sh — overnight watch rig for the analog pk route.
#
# Two triggers:
#   death: daemon log tail is PKFAIL/LOOPFAIL spam (hook stopped answering
#          asks) -> run bringup_on.sh (cooldown 20s, capped 40 runs/night).
#   lock : pk_peak_ema >= 300 in analog.status. Real RF amplitude; the
#          demod artifact-lock seen with a silent drone sits at 23-53, and
#          this morning's real carrier peaked 975-2047. On lock: snapshot
#          the canvas, dump the pk ring (pkphdump), keep a log slice and the
#          status block into caps/ (cooldown 20s, capped 200).
D=/data/local/tmp/odji
CAP=$D/caps
mkdir -p "$CAP"
log() { echo "[$(date +%H:%M:%S)] $*"; }
bringups=0
caps=0
last_cap=0
while [ $bringups -lt 40 ] && [ $caps -lt 200 ]; do
  t=$(tail -3 $D/sdr-daemon.log 2>/dev/null | grep -cE "LOOPFAIL|PKFAIL")
  if [ "$t" -ge 2 ]; then
    log "hook dead detected (bringups=$bringups)"
    bringups=$((bringups+1))
    T3=$(date +%Y%m%d-%H%M%S)
    tail -c 40000 $D/sdr-daemon.log > $CAP/deathlog_${T3}.txt 2>/dev/null
    grep -E 'signal_db=|pk_peak_ema=|hsync=|video_live=|route=' $D/analog.status > $CAP/deathstat_${T3}.txt 2>/dev/null
    sleep 20
    sh $D/bringup_on.sh >> $D/bringup-on.log 2>&1
    log "bringup finished"
    sleep 10
    continue
  fi
  pk=$(grep -o 'pk_peak_ema=[0-9-]*' $D/analog.status 2>/dev/null | cut -d= -f2)
  now=$(date +%s)
  if [ "${pk:-0}" -ge 300 ] && [ $((now - last_cap)) -ge 20 ]; then
    last_cap=$now
    caps=$((caps+1))
    T2=$(date +%Y%m%d-%H%M%S)
    cp $D/sdr-canvas.bin $CAP/canvas_${T2}.bin 2>/dev/null
    echo pkphdump >> $D/analog.cmd
    sleep 2
    cp $D/pkph.bin $CAP/pkph_${T2}.bin 2>/dev/null
    tail -c 20000 $D/sdr-daemon.log > $CAP/log_${T2}.txt 2>/dev/null
    grep -E 'signal_db=|pk_peak_ema=|hsync=|video_live=|route=' $D/analog.status > $CAP/stat_${T2}.txt 2>/dev/null
    log "CAPTURE $caps: pk=$pk -> caps/*_${T2}.*"
  fi
  sleep 5
done
log "observer done (bringups=$bringups caps=$caps)"