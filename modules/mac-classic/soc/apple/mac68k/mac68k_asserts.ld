/* SPDX-License-Identifier: Apache-2.0 */
/* The 68000 always fetches exception vectors from address 0. */
ASSERT(__m68k_vector_table_start == 0, "mac68k: vector table must be linked at 0")
ASSERT(_image_ram_end <= 0x3F0000, "mac68k: image overlaps reserved high memory (0x3F0000+)")
