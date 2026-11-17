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

/* awebutf8.c - Shared UTF-8 / Unicode → Amiga Latin for TTEngine fallbacks,
 * bullet.library, and diskfont Text(). Keymap MapANSI marks typeable codes. */

#include "aweb.h"
#include "awebutf8.h"
#include <exec/libraries.h>
#include <devices/keymap.h>
#include <proto/exec.h>
#include <proto/keymap.h>
#include <string.h>

struct Library *KeymapBase=NULL;

static BOOL utf8_inited=FALSE;
static UBYTE km_supported[256];

/* Latin Extended-A/B → nearest ASCII / Latin-1 base (from parse.c). */
static const UBYTE latin_ext_a_c4[]=
   "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiiiJjKkkLlLlLlL";
static const UBYTE latin_ext_a_c5[]=
   "lLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
static const UBYTE latin_ext_b_c6[]=
   "bBBbbbCCcDDDddEaEFfGGhIIKkllWNnOCoOoPpRS2EEetTttUuUVYyZzEEee255?w";
static const UBYTE latin_ext_b_c7[]=
   "||||DDdLLlNNnAaIiOoUuUuUuUuUueAaAaAaGgGgKkOoOoEejDDdGgHWNnAaAaOo";

/* CP1252 0x80-0x9F → Unicode (entity expansion into UTF-8 docs). */
static const ULONG cp1252_to_unicode[32]=
{  0x20ACUL,0x0020UL,0x201AUL,0x0192UL,0x201EUL,0x2026UL,0x2020UL,0x2021UL,
   0x02C6UL,0x2030UL,0x0160UL,0x2039UL,0x0152UL,0x0020UL,0x017DUL,0x0020UL,
   0x0020UL,0x2018UL,0x2019UL,0x201CUL,0x201DUL,0x2022UL,0x2013UL,0x2014UL,
   0x02DCUL,0x2122UL,0x0161UL,0x203AUL,0x0153UL,0x0020UL,0x017EUL,0x0178UL
};

static UBYTE PreferKeymap(UBYTE primary,UBYTE fallback)
{  if(primary && km_supported[primary]) return primary;
   if(fallback && km_supported[fallback]) return fallback;
   if(primary) return primary;
   return fallback;
}

static void BuildKeymapSupport(void)
{  ULONG i;
   UBYTE ch;
   UBYTE rbuf[8];
   LONG actual;
   struct KeyMap *km;
   memset(km_supported,0,sizeof(km_supported));
   /* ASCII always allowed for Text()/Bullet even if MapANSI is picky. */
   for(i=0;i<128UL;i++) km_supported[i]=1;
   if(!KeymapBase) return;
   km=AskKeyMapDefault();
   for(i=128UL;i<256UL;i++)
   {  ch=(UBYTE)i;
      actual=MapANSI((STRPTR)&ch,1L,(STRPTR)rbuf,3L,km);
      if(actual>0) km_supported[i]=1;
   }
}

BOOL InitAwebUtf8(void)
{  if(utf8_inited) return TRUE;
   KeymapBase=OpenLibrary("keymap.library",0);
   BuildKeymapSupport();
   utf8_inited=TRUE;
   return TRUE;
}

void FreeAwebUtf8(void)
{  if(KeymapBase)
   {  CloseLibrary(KeymapBase);
      KeymapBase=NULL;
   }
   memset(km_supported,0,sizeof(km_supported));
   utf8_inited=FALSE;
}

BOOL AwebAmigaLatinSupported(UBYTE ch)
{  if(!utf8_inited) InitAwebUtf8();
   return (BOOL)km_supported[ch];
}

ULONG AwebEntityByteToUnicode(USHORT n)
{  if(n<128) return (ULONG)n;
   if(n<160) return cp1252_to_unicode[n-128];
   return (ULONG)n;
}

