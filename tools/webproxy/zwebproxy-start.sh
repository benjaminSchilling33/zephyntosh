#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Start zwebproxy (the text web proxy for `zweb` on the Mac) if it is not
# already running - for WSL without systemd, safe to call repeatedly (e.g.
# from ~/.profile), like ~/macterm/macterm-start.sh.
#
#   tools/webproxy/zwebproxy-start.sh            start (port 8023)
#   tools/webproxy/zwebproxy-start.sh --install  copy zwebproxy.py and this script
#                                                to ~/zwebproxy, then start from there
#   ZWEB_PORT=8024 ... / ZWEB_ARGS="--allow-dest 192.168.1.0/24" ...
#
# Logs: ~/zwebproxy/zwebproxy.log (server), ~/zwebproxy/requests.log (one line
# per request). Deliberately avoids `ss`/`ip`, which can hang on this host.
here="$(cd "$(dirname "$0")" && pwd)"
dir="${ZWEB_DIR:-$HOME/zwebproxy}"
port="${ZWEB_PORT:-8023}"
mkdir -p "$dir" || exit 1
if [ "$1" = "--install" ]; then
	cp "$here/zwebproxy.py" "$here/zwebproxy-start.sh" "$dir/" || exit 1
	chmod +x "$dir/zwebproxy.py" "$dir/zwebproxy-start.sh"
	if pgrep -f "zwebproxy.py --port $port " >/dev/null 2>&1; then
		pkill -f "zwebproxy.py --port $port " && sleep 1
	fi
	exec "$dir/zwebproxy-start.sh"
fi
if pgrep -f "zwebproxy.py --port $port " >/dev/null 2>&1; then
	exit 0
fi
cd "$dir" || exit 1
# setsid: survive the shell (and its process group) that started it
setsid nohup python3 "$here/zwebproxy.py" --port "$port" --log "$dir/requests.log" ${ZWEB_ARGS:-} \
	>> "$dir/zwebproxy.log" 2>&1 < /dev/null &
echo "zwebproxy started on port $port (log: $dir/zwebproxy.log)"
