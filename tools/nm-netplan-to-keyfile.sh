#!/bin/sh
# Move the WiFi connection out of netplan into a native NetworkManager keyfile.
#
# Why: Raspberry Pi OS's NetworkManager (built with netplan support) runs a netplan
# "split/dedup" pass at every start while any netplan-generated connection exists.
# Each pass runs `netplan generate` + `systemctl daemon-reload`; three of those added
# ~1-2 minutes to boot on a Pi 1 B+. With no netplan connections the pass is skipped.
#
# Safe to run over WiFi: run it detached (systemd-run). If WiFi is not connected
# again within ROLLBACK_AFTER seconds, the netplan file is restored automatically.
set -u
ROLLBACK_AFTER=120
BACKUP=/root/netplan-backup
log() { echo "NMFIX: $*"; }

yaml=$(ls /etc/netplan/90-NM-*.yaml 2>/dev/null | head -1)
[ -n "$yaml" ] || { log "no NM netplan yaml found - nothing to do"; exit 0; }
uuid=$(basename "$yaml" .yaml | sed 's/^90-NM-//')
gen=$(grep -l "^uuid=$uuid" /run/NetworkManager/system-connections/*.nmconnection 2>/dev/null | head -1)
[ -n "$gen" ] || { log "no generated keyfile for $uuid in /run - aborting"; exit 1; }
old_id=$(sed -n 's/^id=//p' "$gen")
new_id=${old_id#netplan-wlan0-}
dest="/etc/NetworkManager/system-connections/$new_id.nmconnection"
log "uuid=$uuid id '$old_id' -> '$new_id'"

systemctl stop pi-camera-stream   # keep systemd reloads short (watchdog)

mkdir -p "$BACKUP" && chmod 700 "$BACKUP"
cp -p "$yaml" "$BACKUP/"
install -m 600 -o root -g root "$gen" "$dest"
sed -i "s/^id=.*/id=$new_id/" "$dest"
rm -f "$yaml" "$gen"
log "keyfile written to $dest; netplan yaml backed up to $BACKUP/"

t0=$(date +%s)
systemctl restart NetworkManager
log "NetworkManager restart took $(( $(date +%s) - t0 ))s"

ok=0
while [ $(( $(date +%s) - t0 )) -lt $ROLLBACK_AFTER ]; do
  if nmcli -t -f DEVICE,STATE device 2>/dev/null | grep -q '^wlan0:connected$'; then ok=1; break; fi
  sleep 3
done

if [ $ok = 1 ]; then
  log "WiFi connected after $(( $(date +%s) - t0 ))s using '$new_id'"
  nmcli -t -f NAME,UUID,FILENAME connection show --active | grep wlan0 -i || nmcli -t -f NAME,FILENAME connection show --active
else
  log "WiFi NOT connected after ${ROLLBACK_AFTER}s - rolling back"
  rm -f "$dest"
  cp -p "$BACKUP/$(basename "$yaml")" "$yaml"
  systemctl restart NetworkManager
  log "rollback done"
fi
systemctl start pi-camera-stream
log "DONE ok=$ok"
