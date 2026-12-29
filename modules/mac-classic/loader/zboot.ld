/* SPDX-License-Identifier: Apache-2.0 */
/* ZBoot is position independent; link at 0 for readable listings. */
OUTPUT_FORMAT("elf32-m68k")
OUTPUT_ARCH(m68k)
ENTRY(_start)
SECTIONS
{
	. = 0;
	.text : { *(.text) *(.text.*) *(.rodata*) }
	.data : { *(.data*) }
	ASSERT(SIZEOF(.data) == 0, "ZBoot must not have a data section")
	/DISCARD/ : { *(.comment) *(.note*) *(.bss*) }
}
