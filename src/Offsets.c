/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Sizes and offsets of C structures that the assembly files need.
*
*	We don't link this file. The Makefile compiles it to assembly, and makes
*	offsets.h from the lines that start with "->".
*
*******************************************************************************/

#include "Picker.h"

#define Define(name, value)		asm volatile("\n->" #name " %c0" : : "i" (value))
#define Offset(type, field)		__builtin_offsetof(type, field)

void DefineOffsets(void)
{
	Define(kQDGlobalsSize, sizeof(QDGlobals));
#if kBuildFakeDriveMode
	Define(kPrimeHookOffset, Offset(PickerShared, primeHook));
#endif
#if kBuildReadHookMode
	Define(kReadHookOffset, Offset(PickerShared, readHook));
#endif
	Define(kStage1HeaderSize, sizeof(Stage1Header));
	Define(kResidentSizeOffset, Offset(Stage1Header, residentSize));
	Define(kDCtlStorage, Offset(DCtlEntry, dCtlStorage));
}
