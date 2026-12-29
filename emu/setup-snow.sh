#!/usr/bin/env bash
# Fetch Snow at the pinned commit and build snow-headless into emu/bin/.
#
#   emu/setup-snow.sh            # clone (if needed) + cargo build --release
#
# Needs git, a Rust toolchain via rustup (rust-toolchain.toml pins 1.95.0),
# and network access for the first clone and the crates. A clean build takes
# about 14 minutes. Snow is MIT licensed, (c) Thomas W.
set -euo pipefail
EMU="$(cd "$(dirname "$0")" && pwd)"
SNOW_URL="${SNOW_URL:-https://github.com/twvd/snow}"
SNOW_REV="${SNOW_REV:-ff87e57}"   # master 2026-12-27, after v1.6.0

if [[ ! -d "$EMU/src/snow/.git" ]]; then
  mkdir -p "$EMU/src"
  git clone "$SNOW_URL" "$EMU/src/snow"
fi
git -C "$EMU/src/snow" checkout --detach "$SNOW_REV"
(cd "$EMU/snow-headless" && cargo build --release)
mkdir -p "$EMU/bin"
cp "$EMU/snow-headless/target/release/snow-headless" "$EMU/bin/"
echo "built $EMU/bin/snow-headless"
