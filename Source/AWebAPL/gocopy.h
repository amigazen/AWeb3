/**********************************************************************
 *
 * This file is part of the AWeb APL distribution (AWebGo branch)
 *
 * Copyright (C) 2026 amigazen project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the AWeb Public License as included in this
 * distribution.
 *
 **********************************************************************/

/* gocopy.h - Go HTML copy driver */

#ifndef AWEB_GOCOPY_H
#define AWEB_GOCOPY_H

#include "object.h"

extern BOOL Installgocopy(void);

/* Nested overflow:auto wheel.  copy is AOTP_COPY; mousex/y window coords;
 * dy is document-space scroll delta.  TRUE if a nested port scrolled. */
extern BOOL Gocopywheel(void *copy,long mousex,long mousey,long dy);

/* TRUE once both Go drivers installed; source.c uses this to choose Go. */
extern BOOL Godriversready(void);

/* Drop Go ttengine faces/rastports before CloseLibrary(ttengine). */
extern void Freegocopyfonts(void);

/* Drop CSS cache masters after Freeobject (see Cleanup in aweb.c). */
extern void GoCssCacheClear(void);

#endif
