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

/* qjsdebug.h - QuickJS front-end for the AWeb JavaScript debugger UI */

#ifndef QJSDEBUG_H
#define QJSDEBUG_H

struct Awindow;

/* Sync Control / Debug JavaScript menu into the QuickJS realm hook. */
void Qjsdebug_sync(struct Awindow *win);

#endif /* QJSDEBUG_H */
