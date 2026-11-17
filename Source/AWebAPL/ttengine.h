/**********************************************************************
 * 
 * This file is part of the AWeb APL distribution
 *
 * Copyright (C) 2025 amigazen project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the AWeb Public License as included in this
 * distribution.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * AWeb Public License for more details.
 *
 **********************************************************************/

/* ttengine.h - Optional ttengine.library support for font rendering */

#ifndef AWEB_TTENGINE
#define AWEB_TTENGINE

#include "aweb.h"

/* IANA MIBenum 106; same value as ttengine TT_Encoding_UTF8 (see SDK libraries/ttengine.h). */
#define AWEB_TT_ENCODING_UTF8 ((ULONG)106)
#include <graphics/text.h>
#include <graphics/rastport.h>

/* Initialize ttengine.library support (returns TRUE if available) */
BOOL InitTTEngine(void);

/* Cleanup ttengine.library support */
void FreeTTEngine(void);

/* Optional: run before CloseLibrary(ttengine) — e.g. Go face-cache teardown. */
void TTEngineSetPreClose(void (*fn)(void));

/* Check if ttengine is available */
BOOL TTEngineAvailable(void);

/* Convert TextFont to ttengine font handle */
APTR TTEngineOpenFont(struct TextFont *font);

/* Open by NULL-terminated TT family table (Go / direct face lists). */
APTR TTEngineOpenFamily(STRPTR *families,LONG size,LONG weight,LONG style);

/* Close ttengine font handle */
void TTEngineCloseFont(APTR ttfont);

/* Soft-style bits for TTEngineBindFont (match ttengine TT_SoftStyle_*). */
#define AWEB_TT_SOFT_NONE         0x0000
#define AWEB_TT_SOFT_UNDERLINED   0x0001
#define AWEB_TT_SOFT_OVERSTRIKED  0x0004

/* Bind an opened TT face to (rp); encoding e.g. AWEB_TT_ENCODING_UTF8. */
BOOL TTEngineBindFont(struct RastPort *rp,APTR ttfont,struct Window *win,
   ULONG encoding,ULONG softstyle);

/* Ascender of the TT face currently bound to (rp), or 0. */
ULONG TTEngineGetAscender(struct RastPort *rp);

/* Set font on rastport (uses ttengine if available, else standard SetFont) */
/* If fontface is provided (CSS font-family string), it will be used directly with ttengine */
/* Otherwise, font name will be mapped from TextFont name */
/* style is the text element's style flags (FSF_BOLD, FSF_ITALIC) for bold/italic detection */
void TTEngineSetFont(struct RastPort *rp, struct TextFont *font, UBYTE *fontface, USHORT style);

/* IANA-style encoding for ttengine on (rp), e.g. TT_Encoding_UTF8 or TT_Encoding_Default.
 * Only applies when a ttengine font is already active on the RastPort. */
void TTEngineSetRastPortTextEncoding(struct RastPort *rp,ULONG encoding);

/* Text rendering wrapper (uses ttengine if available) */
void TTEngineText(struct RastPort *rp, UBYTE *string, ULONG count);

/* Extra horizontal pixels beyond ttengine advance (bold faux ink + italic overhang). */
ULONG TTEngineBoldInkPad(struct RastPort *rp);

/* Vertical line box for HTML layout: max(tf_YSize, TT_FontMaxTop+MaxBottom) when ttengine active. */
ULONG TTEngineLineBoxHeight(struct RastPort *rp, struct TextFont *tf);

/* Text length wrapper (uses ttengine if available) */
ULONG TTEngineTextLength(struct RastPort *rp, UBYTE *string, ULONG count);

/* Text extent wrapper (uses ttengine if available) */
void TTEngineTextExtent(struct RastPort *rp, UBYTE *string, WORD count, struct TextExtent *te);

/* Text fit wrapper (uses ttengine if available) */
ULONG TTEngineTextFit(struct RastPort *rp, UBYTE *string, UWORD count, struct TextExtent *te,
   struct TextExtent *tec, WORD dir, UWORD cwidth, UWORD cheight);

/* Check if ttengine font is currently active on a rastport */
BOOL IsTTEngineFontActive(struct RastPort *rp);

/* Drop ttengine overlay on (rp) so graphics Text()/TextFit() use the TextFont from SetFont.
 * Call before SetFont when switching an UTF-8 run from TTF metrics back to 7-bit ASCII. */
void TTEngineClearRastPort(struct RastPort *rp);

/* Apply SoftStyle for diskfont/Bullet; no-op when a ttengine face is active on (rp). */
void TTEngineApplySoftStyle(struct RastPort *rp,USHORT style);

/* Enable built-in JKFF mixed Shift_JIS rendering (no system patches). */
void SetJkffEnable(BOOL on);

#endif
