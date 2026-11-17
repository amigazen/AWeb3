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

/* gosource.h - Go HTML source driver */

#ifndef AWEB_GOSOURCE_H
#define AWEB_GOSOURCE_H

#include "object.h"

/* Same numeric ids as AODOC_Srcupdate / AODOC_Reload so Anotifyset from
 * the source reaches the Go copy driver through copy.c's SET forward. */
#define AOGO_Srcupdate   (AOBJ_DUMMYTAG(AOTP_DOCUMENT)+101)
#define AOGO_Reload      (AOBJ_DUMMYTAG(AOTP_DOCUMENT)+102)

extern BOOL Installgosource(void);

/* Read the buffered HTML from an AOTP_GOSOURCE driver. */
extern UBYTE *Gosourcebuffer(void *driver,long *length);

/* TRUE once AOURL_Eof reached the Gosource (document body finished). */
extern BOOL Gosourceeof(void *driver);

#endif
