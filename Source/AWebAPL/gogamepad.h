/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright 2026 amigazen project
 *
 * gogamepad.h - amigainput.library Gamepad host for AWebGo
 */

#ifndef GOGAMEPAD_H
#define GOGAMEPAD_H

#ifndef EXEC_TYPES_H
#include <exec/types.h>
#endif

/* Open amigainput, register GoGamepadFns.  FALSE → Gamepad IDL stays absent. */
BOOL GoGamepadInit(void);
void GoGamepadExit(void);

#endif /* GOGAMEPAD_H */
