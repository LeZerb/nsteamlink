#!/usr/bin/env bash
# Installs and starts the IPK on a rooted TV over SSH (Homebrew Channel SSH
# server, user root). No ares tools and no Developer Mode session needed.
#
#   scripts/webos/deploy.sh --tv <tv-ip> [--key ~/.ssh/webos_tv] [--ipk FILE] [--no-launch]
#
# Defaults: --tv from $WEBOS_TV, --key from $WEBOS_TV_KEY or ~/.ssh/webos_tv,
# --ipk = newest build/webos/dist/*.ipk.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

TV="${WEBOS_TV:-}"
KEY="${WEBOS_TV_KEY:-$HOME/.ssh/webos_tv}"
IPK=""
LAUNCH=1
while [ $# -gt 0 ]; do
    case "$1" in
    --tv) TV="$2"; shift 2 ;;
    --key) KEY="$2"; shift 2 ;;
    --ipk) IPK="$2"; shift 2 ;;
    --no-launch) LAUNCH=0; shift ;;
    -h | --help) sed -n '2,9p' "$0"; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$TV" ] || { echo "error: TV address missing (--tv or WEBOS_TV)" >&2; exit 2; }
if [ -z "$IPK" ]; then
    IPK="$(ls -t "$ROOT"/build/webos/dist/*.ipk 2>/dev/null | head -n 1 || true)"
fi
[ -f "$IPK" ] || { echo "error: no IPK found; run scripts/webos/build.sh first" >&2; exit 1; }
# <id>_<version>_<arch>.ipk
APP_ID="$(basename "$IPK")"
APP_ID="${APP_ID%%_*}"

# accept-new: first contact with a new TV address works unattended; a changed
# key of a known address is still refused.
SSH_OPTS=(-o BatchMode=yes -o ConnectTimeout=10 -o StrictHostKeyChecking=accept-new)
[ -f "$KEY" ] && SSH_OPTS+=(-i "$KEY")
REMOTE_IPK=/tmp/nsteamlink-deploy.ipk

echo "== copying $(basename "$IPK") to root@$TV"
scp -q "${SSH_OPTS[@]}" "$IPK" "root@$TV:$REMOTE_IPK"

# One call to the TV's application manager. luna-send prints nothing (and may do
# nothing) without a terminal, hence -tt.
app_manager() { # method
    ssh -tt "${SSH_OPTS[@]}" "root@$TV" \
        "luna-send-pub -n 1 -w 10000 luna://com.webos.service.applicationmanager/$1 '{\"id\":\"$APP_ID\"}'" \
        </dev/null 2>/dev/null
}
app_manager closeByAppId >/dev/null || true

echo "== installing $APP_ID"
# Runs on the TV (busybox sh). The install call is a subscription: watch its
# output until the service reports the final state.
ssh "${SSH_OPTS[@]}" "root@$TV" sh -s -- "$REMOTE_IPK" <<'EOF'
set -u
IPK="$1"
LOG=/tmp/nsteamlink-deploy.log
luna-send-pub -i luna://com.webos.appInstallService/dev/install \
    "{\"id\":\"com.ares.defaultName\",\"ipkUrl\":\"$IPK\",\"subscribe\":true}" >"$LOG" 2>&1 &
PID=$!
STATE=timeout
i=0
while [ $i -lt 120 ]; do
    if grep -q '"installed"' "$LOG"; then STATE=ok; break; fi
    if grep -q -E '"failed"|"returnValue": *false|errorText' "$LOG"; then STATE=failed; break; fi
    kill -0 "$PID" 2>/dev/null || { sleep 1; grep -q '"installed"' "$LOG" && STATE=ok; break; }
    sleep 1
    i=$((i + 1))
done
kill "$PID" 2>/dev/null
rm -f "$IPK"
if [ "$STATE" != ok ]; then
    echo "install $STATE:" >&2
    cat "$LOG" >&2
    exit 1
fi
echo "installed"
EOF

if [ "$LAUNCH" = 1 ]; then
    OUT="$(app_manager launch || true)"
    echo "$OUT" | grep -q '"returnValue": *true' || { echo "launch request failed: $OUT" >&2; exit 1; }
    # The request succeeds even if the process dies right away: check it runs.
    # By path, because an app with another id has the same process name.
    sleep 3
    ssh "${SSH_OPTS[@]}" "root@$TV" sh -s -- "$APP_ID" <<'EOF'
for pid in $(pidof nsteamlink); do
    if tr '\0' ' ' <"/proc/$pid/cmdline" | grep -q -F "/$1/bin/nsteamlink"; then
        echo "launched (running)"
        exit 0
    fi
done
echo "launched, but nsteamlink is not running - recent system log:" >&2
{ journalctl -n 200 --no-pager 2>/dev/null || tail -n 200 /var/log/messages 2>/dev/null; } |
    grep -i -E "nsteamlink|jail|error while loading|symbol" | tail -n 30 >&2
exit 1
EOF
fi
