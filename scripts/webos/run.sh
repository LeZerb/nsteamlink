#!/usr/bin/env bash
# Runs the installed app on the TV over SSH and shows its log lines; stop with
# Ctrl+C. Extra NAME=value arguments are passed to the app as environment.
#
#   scripts/webos/run.sh --tv <tv-ip> NSL_WEBOS_VIDEO_STATS=1
#   scripts/webos/run.sh NSL_WEBOS_MAX_RENDER_BUFFER=0      (TV from $WEBOS_TV)
#
# --all shows every line instead of only "[nsteamlink]" ones.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

TV="${WEBOS_TV:-}"
KEY="${WEBOS_TV_KEY:-$HOME/.ssh/webos_tv}"
APP_ID="${WEBOS_APP_ID:-$(cat "$ROOT/packaging/webos/app-id")}"
FILTER='\[nsteamlink\]'
VARS=()
while [ $# -gt 0 ]; do
    case "$1" in
    --tv) TV="$2"; shift 2 ;;
    --key) KEY="$2"; shift 2 ;;
    --all) FILTER=''; shift ;;
    -h | --help) sed -n '2,9p' "$0"; exit 0 ;;
    *=*)
        [[ "$1" =~ ^[A-Za-z_][A-Za-z0-9_]*=[A-Za-z0-9_./:-]*$ ]] ||
            { echo "error: unsupported argument: $1" >&2; exit 2; }
        VARS+=("$1"); shift ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$TV" ] || { echo "error: TV address missing (--tv or WEBOS_TV)" >&2; exit 2; }

# accept-new: first contact with a new TV address works unattended; a changed
# key of a known address is still refused.
SSH_OPTS=(-o BatchMode=yes -o ConnectTimeout=10 -o StrictHostKeyChecking=accept-new)
[ -f "$KEY" ] && SSH_OPTS+=(-i "$KEY")

# A second instance would compete for the hardware decoder.
ssh "${SSH_OPTS[@]}" "root@$TV" "pkill -x nsteamlink; true"
echo "== starting $APP_ID on $TV${VARS[*]:+ ${VARS[*]}} (Ctrl+C to stop)"
ssh -t "${SSH_OPTS[@]}" "root@$TV" \
    "mkdir -p /tmp/xdg && cd /media/developer/apps/usr/palm/applications/$APP_ID &&
     exec env XDG_RUNTIME_DIR=/tmp/xdg APPID=$APP_ID ${VARS[*]:-} ./bin/nsteamlink 2>&1" |
    grep --line-buffered -E "${FILTER:-.}"
