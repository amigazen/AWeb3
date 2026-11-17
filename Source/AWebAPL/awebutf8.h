/**********************************************************************
 *
 * This file is part of the AWeb APL distribution
 *
 * Copyright (C) 2026 amigazen project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the AWeb Public License as included in this
 * distribution.
 *
 **********************************************************************/

/* awebutf8.h - Unified UTF-8 / Unicode → Amiga 8-bit Latin mapping.
 *
 * Amiga diskfont and bullet.library GlyphEngine use 8-bit glyph codes
 * matching ISO-8859-1 (and CP1252 punctuation in 0x80-0x9F). TTEngine
 * can consume UTF-8 directly; Bullet/diskfont Text() need this fold.
 *
 * Optional keymap.library MapANSI (NDK keymap autodocs) marks which
 * 8-bit codes the default keymap can generate; Latin Extended
 * approximations prefer keymap-supported bytes when available.
 */

#ifndef AWEB_UTF8_H
#define AWEB_UTF8_H

#ifndef EXEC_TYPES_H
#include <exec/types.h>
#endif

/* Keep U+00A0 as 0xA0 instead of ASCII space (preformatted text). */
#define AWEB_U8_PREFORMAT   ((ULONG)1)

/* Open keymap.library and cache MapANSI-supported 8-bit codes. */
BOOL InitAwebUtf8(void);
void FreeAwebUtf8(void);

/* TRUE if default keymap can generate (ch) via MapANSI (or unknown). */
BOOL AwebAmigaLatinSupported(UBYTE ch);

/* Decode one UTF-8 sequence or Latin-1 byte to a Unicode scalar.
 * *adv = source bytes consumed (1..4). Returns 0 on empty input. */
ULONG AwebUtf8NextCodepoint(UBYTE *s,ULONG remain,ULONG *adv);

/* HTML entity byte (ISO-8859-1 / CP1252) → Unicode scalar. */
ULONG AwebEntityByteToUnicode(USHORT n);

/* Encode Unicode BMP scalar as UTF-8; returns 1..3. */
int AwebUnicodeToUtf8(ULONG u,UBYTE *out);

/* Single Amiga glyph for Bullet / Text() (never multi-byte expansion). */
UBYTE AwebUnicodeToAmigaGlyph(ULONG cp);

/* Expand Unicode to 0..4 Amiga bytes (em dash → "--", etc.). 0 = skip. */
int AwebUnicodeToAmigaBytes(ULONG cp,UBYTE *out,int outmax,ULONG flags);

/* Next source bytes → one Amiga glyph code (UTF-8 aware). */
UBYTE AwebUtf8NextAmigaGlyph(UBYTE *s,ULONG remain,ULONG *adv);

/* Convert UTF-8/Latin-1 mix to Amiga 8-bit. Returns destination length. */
ULONG AwebUtf8ToAmigaLatin(UBYTE *src,ULONG srclen,UBYTE *dst,ULONG dstmax,
   ULONG flags);

#endif
