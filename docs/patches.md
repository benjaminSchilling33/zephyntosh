---
title: "Zephyr patches"
description: "The six m68k architecture patches for a real 68000 that west applies on top of the Zephyr m68k RFC tree: what each one changes, the findings behind them, test evidence and limits."
---

# Zephyr patches: m68k arch fixes for a real 68000

Zephyntosh builds on the unmerged Zephyr m68k RFC
([zephyr#114672, "RFC: Add initial m68k architecture support"](https://github.com/zephyrproject-rtos/zephyr/issues/114672)):
[dmvo/zephyr](https://github.com/dmvo/zephyr) at the tag
`m68k-rfc-tested-v5` (commit `6bb8496925523a306d422e2dfd4e25cba20e6a52`).
The RFC adds the m68k architecture, for the 68000 and the 68010, with a
QEMU board; its toolchain `m68k-zephyr-elf` comes from the companion work
on sdk-ng ([The m68k toolchain](requirements.md#the-m68k-toolchain)). That arch was developed
on QEMU, which is more forgiving than a real 68000. Six patches fix what a
real 68000 needs. The patch files are in
[`zephyr/patches/zephyr/`](https://github.com/benjaminSchilling33/zephyntosh/tree/main/zephyr/patches/zephyr),
and `west patch apply` commits them onto the `zephyr` checkout of the
workspace
([`zephyr/patches.yml`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/zephyr/patches.yml)).
The SoC stops the build on an unpatched tree.

**Status:** <span class="status-hw">real Mac</span> The patched tree runs on
the Macintosh Classic. <span class="status-emu">emulator</span> It runs in
Snow and passes the regression below on QEMU.

!!! warning "A plain `west update` drops the patches"

    Run `west update && west patch apply`, never `west update` alone
    ([The m68k arch patches](development.md#the-m68k-arch-patches)).

The series changes 42 files (1838 insertions, 24 deletions).
`scripts/checkpatch.pl` reports no errors and no warnings on any patch.

## Use

In the west workspace:

```shell
west patch apply
```

`west patch clean` resets the `zephyr` tree to the pinned commit.

To apply the patches by hand onto a checkout of `m68k-rfc-tested-v5`, run
the following in that checkout; `<repository>` is the path of this
repository:

```shell
git checkout -b mac68k-arch-fixes m68k-rfc-tested-v5
git am <repository>/zephyr/patches/zephyr/*.patch
```

Apply the patches in order. They are independent apart from context:
patches 3 and 6 both touch `z_m68k_isr_exit()`, and patch 4 follows patches
1 to 3 by context only.

## Patches

The following table lists the six patches. The sections below describe
each one.

| Patch | File | Subject |
|---|---|---|
| 1 | `0001-arch-m68k-decode-68000-group-0-and-68010-format-8-fa.patch` | decode the bus and address error frames |
| 2 | `0002-arch-m68k-add-bus-address-error-recovery-points.patch` | recovery points for bus and address errors |
| 3 | `0003-arch-m68k-make-the-level-7-autovector-NMI-routable.patch` | the level 7 interrupt can be connected |
| 4 | `0004-arch-m68k-keep-the-boot-stack-and-TLS-blocks-long-wo.patch` | no odd stack pointer |
| 5 | `0005-arch-m68k-build-68000-and-68010-code-with-mstrict-al.patch` | `-mstrict-align` for 68000 and 68010 code |
| 6 | `0006-arch-m68k-add-optional-interrupt-nesting-by-priority.patch` | optional interrupt nesting by priority |

### Patch 1: group 0 frames

On a 68000, bus and address errors (vectors 2 and 3) push a frame of 7
words, the group 0 frame. With `CONFIG_CPU_M68000` these vectors get their
own entry stub (`M68K_EXCEPTION_FRAME_GROUP0`). The stub moves the frame,
so C code still gets a normal `struct arch_esf`.
`arch_m68k_bus_fault_get()` decodes the group 0 frame of the 68000 and the
format 8 frame of the 68010. The fatal dump prints the access address, the
direction, whether it was an instruction or a data cycle, and the function
code.

### Patch 2: recovery points

`arch_m68k_fault_catch()` and `arch_m68k_fault_uncatch()` add recovery
points in the style of `setjmp()` (`CONFIG_M68K_FAULT_RECOVERY`, default
y). They nest and are kept per thread and per interrupt level. A fault
outside an armed point stays fatal. The intended use is the blind
pseudo-DMA of the NCR 5380, which ends in a bus error when the target is
slow ([SCSI and DaynaPORT](scsi-net.md#transfer-mode-on-the-real-mac)).

### Patch 3: level 7 interrupt

`M68K_IRQ_AUTOVECTOR(7)` can be connected with `IRQ_CONNECT()`, for example
for the programmer's switch of the SE. If nothing is connected, the weak
function `z_m68k_nmi_handler()` runs; its default prints "NMI" and raises
`K_ERR_SPURIOUS_IRQ`, so the default stays fatal. The arch never
reschedules on the return to code that ran at interrupt priority level 7,
which is code that holds `irq_lock()`.

### Patch 4: odd stack pointer

An odd stack pointer is an address error on a real 68000. The patch does
the following:

* `.rodata` ends aligned to 4 bytes. An `ALIGN()` between `.rodata` and
  `.tdata` is ignored when `.tdata` is empty, which was the cause of the
  bug.
* A linker `ASSERT` fails the link if the TLS block starts on an odd
  address.
* `reset.S` rounds the boot stack pointer down to a long word, and
  `arch_tls_stack_setup()` does the same for the TLS blocks and stacks of
  threads.
* TLS blocks are sized and initialised from the real linker layout
  (`__m68k_tdata_size`, `__m68k_tls_block_size`). The generic
  `z_tls_copy()` places `.tbss` wrongly when `.tbss` is more aligned than
  `.tdata`, and uses the load address of `.tdata` on XIP.

### Patch 5: strict alignment

`arch/m68k/CMakeLists.txt` passes `-mstrict-align` explicitly for
`CONFIG_CPU_M68000` and `CONFIG_CPU_M68010`, and the board documentation of
the QEMU board notes that QEMU traps neither misaligned accesses nor bus
errors. See [Alignment findings](#alignment-findings).

### Patch 6: interrupt nesting

With `CONFIG_M68K_IRQ_NESTING` (default n) an interrupt handler runs at the
priority level that the CPU set on acknowledge, so higher levels can
preempt it. All levels are masked for the reschedule decision and the
switch, and only the outermost handler reschedules. With and without the
option, the arch switches threads only when the interrupted status register
had priority level 0. Threads run only at level 0 or 7, so a level from 1
to 6 means that the interrupt hit the entry stub of another interrupt;
switching there would leave that interrupt unserved.

## The m68k arch

The following points are what a board or SoC needs to know about the arch.
They describe the RFC tree with the patches applied.

* **Code.** The arch is in `arch/m68k/` and
  `include/zephyr/arch/m68k/` of the Zephyr tree; the shared linker script
  is `include/zephyr/arch/m68k/linker.ld`. `CONFIG_CPU_M68000` and
  `CONFIG_CPU_M68010` select the CPU.
* **Vector table.** The 68000 has no vector base register, and the arch
  never writes one on the 68010. The table (`.m68k_vector_table`, 1 KiB)
  is linked at address 0: first in RAM for images that do not execute in
  place, first in flash for XIP. Entry 0 is the initial stack pointer and
  entry 1 is `__start`. Every other vector has a stub that pushes its
  vector number, because the 68000 frame has no vector word.
* **Exceptions.** Synchronous exceptions are fatal, except the trap that
  implements `ARCH_EXCEPT()`. They never reschedule.
* **Interrupts.** The interrupt number is the CPU vector number:
  autovector level N is interrupt 24 + N (`M68K_IRQ_AUTOVECTOR()`). The
  handler is found by indexing `_sw_isr_table` directly. First-level
  interrupts have no mask of their own; `irq_enable()` acts on a
  second-level controller, such as the VIA
  ([Design](design.md#interrupts)).
* **Modes.** Everything runs in supervisor mode on the supervisor stack.
  There is no user mode. `irq_lock()` raises the priority level to 7.
* **Idle.** The idle thread executes `STOP`.
* **Early hook.** `z_prep_c()` calls `soc_prep_hook()` before it clears
  the BSS; the SoC uses it ([Design](design.md#board-and-soc)).

## Findings behind patch 4

* The bug shows with `samples/hello_world` on
  `qemu_m68k/qemu_virt_m68k_m68000` and patches 1 to 3. `nm` gives
  `__tdata_start = 0x5607` (an empty `.tdata` right after an odd
  `.rodata`), `__tbss_start = 0x5608` and `__tls_size = 5`, so `reset.S`
  pushed through an odd stack pointer. QEMU does not trap this; Snow, like
  a real 68000, takes an address error.
* With the patch, `__tdata_start = 0x5618` and
  `__m68k_tls_block_size = 4`. `__start` disassembles to
  `suba.l #4,%sp; move.l %sp,%d0; andi.w #0xfffc,%d0; movea.l %d0,%sp`.
* A first attempt put `. = ALIGN(4)` between the sections. The linker
  assertion showed that this does not work for an empty `.tdata` ("m68k:
  TLS block starts on an odd address"), so the alignment went inside
  `.rodata`.
* `tests/arch/m68k/tls_align` fills stacks with `0xaa`. It checks the boot
  stack pointer and the boot TLS block from an `EARLY` `SYS_INIT`, and the
  TLS blocks of the ztest thread and of a new thread: alignment, `.tdata`
  values, a cleared `.tbss`, one copy per thread. With the TLS variables
  of this test the linker happens to lay the image out evenly, so the test
  checks the alignment rules and does not reproduce the original layout.
  That layout is covered by the linker assertion and by the `hello_world`
  result above.

## Alignment findings

A test file covered packed members, `memcpy()` with unknown alignment,
merging of byte stores and byte loads, copies of packed structures, small
`memset()` and `memcpy()` calls and helpers in the style of
`get_unaligned`. With `m68k-zephyr-elf` GCC 14.3.0:

* `-mstrict-align` is on by default for `-m68000` and `-m68010`
  (`gcc -Q --help=target`). At `-O2` and `-Os`, the three variants
  "default", `-mstrict-align` and `-mstrict-align -fno-store-merging`
  produce identical code for the test file.
* `-mno-strict-align` produces misaligned `move.l` and `move.w` in every
  case, for example `move.l %d0,%a0@(1)` for a packed member.
* For a whole image, `samples/subsys/shell/shell_module` disassembles
  identically with and without the new arch flag (25 359 lines).
  `-fno-store-merging` grows `.text` by 70 bytes (from 74 222 to 74 292).
  The stores that it stops merging go to locations known to be aligned,
  for example `movew #1280,%sp@(16); clrw %sp@(18)` in
  `z_m68k_fatal_error`. Store merging is therefore safe under strict
  alignment, and `-fno-store-merging` is not needed.
* The flags cannot fix C code that casts a `char *` to a `uint32_t *`,
  which is undefined behaviour. Such code still faults on a real 68000.
  Use `sys_get_be32()` or `UNALIGNED_GET()`.
* Consequence for the module: `soc/apple/mac68k/CMakeLists.txt` adds no
  alignment flags of its own.

## Tests

`tools/arch-twister.sh` runs the regression on QEMU 10.0.2 for both
`qemu_m68k/qemu_virt_m68k_m68000` and `qemu_m68k/qemu_virt_m68k_m68010`:

```shell
tools/arch-twister.sh <outdir> -T $ZEPHYR_BASE/tests/kernel/threads/tls
```

`<outdir>` is the directory for the twister output.

### Test evidence

The following table lists the recorded runs. The kernel scope is
`tests/arch/m68k` and, under `tests/kernel`, `common`, `threads`,
`fatal/exception`, `fatal/message_capture`, `interrupt`, `semaphore`,
`context`, `sleep` and `timer/timer_api`.

| Run | Scope | Result |
|---|---|---|
| unmodified `m68k-rfc-tested-v5` | the kernel scope | 59 of 59 suites, 1219 test cases passed |
| all six patches | the kernel scope and `kernel/threads/tls` | 75 of 75 suites, 1265 test cases passed, 77 skipped, none failed. Every suite and test case of the unmodified run still passes. The 16 new suites are the arch tests of the series. |
| all six patches, `CONFIG_M68K_IRQ_NESTING=y` | the kernel scope without `tests/arch/m68k` | 55 of 55 suites passed (1215 cases, 77 skipped) |
| nesting, `tests/arch/m68k` only | arch tests | 20 of 20 passed |
| after patch 4 | `tests/arch/m68k` and `kernel/threads/tls` | 18 of 18 passed |

The series adds or changes the following arch tests; all pass on both
CPUs:

* `arch.m68k.fatal.bus_error.*` and `arch.m68k.fatal.address_error.*`
  (patch 1): synthesised group 0 and format 8 frames, the decoded dump.
* `arch.m68k.fault_recovery` (patch 2): catch, nesting, register
  preservation; a fault outside an armed point stays fatal.
* `arch.m68k.nmi` and `arch.m68k.fatal.nmi` (patch 3): a connected handler
  runs at level 7 in interrupt context and reschedules from unlocked code
  but not from code under `irq_lock()`; the default handler is fatal.
* `arch.m68k.tls_align` (patch 4).
* `arch.m68k.irq_nesting` and `arch.m68k.irq_nesting.disabled` (patch 6):
  the priority level in a handler, the nesting count, a reschedule only on
  the outermost exit, no switch from level 3.

!!! note "QEMU does not fault"

    The 68000 and 68010 models of QEMU raise neither bus errors nor
    address errors for misaligned accesses. The fault tests therefore
    build the frame that the CPU would push and enter through the vector
    table.

## Limits

* The rules for the level 7 interrupt and for nesting assume that threads
  run only at priority level 0 or 7, which is what `arch_irq_lock()`,
  `arch_irq_unlock()` and thread start produce. If code lowers the mask to
  a level in between by hand, interrupts that hit it do not reschedule: a
  delayed preemption, not a crash.
* With `CONFIG_M68K_IRQ_NESTING`, handlers still run on the stack of the
  interrupted thread, so every thread stack needs room for one frame per
  level that can nest.
* `CONFIG_STACK_CANARIES_TLS_PREPEND` is rejected with a `BUILD_ASSERT` in
  `arch/m68k/core/thread.c`. The TLS layout symbols of the arch do not
  include the canary section.
* The problem of the generic `z_tls_copy()` and `z_tls_data_size()`
  (padding before `.tbss`) also affects other architectures. It is worked
  around in the m68k arch only, not fixed in
  `kernel/include/kernel_tls.h`.
* The module uses patches 1, 4 and 5. It connects no level 7 handler, has
  no user of the recovery points, and builds without interrupt nesting.