int AwebUnicodeToUtf8(ULONG u,UBYTE *out)
{  if(!out) return 0;
   if(u<=0x7FUL)
   {  out[0]=(UBYTE)u;
      return 1;
   }
   if(u<=0x7FFUL)
   {  out[0]=(UBYTE)(0xC0|(u>>6));
      out[1]=(UBYTE)(0x80|(u&0x3F));
      return 2;
   }
   out[0]=(UBYTE)(0xE0|(u>>12));
   out[1]=(UBYTE)(0x80|((u>>6)&0x3F));
   out[2]=(UBYTE)(0x80|(u&0x3F));
   return 3;
}

ULONG AwebUtf8NextCodepoint(UBYTE *s,ULONG remain,ULONG *adv)
{  UBYTE b0;
   ULONG cp;
   if(adv) *adv=0UL;
   if(!s || remain==0UL) return 0UL;
   b0=s[0];
   if(b0<0x80U)
   {  if(adv) *adv=1UL;
      return (ULONG)b0;
   }
   if((b0&0xE0U)==0xC0U && b0>=0xC2U && remain>=2UL && (s[1]&0xC0U)==0x80U)
   {  cp=(((ULONG)(b0&0x1FU))<<6)|((ULONG)(s[1]&0x3FU));
      if(adv) *adv=2UL;
      return cp;
   }
   if((b0&0xF0U)==0xE0U && remain>=3UL
   && (s[1]&0xC0U)==0x80U && (s[2]&0xC0U)==0x80U)
   {  cp=(((ULONG)(b0&0x0FU))<<12)
         |(((ULONG)(s[1]&0x3FU))<<6)
         |((ULONG)(s[2]&0x3FU));
      if(adv) *adv=3UL;
      return cp;
   }
   if((b0&0xF8U)==0xF0U && remain>=4UL
   && (s[1]&0xC0U)==0x80U && (s[2]&0xC0U)==0x80U && (s[3]&0xC0U)==0x80U)
   {  cp=(((ULONG)(b0&0x07U))<<18)
         |(((ULONG)(s[1]&0x3FU))<<12)
         |(((ULONG)(s[2]&0x3FU))<<6)
         |((ULONG)(s[3]&0x3FU));
      if(adv) *adv=4UL;
      return cp;
   }
   /* Isolated high byte: treat as Latin-1 / Amiga 8-bit. */
   if(adv) *adv=1UL;
   return (ULONG)b0;
}

static UBYTE ExtLatinIndex(ULONG cp,const UBYTE *table,ULONG basesc,ULONG n)
{  ULONG idx;
   if(cp<basesc || cp>=basesc+n) return 0;
   idx=cp-basesc;
   if(idx>=n) return 0;
   return table[idx];
}

