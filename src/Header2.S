/* -*- tab-width: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Header of stage 2. Stage 1 finds the entry points (Picker.c) through it.
*	Keep it in sync with Stage2Header in Picker.h.
*
*******************************************************************************/

#include "Picker.h"

	.section .header,"ax"

	.globl	Start
Start:
	.ascii	"BPK2"					/* kStage2Sig */
	.long	End - Start				/* Size in memory, for mkpicker.py */
	.long	StartPicker - Start
#if kHasDeferredMenu
	.long	StartDeferredMenu - Start
#else
	.long	0
#endif
