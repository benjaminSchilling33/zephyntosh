#!/bin/bash
# m68k arch regression (QEMU 68000 + 68010) on a zephyr tree with the
# patches from zephyr/patches.yml applied.
#   tools/arch-twister.sh <outdir> [extra twister args]
# Needs tools/env.sh (ZEPHYR_BASE, ZEPHYR_SDK_INSTALL_DIR).
set -e
: "${ZEPHYR_BASE:?source tools/env.sh first}"
OUT=$1; shift
T=$ZEPHYR_BASE/tests
exec python3 "$ZEPHYR_BASE/scripts/twister" \
  -p qemu_m68k/qemu_virt_m68k_m68000 -p qemu_m68k/qemu_virt_m68k_m68010 \
  -T $T/arch/m68k -T $T/kernel/common -T $T/kernel/threads \
  -T $T/kernel/fatal/exception -T $T/kernel/fatal/message_capture \
  -T $T/kernel/interrupt -T $T/kernel/semaphore -T $T/kernel/context \
  -T $T/kernel/sleep -T $T/kernel/timer/timer_api \
  -j 6 --outdir "$OUT" --inline-logs "$@"