UBYTE AwebUnicodeToAmigaGlyph(ULONG cp)
{  UBYTE g;
   if(!utf8_inited) InitAwebUtf8();
   if(cp==0UL) return 0;
   if(cp==0x00ADUL) return 0; /* soft hyphen */
   if(cp<=0xFFUL)
   {  /* Pass through ISO-8859-1 / already-folded Amiga bytes. */
      return (UBYTE)cp;
   }
   /* General punctuation → single glyph for Bullet/Text. */
   if(cp==0x2013UL || cp==0x2014UL) return (UBYTE)'-';
   if(cp==0x2018UL || cp==0x2019UL || cp==0x201AUL) return (UBYTE)'\'';
   if(cp==0x201CUL || cp==0x201DUL || cp==0x201EUL) return (UBYTE)'"';
   if(cp==0x2022UL) return PreferKeymap(0xB7,(UBYTE)'.');
   if(cp==0x2026UL) return (UBYTE)'.';
   if(cp==0x2039UL) return (UBYTE)'<';
   if(cp==0x203AUL) return (UBYTE)'>';
   if(cp==0x2122UL) return PreferKeymap(0,(UBYTE)'*'); /* TM → * for glyph */
   if(cp==0x20ACUL) return PreferKeymap(0xA4,(UBYTE)'E'); /* euro ≈ curren */
   /* Latin Extended-A U+0100-017F */
   if(cp>=0x0100UL && cp<=0x017FUL)
   {  if(cp<=0x013FUL)
         g=ExtLatinIndex(cp,latin_ext_a_c4,0x0100UL,64UL);
      else
         g=ExtLatinIndex(cp,latin_ext_a_c5,0x0140UL,64UL);
      if(g) return PreferKeymap(g,(UBYTE)(g&0x7FU?g:'?'));
   }
   /* Latin Extended-B U+0180-024F (tables cover C6/C7 range used by parse). */
   if(cp>=0x0180UL && cp<=0x01BFUL)
   {  g=ExtLatinIndex(cp,latin_ext_b_c6,0x0180UL,64UL);
      if(g) return PreferKeymap(g,(UBYTE)'?');
   }
   if(cp>=0x01C0UL && cp<=0x01FFUL)
   {  g=ExtLatinIndex(cp,latin_ext_b_c7,0x01C0UL,64UL);
      if(g) return PreferKeymap(g,(UBYTE)'?');
   }
   /* Common Latin letters with diacritics beyond tables. */
   if(cp==0x014CUL || cp==0x014DUL) return PreferKeymap((UBYTE)'o',(UBYTE)'o');
   if(cp==0x0160UL) return PreferKeymap((UBYTE)'S',(UBYTE)'S');
   if(cp==0x0161UL) return PreferKeymap((UBYTE)'s',(UBYTE)'s');
   if(cp==0x0178UL) return PreferKeymap((UBYTE)'Y',(UBYTE)'Y');
   if(cp==0x017DUL) return PreferKeymap((UBYTE)'Z',(UBYTE)'Z');
   if(cp==0x017EUL) return PreferKeymap((UBYTE)'z',(UBYTE)'z');
   if(cp==0x0152UL) return PreferKeymap((UBYTE)'O',(UBYTE)'O');
   if(cp==0x0153UL) return PreferKeymap((UBYTE)'o',(UBYTE)'o');
   return PreferKeymap(0xB7,(UBYTE)'.');
}

int AwebUnicodeToAmigaBytes(ULONG cp,UBYTE *out,int outmax,ULONG flags)
{  UBYTE g;
   if(!out || outmax<1) return 0;
   if(cp==0x00ADUL) return 0; /* soft hyphen */
   if(cp==0x00A0UL)
   {  out[0]=(flags&AWEB_U8_PREFORMAT)?(UBYTE)0xA0:(UBYTE)' ';
      return 1;
   }
   if(cp==0x2014UL && outmax>=2)
   {  out[0]=(UBYTE)'-';
      out[1]=(UBYTE)'-';
      return 2;
   }
   if(cp==0x2026UL && outmax>=3)
   {  out[0]=(UBYTE)'.';
      out[1]=(UBYTE)'.';
      out[2]=(UBYTE)'.';
      return 3;
   }
   if(cp==0x2122UL && outmax>=2)
   {  out[0]=(UBYTE)'T';
      out[1]=(UBYTE)'M';
      return 2;
   }
   g=AwebUnicodeToAmigaGlyph(cp);
   if(!g && cp!=0UL) return 0;
   out[0]=g;
   return 1;
}

UBYTE AwebUtf8NextAmigaGlyph(UBYTE *s,ULONG remain,ULONG *adv)
{  ULONG cp;
   cp=AwebUtf8NextCodepoint(s,remain,adv);
   if(!cp && (!adv || *adv==0UL)) return 0;
   return AwebUnicodeToAmigaGlyph(cp);
}

ULONG AwebUtf8ToAmigaLatin(UBYTE *src,ULONG srclen,UBYTE *dst,ULONG dstmax,
   ULONG flags)
{  ULONG i,o,adv;
   ULONG cp;
   int n;
   UBYTE tmp[4];
   if(!src || !dst || dstmax==0UL) return 0UL;
   o=0UL;
   for(i=0UL;i<srclen;)
   {  cp=AwebUtf8NextCodepoint(src+i,srclen-i,&adv);
      if(adv==0UL) break;
      i+=adv;
      n=AwebUnicodeToAmigaBytes(cp,tmp,4,flags);
      if(n<=0) continue;
      if(o+(ULONG)n>=dstmax) break;
      memcpy(dst+o,tmp,(size_t)n);
      o+=(ULONG)n;
   }
   if(o<dstmax) dst[o]='\0';
   else if(dstmax) dst[dstmax-1]='\0';
   return o;
}
