/* -*- tab-width: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*
 * Each stage is a single block of position-independent code (-mpcrel) that
 * can run anywhere in memory. It starts with the header, and contains code,
 * data and zeroed storage. Nothing needs relocation.
 */
OUTPUT_FORMAT("elf32-m68k")
ENTRY(Start)

SECTIONS
{
	. = BASE;
	.driver :
	{
		/* Stage 1 frees the rest of its block when it's done (Header1.S) */
		*(.header)
		*(.text.resident)
		. = ALIGN(2);
		ResidentEnd = .;

		*(.text .text.*)
		*(.rodata .rodata.*)
		*(.data .data.*)
		. = ALIGN(2);
	}
	/* The Makefile leaves this out of the binary of stage 2 */
	.bss :
	{
		*(.bss .bss.*)
		*(COMMON)
		. = ALIGN(2);
		End = .;
	}
	/DISCARD/ :
	{
		*(.comment)
		*(.note*)
		*(.eh_frame*)
	}
}
