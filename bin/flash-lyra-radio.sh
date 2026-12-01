#!/bin/bash
# Flash a Lyra-attached ProMicro transparent radio over its UF2 bootloader.
# usage: flash-lyra-radio.sh <tft|bench> <image.uf2>
# tft   = lyra-tft,   43C2192F2DFEE099
# bench = lyra-bench, C4BB0930D953D0A3
# The Pi radio has its own flash-radio.sh. This only touches the named ProMicro's by-id path.
set -u
NODE=${1:-}
IMG=${2:-}
case "$NODE" in
tft | lyra-tft)
    SSH=lyra@192.168.1.197
    SUDO=sudo
    SERIAL=43C2192F2DFEE099
    ;;
bench | lyra-bench)
    SSH=root@192.168.1.190
    SUDO=
    SERIAL=C4BB0930D953D0A3
    ;;
*)
    echo "usage: $0 <tft|bench> <image.uf2>" >&2
    exit 2
    ;;
esac
DEV=/dev/serial/by-id/usb-Nologo_ProMicro_compatible_nRF52840_${SERIAL}-if00
[ -f "$IMG" ] || {
    echo "no image $IMG" >&2
    exit 2
}
scp -q -o BatchMode=yes "$IMG" "$SSH":/var/tmp/lyra-radio.uf2 || exit 1
ssh -o BatchMode=yes "$SSH" "set -u
  [ -e $DEV ] || { echo 'radio not present at $DEV'; exit 3; }
  before=\$(ls /dev/disk/by-label/ 2>/dev/null)
  if command -v meshtastic >/dev/null 2>&1; then
    timeout 60 meshtastic --port $DEV --enter-dfu >/dev/null 2>&1 || $SUDO stty -F $DEV 1200
  else
    $SUDO stty -F $DEV 1200
  fi
  sleep 2
  for i in \$(seq 1 30); do
    lab=\$(ls /dev/disk/by-label/ 2>/dev/null | grep -vxF \"\$before\" | head -1)
    [ -n \"\$lab\" ] && break
    sleep 1
  done
  [ -n \"\${lab:-}\" ] || { echo 'no bootloader drive appeared'; exit 4; }
  echo \"bootloader drive: \$lab\"
  $SUDO mkdir -p /mnt/uf2 && $SUDO mount /dev/disk/by-label/\$lab /mnt/uf2 || exit 5
  $SUDO cat /mnt/uf2/INFO_UF2.TXT 2>/dev/null | head -3
  $SUDO cp /var/tmp/lyra-radio.uf2 /mnt/uf2/ && sync
  $SUDO umount /mnt/uf2 2>/dev/null
  rm -f /var/tmp/lyra-radio.uf2
  for i in \$(seq 1 40); do [ -e $DEV ] && break; sleep 1; done
  [ -e $DEV ] || { echo 'radio did not come back'; exit 6; }
  sleep 4
  echo '--- boot output:'
  $SUDO timeout 12 cat $DEV 2>/dev/null | tr -cd '[:print:]\n' | grep -iE 'version|Meshtastic|firmware|booted' | head -5"
