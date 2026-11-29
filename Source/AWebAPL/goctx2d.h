/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright 2026 amigazen project
 *
 * goctx2d.h - expression.library Canvas 2D host for AWebGo
 */

#ifndef GOCTX2D_H
#define GOCTX2D_H

#ifndef EXEC_TYPES_H
#include <exec/types.h>
#endif

/* Open expression, register GoCtx2DFns with the Go engine. */
BOOL GoCtx2DInit(void);
void GoCtx2DExit(void);

#endif /* GOCTX2D_H */
