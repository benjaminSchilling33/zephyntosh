#!/bin/sh
# Start the macterm bridge if it is not already listening (for WSL without systemd).
# Usage: ~/macterm/macterm-start.sh      (safe to call repeatedly, e.g. from ~/.profile)
if ss -ltn 2>/dev/null | grep -q ':2323 '; then
    exit 0
fi
export PATH="$HOME/.opencode/bin:$PATH"
cd "$HOME" || exit 1
nohup python3 "$HOME/macterm/macterm.py" --dir "$HOME" --port 2323 \
    >> "$HOME/macterm/macterm.log" 2>&1 < /dev/null &
echo "macterm started (log: ~/macterm/macterm.log)"
