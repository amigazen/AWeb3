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

/* gocopy.c - lays out and paints HTML through the Go document engine.
 *
 * Backgrounds and borders are drawn with graphics RectFill + ObtainBestPen
 * (shared screen palette — no private WritePixelArray8 chunky blit).
 * Glyph runs use ttengine.library with UTF-8 encoding when available.
 */

#include "aweb.h"
#include "copydriver.h"
#include "source.h"
#include "sourcedriver.h"
#include "frame.h"
#include "window.h"
#include "application.h"
#include "gosource.h"
#include "gocopy.h"
#include "ttengine.h"
#include "awebutf8.h"
#include "url.h"
#include "copy.h"
#include "element.h"
#include "link.h"
#include "form.h"
#include "field.h"
#include "input.h"
#include "button.h"
#include "checkbox.h"
#include "radio.h"
#include "select.h"
#include "textarea.h"
#include "timer.h"
#include "imgprivate.h"
#include "copydriver.h"
#include "winhis.h"
#include "anubis.h"
#include "copyprivate.h"

#include "/Go/goapi.h"
#include "/Go/go_ctx2d.h"
#include "qjsdebug.h"

/* JS timer UPDATE remap — distinguish from CSS hold timer's AOTIM_Ready. */
#define AOGO_Jstimerready  (AOBJ_DUMMYTAG(AOTP_GOCOPY)+1)
#define AOGO_Csstimerready (AOBJ_DUMMYTAG(AOTP_GOCOPY)+2)
static ULONG mapjstimer[]={ AOTIM_Ready,AOGO_Jstimerready,TAG_END };
static ULONG mapcsstimer[]={ AOTIM_Ready,AOGO_Csstimerready,TAG_END };
/* NetSurf quickjs_amiga: min 10ms so a 0 timeout cannot spin the scheduler.
 * Acid3 uses 10ms between tests; 50ms keeps the UI responsive on 68k. */
#define GO_JS_TIMER_MICRO  50000L

#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/diskfont.h>
#include <proto/utility.h>
#include <graphics/view.h>
#include <graphics/text.h>
#include <diskfont/diskfont.h>
#include <string.h>
#include <stdlib.h>

#define GO_IMG_MAX   64
/* Cap CSS background-image COPYs so Vector-style icon sheets cannot crowd
 * out content <img> slots or decode-storm the Amiga into an emulator kill. */
#define GO_BGIMG_MAX 12
#define GO_CSS_MAX   16
#define GO_SCRIPT_MAX 16
#define GO_LINK_MAX  128
#define GO_FORM_MAX  16
#define GO_FIELD_MAX 64

/* Paint/scroll timing for HTTPDEBUG (AwebLog facility "paint").
 * Stamp sec+mic separately — Amiga epoch seconds * 1000 overflows ULONG. */
static void
GoProfStamp(ULONG *sec, ULONG *mic)
{
   CurrentTime(sec, mic);
}

static ULONG
GoProfElapsedMs(ULONG s0, ULONG m0)
{
   ULONG s1;
   ULONG m1;
   ULONG ds;
   ULONG dm;

   CurrentTime(&s1, &m1);
   if (s1 < s0 || (s1 == s0 && m1 < m0))
      return 0;
   ds = s1 - s0;
   if (m1 >= m0)
      dm = (m1 - m0) / 1000UL;
   else
   {
      ds--;
      dm = (1000000UL - m0 + m1) / 1000UL;
   }
   return ds * 1000UL + dm;
}
#define GO_IFRAME_MAX 8
/* Style pens held across paints (see Gopencache).  Larger than a single
 * Paintgo's unique CSS colors on typical pages; overflow LRU-releases. */
#define GO_PEN_CACHE 48

/* Longest the first paint is held back for <link> stylesheets that have
 * neither arrived nor failed.  The Register's main.css is ~572KB over SSL —
 * 3s was too short on OS3 and produced FOUC then a blank restyle. */
#define GO_CSS_WAIT_SECS 20
/* Cap author CSS parsed in one ApplyreadyCss pass.  Sites ship hundreds of
 * KB across several sheets; DrainreadyCss / Pollsubres slice that across
 * passes so one 68k frame does not parse everything at once.
 * Do not rely on a Changedchild poke alone for deferred sheets: when
 * frame_dirty is already set the poke is coalesced away. */
#define GO_CSS_APPLY_MAX 65536UL
/* Max CSS/image drain rounds before/during Rendergo. */
#define GO_SUBRES_PASSES 8
/* DrainreadyCss may need many budget slices for multi-hundred-KB sites. */
#define GO_CSS_DRAIN_PASSES 24

/* Persist ObtainBestPen share counts for CSS colors.  graphics.doc
 * ReleasePen: when the refcount hits zero the RGB may be reset — which is
 * how PDTA_Remap images steal BBC brand red/green during scroll. */
struct Gopencache
{  ULONG rgba;
   LONG  pen;
   BOOL  used;
   UWORD age;              /* LRU stamp when cache is full */
};

struct Goimg
{  ULONG node_id;
   UBYTE *src;             /* Dupstr of src attribute */
   void *url;              /* AOTP_URL */
   void *copy;             /* embedded AOTP_COPY (imgcopy) */
   LONG iw,ih;
   LONG author_w,author_h; /* HTML width/height attrs, 0 if unset */
   BOOL sized;
   BOOL owned;             /* TRUE if we created the COPY (must dispose) */
   BOOL nosize;            /* emoji/OpenMoji: keep paint box, no intrinsic */
   BOOL bgimage;           /* CSS background-image; node_id is XOR'd */
};

struct Gocss
{  UBYTE *href;
   void *url;              /* AOTP_URL for stylesheet */
   UBYTE *body;            /* borrowed from g_cssbody — cross-nav reuse */
   ULONG bodylen;
   BOOL started;           /* Assurendocext kicked (one CSS in flight at a time) */
   BOOL applied;
   BOOL failed;            /* fetch ended without usable text */
};

/* Process-global CSS text cache.  DOCEXT reload after a prior page applied
 * the same Bootswatch URL often left LOADING with no Startdriver; keeping
 * the bytes here lets /forum apply without another fetch. */
#define GO_CSSBODY_SLOTS  12
#define GO_CSSBODY_MAXLEN (192UL*1024UL)
struct Gocssbody
{  UBYTE *key;             /* absolute AOURL_Url */
   UBYTE *buf;
   ULONG len;
};
static struct Gocssbody g_cssbody[GO_CSSBODY_SLOTS];
static int g_cssbody_clock;

/* External <script src=> for QuickJS (html5test.com base.js / engine.js).
 * body is copied when DOCEXT hits READY — YouTube's early polyfills EOFed
 * while HTML was still streaming; the Docext buffer was gone by GoRunScripts
 * unless we stash bytes on Changedchild (see Cachescriptbodies). */
struct Goscript
{  UBYTE *src;             /* Dupstr of src= attribute */
   void *url;              /* AOTP_URL */
   UBYTE *body;            /* owned copy of READY script text */
   ULONG bodylen;
   BOOL started;           /* Assurendocext kicked */
   BOOL failed;
   BOOL refetch_tried;     /* one Assurendocext retry after Docext reclaim */
};

/* Cached AOTP_LINK keyed by href so Followlink / visited state work. */
struct Golink
{  UBYTE *href;            /* Dupstr key (may include #fragment) */
   void *link;             /* AOTP_LINK */
};

struct Goform
{  ULONG node_id;
   void *form;             /* AOTP_FORM */
};

struct Gofield
{  ULONG node_id;
   void *field;            /* AOTP_INPUT / AOTP_BUTTON / AOTP_HIDDEN */
   void *form;
   LONG x,y,w,h;
   BOOL visible;
};

struct Goiframe
{  ULONG node_id;
   void *frame;            /* AOTP_FRAME inline */
   LONG x,y,w,h;
};

struct Gocopy
{  struct Copydriver cdv;     /* must be first */
   void *copy;                /* owning AOTP_COPY */
   void *source;              /* AOTP_SOURCE */
   void *sdriver;             /* AOTP_GOSOURCE */
   void *frame;
   void *win;
   GoDoc *ldoc;
   GoPaint paint;
   LONG layout_w;
   LONG layout_h;
   LONG paint_scroll;         /* scroll_y used for last GoBuildPaintScroll */
   BOOL ready;
   BOOL eof;                  /* Gosource AOURL_Eof (informational) */
   BOOL anubis_tried;         /* Anubis PoW attempted once after EOF */
   BOOL subres_dirty;         /* images/CSS ready — process in layout/render */
   BOOL frame_dirty;          /* frame already poked for coalesced Updatecopy */
   /* JS timer/load blit: skip AMRF_CLEAR so Relayoutfast does not flash the
    * viewport to the canvas colour every 50ms (Acid3 update() pump). */
   BOOL js_soft_paint;
   /* Mid-stream progressive Rebuild: next Paintgo overpaints without CLEAR. */
   BOOL stream_soft_paint;
   BOOL title_set;            /* window titlebar updated from <title> */
   /* TRUE while <link> fetches are in flight (timer + restyle).  First
    * layout still paints unstyled; Cssgated/Csstimeout apply sheets later. */
   BOOL css_hold;
   void *csstimer;            /* AOTP_TIMER fallback while css_hold */
   void *jstimer;             /* AOTP_TIMER for QuickJS setTimeout pump */
   BOOL js_load_fired;        /* body onload already evaluated */
   BOOL js_scripts_ran;       /* at least one script evaluated */
   BOOL js_scripts_started;   /* GoRunScripts created the realm (progressive) */
   BOOL js_script_hold;       /* waiting on Assurendocext for <script src=> */
   ULONG js_hold_log_bytes;   /* last Docextbytecount logged while holding */
   int js_cached_seen;        /* Goscript.body count at last GoRetry decision */
   /* FALSE until Paintgo has drawn once.  Author CSS parse (e.g. html5test
    * main.css ~39KB) must not run on the SRCUPDATE/Changedchild stack
    * before that, or the window stays blank until the user quits. */
   BOOL allow_css_apply;
   /* TRUE while Pollsubres/Relayout* runs — blocks nested layout from
    * Changedchild notifications fired by Startimgcopy mid-pass. */
   BOOL in_subres;
   /* Pointer interaction */
   UBYTE *hit_href;           /* Dupstr shown in status / followed on click */
   UBYTE *hit_fragment;
   ULONG collapse_node;       /* navbar-toggle node_id while armed for click */
   /* Last :hover soft-damage rect (document space) — used when un-hover
    * finds no geometry under the old leaf (transparent hit target). */
   LONG hover_dmg_minx,hover_dmg_miny,hover_dmg_maxx,hover_dmg_maxy;
   BOOL hover_dmg_valid;
   /* Subresources */
   struct Goimg imgs[GO_IMG_MAX];
   int nimgs;
   int nbgimgs;               /* how many imgs[] slots are CSS backgrounds */
   struct Gocss css[GO_CSS_MAX];
   int ncss;
   struct Goscript scripts[GO_SCRIPT_MAX];
   int nscripts;
   struct Golink links[GO_LINK_MAX];
   int nlinks;
   struct Goform forms[GO_FORM_MAX];
   int nforms;
   struct Goiframe iframes[GO_IFRAME_MAX];
   int niframes;
   struct Gofield fields[GO_FIELD_MAX];
   int nfields;
   /* Locked style pens for this document's ColorMap (released in Freedoc). */
   struct Gopencache stylepens[GO_PEN_CACHE];
   struct ColorMap *stylepens_cm;
   UWORD stylepens_tick;
};

static BOOL go_installed=FALSE;

static BOOL Copyisready(void *copy);
static void Updatetitle(struct Gocopy *lc,BOOL force);
static BOOL Relayoutkeepdoc(struct Gocopy *lc,LONG width,LONG height);
static BOOL Relayoutfast(struct Gocopy *lc,LONG width,LONG height,BOOL restyle);
static void Startpendingimgs(struct Gocopy *lc);
static void Startpendingcss(struct Gocopy *lc);
static void Releasepencache(struct Gocopy *lc);
static void Syncframebg(struct Gocopy *lc);
static UBYTE *Docbasename(struct Gocopy *lc);
static void *Ensureformobj(struct Gocopy *lc,ULONG form_id);

/*------------------------------------------------------------------------*/
/* ttengine face cache — all LVO calls go through ttengine.c wrappers so
 * SAS/C PARAMETERS=REGISTERS cannot mis-bind TT_SetFont A0/A1.          */
/*------------------------------------------------------------------------*/

/* html5test + Acid3 open many (size,weight,family) faces; 24 filled fast and
 * Lcfontfor returned fonts[0] (wrong size) — Acid3's 5em title painted as a
 * thin 14px glyph.  Evict round-robin when full instead of lying about size. */
#define LC_FONT_MAX 96

static STRPTR lc_sans_families[8];
static STRPTR lc_mono_families[8];
static UBYTE lc_sans_names[6][64];
static UBYTE lc_mono_names[4][64];

struct Lcfont
{  APTR font;
   LONG size;
   UWORD weight;
   UBYTE style;
   UBYTE family;           /* GO_FF_* */
   LONG ascent;
};

static struct Lcfont lc_fonts[LC_FONT_MAX];
static int lc_nfonts;
static int lc_font_clock;
static struct RastPort lc_measure_rp;
static struct BitMap *lc_measure_bm;
static BOOL lc_fonts_ready;
static struct Window *lc_measure_win;
static struct TextFont *lc_formfont;
static LONG lc_formfont_ysize;

/* Strip Amiga ".font" suffix and map classic bitmap names to TT families. */
static void Lcmapfamily(const UBYTE *src,UBYTE *dest,ULONG destlen)
{  UBYTE *p;
   ULONG len;

   if(!dest || destlen<2) return;
   dest[0]='\0';
   if(!src || !src[0]) return;

   len=strlen((const char *)src);
   if(len>=destlen) len=destlen-1;
   strncpy((char *)dest,(const char *)src,len);
   dest[len]='\0';

   p=dest+strlen((char *)dest);
   while(p>dest && p[-1]!='.') p--;
   if(p>dest && p[-1]=='.' && STRNIEQUAL(p,"font",4) && p[4]=='\0')
      p[-1]='\0';

   if(STRIEQUAL(dest,"topaz") || STRIEQUAL(dest,"courier"))
   {  strncpy((char *)dest,"Courier New",destlen-1);
      dest[destlen-1]='\0';
   }
   else if(STRIEQUAL(dest,"helvetica") || STRIEQUAL(dest,"cghelvetica"))
   {  strncpy((char *)dest,"Arial",destlen-1);
      dest[destlen-1]='\0';
   }
   else if(STRIEQUAL(dest,"times") || STRIEQUAL(dest,"cgtimes"))
   {  strncpy((char *)dest,"Times New Roman",destlen-1);
      dest[destlen-1]='\0';
   }
}

static void Lcfamilytable(void)
{  int n=0;
   int m=0;
   UBYTE mapped[64];

   /* TT generics first — prefs often name topaz.font which is useless here. */
   strcpy((char *)lc_sans_names[n],"DejaVu Sans");
   lc_sans_families[n]=(STRPTR)lc_sans_names[n]; n++;
   strcpy((char *)lc_sans_names[n],"Arial");
   lc_sans_families[n]=(STRPTR)lc_sans_names[n]; n++;
   strcpy((char *)lc_sans_names[n],"Helvetica");
   lc_sans_families[n]=(STRPTR)lc_sans_names[n]; n++;
   if(prefs.browser.font[0][2].fontname && prefs.browser.font[0][2].fontname[0])
   {  Lcmapfamily(prefs.browser.font[0][2].fontname,mapped,sizeof mapped);
      if(mapped[0] && !STRIEQUAL(mapped,"Courier New"))
      {  strncpy((char *)lc_sans_names[n],(char *)mapped,63);
         lc_sans_names[n][63]='\0';
         lc_sans_families[n]=(STRPTR)lc_sans_names[n];
         n++;
      }
   }
   strcpy((char *)lc_sans_names[n],"sans-serif");
   lc_sans_families[n]=(STRPTR)lc_sans_names[n]; n++;
   strcpy((char *)lc_sans_names[n],"default");
   lc_sans_families[n]=(STRPTR)lc_sans_names[n]; n++;
   lc_sans_families[n]=NULL;

   /* Monospace for <pre>/code — keep fixed-pitch faces ahead of generics. */
   strcpy((char *)lc_mono_names[m],"DejaVu Sans Mono");
   lc_mono_families[m]=(STRPTR)lc_mono_names[m]; m++;
   strcpy((char *)lc_mono_names[m],"Courier New");
   lc_mono_families[m]=(STRPTR)lc_mono_names[m]; m++;
   strcpy((char *)lc_mono_names[m],"Courier");
   lc_mono_families[m]=(STRPTR)lc_mono_names[m]; m++;
   strcpy((char *)lc_mono_names[m],"monospace");
   lc_mono_families[m]=(STRPTR)lc_mono_names[m]; m++;
   lc_mono_families[m]=NULL;
}

static BOOL Lcbind(struct RastPort *rp,APTR font,struct Window *win,ULONG soft)
{  BOOL ok;
   /* ttengine allows one active RastPort; measure stays bound after layout and
    * then TT_SetFont on the window RP fails — Drawtext fell back to Topaz 8. */
   if(rp!=&lc_measure_rp && lc_fonts_ready)
      TTEngineClearRastPort(&lc_measure_rp);
   /* Never ClearRastPort(lc_measure_win->RPort): after Appclosescreen that
    * Window may already be gone while lc_measure_win is still non-NULL.
    * Measure binds without TT_Window; draw paths pass the live window RP. */
   /* Offscreen measure bitmaps do not need TT_Window; passing the real window
    * kept that RP claimed after Gcinitfonts/Lcwidth. */
   ok=TTEngineBindFont(rp,font,
      (rp==&lc_measure_rp)?NULL:win,
      AWEB_TT_ENCODING_UTF8,soft);
   /* Re-assert UTF-8 after measure DoneRastPort — flag must match page bytes. */
   if(ok)
      TTEngineSetRastPortTextEncoding(rp,AWEB_TT_ENCODING_UTF8);
   return ok;
}

static struct Lcfont *Lcfontfor(LONG size,UWORD weight,UBYTE style,UBYTE family)
{  int i;
   struct Lcfont *slot;
   UWORD wb=(weight>=600)?700:400;
   UBYTE sb=style?1:0;
   UBYTE fam=family;
   ULONG asc;
   STRPTR *families;
   APTR face;

   /* Match TTEngineOpenFamily clamps so cache keys stay in the open range. */
   if(size<8) size=8;
   if(size>72) size=72;
   if(fam!=GO_FF_MONO && fam!=GO_FF_SERIF)
      fam=GO_FF_SANS;

   for(i=0;i<lc_nfonts;i++)
   {  if(lc_fonts[i].size==size && lc_fonts[i].weight==wb
         && lc_fonts[i].style==sb && lc_fonts[i].family==fam)
         return &lc_fonts[i];
   }

   if(!lc_sans_families[0]) Lcfamilytable();

   families=(fam==GO_FF_MONO)?lc_mono_families:lc_sans_families;
   face=TTEngineOpenFamily(families,size,(LONG)wb,(LONG)sb);
   if(!face && fam==GO_FF_MONO)
      face=TTEngineOpenFamily(lc_sans_families,size,(LONG)wb,(LONG)sb);
   if(!face)
   {  /* Open failed — best-effort reuse of any same-size slot, else NULL.
       * Never return a different size: that painted Acid3's 5em title with
       * a 14px face at a 100px baseline (thin/broken glyphs). */
      for(i=0;i<lc_nfonts;i++)
      {  if(lc_fonts[i].size==size && lc_fonts[i].font)
            return &lc_fonts[i];
      }
      return NULL;
   }

   if(lc_nfonts<LC_FONT_MAX)
   {  slot=&lc_fonts[lc_nfonts];
      lc_nfonts++;
   }
   else
   {  /* Round-robin evict; keep measure/paint faces accurate under load. */
      if(lc_font_clock<0 || lc_font_clock>=LC_FONT_MAX)
         lc_font_clock=0;
      slot=&lc_fonts[lc_font_clock];
      if(slot->font)
         TTEngineCloseFont(slot->font);
      slot->font=NULL;
      lc_font_clock++;
      if(lc_font_clock>=LC_FONT_MAX)
         lc_font_clock=0;
   }
   slot->font=face;
   slot->size=size;
   slot->weight=wb;
   slot->style=sb;
   slot->family=fam;

   asc=0;
   if(Lcbind(&lc_measure_rp,slot->font,lc_measure_win,AWEB_TT_SOFT_NONE))
      asc=TTEngineGetAscender(&lc_measure_rp);
   slot->ascent=(LONG)asc;
   if(slot->ascent<1) slot->ascent=size*8/10;
   return slot;
}

static LONG Lcwidth(LONG font_size,LONG weight,LONG style,LONG family,
   const char *s,ULONG len)
{  struct Lcfont *slot;
   if(!s || !len) return 0;
   /* Same face as Drawtext — family matters for <pre> monospace runs. */
   slot=Lcfontfor(font_size,(UWORD)weight,(UBYTE)(style?1:0),(UBYTE)family);
   if(!slot || !slot->font) return (LONG)len*((font_size+1)/2);
   if(!Lcbind(&lc_measure_rp,slot->font,lc_measure_win,AWEB_TT_SOFT_NONE))
      return (LONG)len*((font_size+1)/2);
   return (LONG)TTEngineTextLength(&lc_measure_rp,(UBYTE *)s,len);
}

/* Drop TT state, then close fonts. Safe to call more than once. */
void Freegocopyfonts(void)
{  int i;

   /* Only clear our private measure RastPort.  lc_measure_win may already
    * be freed — Appclosescreen runs before Freeobject/AOM_DEINSTALL, and
    * touching win->RPort there corrupted the memory lists on exit. */
   if(lc_fonts_ready)
      TTEngineClearRastPort(&lc_measure_rp);
   lc_measure_win=NULL;

   for(i=0;i<lc_nfonts;i++)
   {  if(lc_fonts[i].font)
         TTEngineCloseFont(lc_fonts[i].font);
      lc_fonts[i].font=NULL;
   }
   lc_nfonts=0;
   lc_font_clock=0;
   if(lc_formfont)
   {  CloseFont(lc_formfont);
      lc_formfont=NULL;
      lc_formfont_ysize=0;
   }

   if(lc_measure_bm)
   {  FreeBitMap(lc_measure_bm);
      lc_measure_bm=NULL;
   }
   lc_fonts_ready=FALSE;
   lc_sans_families[0]=NULL;
   lc_mono_families[0]=NULL;
   GoSetWidthFn(NULL);
   /* Do not GoCssCacheClear here — AOM_DEINSTALL / TTEngine PreClose can run
    * while other teardown still touches sheet arenas.  Cleanup calls
    * GoCssCacheClear after Freeobject. */
}

static BOOL Gcinitfonts(struct Window *win)
{  char sample[]="abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
   struct Lcfont *body;
   LONG sample_w,advance,ascent,line_h;

   if(lc_fonts_ready) return TRUE;
   if(!TTEngineAvailable() || !win) return FALSE;

   Lcfamilytable();
   lc_measure_bm=AllocBitMap(32,32,8,BMF_CLEAR,win->RPort->BitMap);
   if(!lc_measure_bm) return FALSE;
   InitRastPort(&lc_measure_rp);
   lc_measure_rp.BitMap=lc_measure_bm;
   lc_measure_win=win;

   body=Lcfontfor(14,400,0,GO_FF_SANS);
   if(!body || !body->font)
   {  FreeBitMap(lc_measure_bm); lc_measure_bm=NULL;
      lc_measure_win=NULL;
      return FALSE;
   }
   if(!Lcbind(&lc_measure_rp,body->font,win,AWEB_TT_SOFT_NONE))
   {  Freegocopyfonts();
      return FALSE;
   }
   sample_w=(LONG)TTEngineTextLength(&lc_measure_rp,(UBYTE *)sample,52);
   advance=(sample_w+26)/52;
   if(advance<1) advance=1;
   ascent=body->ascent;
   line_h=body->size+body->size/5;
   if(line_h<ascent+1) line_h=ascent+1;
   GoSetReference(body->size,advance,ascent,line_h);
   GoSetWidthFn(Lcwidth);
   lc_fonts_ready=TRUE;
   return TRUE;
}

/*------------------------------------------------------------------------*/

static void Freepaint(struct Gocopy *lc)
{  GoFreePaint(&lc->paint);
   lc->paint.items=NULL;
   lc->paint.n=0;
   lc->paint.width=0;
   lc->paint.height=0;
   lc->paint_scroll=-1;   /* force sticky rebuild on next Paintgo */
}

static void Freeimgs(struct Gocopy *lc)
{  int i;
   for(i=0;i<lc->nimgs;i++)
   {  if(lc->imgs[i].owned && lc->imgs[i].copy)
         Adisposeobject(lc->imgs[i].copy);
      lc->imgs[i].copy=NULL;
      lc->imgs[i].owned=FALSE;
      if(lc->imgs[i].src) FREE(lc->imgs[i].src);
      lc->imgs[i].src=NULL;
      lc->imgs[i].url=NULL;
      lc->imgs[i].node_id=0;
      lc->imgs[i].sized=FALSE;
      lc->imgs[i].nosize=FALSE;
      lc->imgs[i].bgimage=FALSE;
   }
   lc->nimgs=0;
   lc->nbgimgs=0;
}

static void Freecss(struct Gocopy *lc)
{  int i;
   Remextwaiter(lc->copy);
   for(i=0;i<lc->ncss;i++)
   {  if(lc->css[i].href) FREE(lc->css[i].href);
      lc->css[i].href=NULL;
      lc->css[i].url=NULL;
      lc->css[i].body=NULL;   /* borrowed from g_cssbody */
      lc->css[i].bodylen=0;
      lc->css[i].started=FALSE;
      lc->css[i].applied=FALSE;
      lc->css[i].failed=FALSE;
   }
   lc->ncss=0;
}

static void Freescripts(struct Gocopy *lc)
{  int i;
   for(i=0;i<lc->nscripts;i++)
   {  if(lc->scripts[i].src) FREE(lc->scripts[i].src);
      lc->scripts[i].src=NULL;
      lc->scripts[i].url=NULL;
      if(lc->scripts[i].body) FREE(lc->scripts[i].body);
      lc->scripts[i].body=NULL;
      lc->scripts[i].bodylen=0;
      lc->scripts[i].started=FALSE;
      lc->scripts[i].failed=FALSE;
      lc->scripts[i].refetch_tried=FALSE;
   }
   lc->nscripts=0;
   lc->js_script_hold=FALSE;
   lc->js_scripts_started=FALSE;
   lc->js_hold_log_bytes=0;
   lc->js_cached_seen=0;
}

static BOOL Relayoutfast(struct Gocopy *lc,LONG width,LONG height,BOOL restyle);
static BOOL Pollsubres(struct Gocopy *lc,LONG width,LONG height);
static BOOL Tryrunheldscripts(struct Gocopy *lc,LONG width,LONG height);
static int Go_net_script_fetch(void *userdata,const char *url,
   char **out_bytes,ULONG *out_len);

static void Stopcsstimer(struct Gocopy *lc)
{  if(lc->csstimer)
   {  AwebLog("gocopy","CSS timer abort tim=%p",lc->csstimer);
      Adisposeobject(lc->csstimer);
      lc->csstimer=NULL;
   }
}

static void Stopjstimer(struct Gocopy *lc)
{  if(lc->jstimer)
   {  AwebLog("js","JS timer abort tim=%p",lc->jstimer);
      Adisposeobject(lc->jstimer);
      lc->jstimer=NULL;
   }
}

/* Arm or re-arm the QuickJS setTimeout pump while callbacks remain, or
 * while a dynamically inserted <script src=> is still Assurendocext-pending
 * (html5test WhichBrowser wait polls via setTimeout once detect.js is queued).
 *
 * Do NOT keep the 50ms timer alive for a document-order blocking miss while
 * js_script_hold — that spun ~800 empty Jstimeout pumps during YouTube kevlar
 * download.  Pollsubres wakes on Docext READY/EOF; slice pauses still arm. */
static void Armjstimer(struct Gocopy *lc)
{  BOOL need;

   if(!lc || !lc->ldoc)
   {  Stopjstimer(lc);
      return;
   }
   need=FALSE;
   if(GoJsHasTimers(lc->ldoc))
      need=TRUE;
   else if(GoJsScriptsSlicePaused(lc->ldoc))
      need=TRUE;
   else if(!lc->js_script_hold && GoJsHasPendingScripts(lc->ldoc))
      need=TRUE;
   if(!need)
   {  Stopjstimer(lc);
      return;
   }
   if(lc->jstimer)
   {  Asetattrs(lc->jstimer,
         AOTIM_Waitseconds,0,
         AOTIM_Waitmicros,GO_JS_TIMER_MICRO,
         TAG_END);
      return;
   }
   lc->jstimer=Anewobject(AOTP_TIMER,
      AOBJ_Target,lc,
      AOBJ_Map,mapjstimer,
      AOTIM_Waitseconds,0,
      AOTIM_Waitmicros,GO_JS_TIMER_MICRO,
      TAG_END);
   AwebLog("js","JS timer arm tim=%p",lc->jstimer);
}

/* After JS mutates the DOM: restyle, rebuild paint, and schedule a blit.
 * Use Changedlayout (not AOFRM_Updatecopy) so a Rebuild that already set
 * updateframes does not CLEAR+paint twice.  js_soft_paint skips the
 * viewport wipe in Paintgo — full clear every setTimeout was the Acid3
 * flicker. */
static void Jsrelayoutpaint(struct Gocopy *lc,LONG w,LONG h)
{  if(!lc || !lc->ldoc || !lc->ready) return;
   if(w<1 && lc->frame) w=(LONG)Agetattr(lc->frame,AOBJ_Width);
   if(h<1 && lc->frame) h=(LONG)Agetattr(lc->frame,AOBJ_Height);
   if(w<64 || h<64) return;
   if(!Relayoutfast(lc,w,h,TRUE)) return;
   if(!lc->frame || !lc->copy) return;
   lc->frame_dirty=TRUE;
   lc->js_soft_paint=TRUE;
   Asetattrs(lc->frame,AOBJ_Changedchild,lc->copy,TAG_END);
   Changedlayout();
}

/* AwebLog uses strlen on the formatted line — scrub controls first. */
static void Acid3_scrub(char *s)
{  unsigned char c;
   if(!s) return;
   while(*s)
   {  c=(unsigned char)*s;
      if(c<' ' || c==0x7f)
         *s=(c=='\n' || c=='\r') ? '|' : '?';
      s++;
   }
}

/* Once Acid3's setTimeout chain goes idle, dump score + failure log once. */
static void Dumpacid3log(struct Gocopy *lc)
{  char *out;
   LONG rc;
   static BOOL dumped;
   char line[700];
   long i,j,n;

   if(!lc || !lc->ldoc || !lc->js_scripts_ran) return;
   if(dumped) return;
   if(GoJsHasTimers(lc->ldoc)) return;
   dumped=TRUE;
   out=NULL;
   /*
    * Keep the payload ASCII and short: only "Test NN failed" lines, with
    * non-printables hex-escaped in JS so Amiga QuickJS regex gaps cannot
    * re-introduce NULs/newlines that strlen-truncate AwebLog.
    */
   rc=GoEvalJs(lc->ldoc,
      "(function(){"
      "var s=document.getElementById('score');"
      "var b='',i,L,k,c,hex,out,m;"
      "if(!document.getElementById('bucket1')) return '';"
      "for(i=1;i<=6;i++){var e=document.getElementById('bucket'+i);"
      "b+=(e?e.className:'?')+':'+((e&&e.className)?e.className.split('P').length-1:0)+'|';}"
      "L=(typeof log==='string')?log:'';"
      "hex=function(t){var r='',j,ch;"
      "for(j=0;j<t.length;j++){ch=t.charCodeAt(j);"
      "if(ch>=32&&ch<127&&ch!==124)r+=t.charAt(j);"
      "else r+='<'+ch.toString(16)+'>';}return r;};"
      "out=(s&&s.firstChild?s.firstChild.data:'?')+' :: '+b+' :: ';"
      "m=L.split(String.fromCharCode(10));"
      "for(k=0;k<m.length;k++){"
      "if(m[k].indexOf('failed')>=0)out+=hex(m[k])+' ;; ';}"
      "return out;})()",
      &out);
   if(rc!=0)
   {  AwebLog("js","Acid3 dump eval rc=%ld out=%s",rc,out?out:"(null)");
      if(out) GoFree(out);
      return;
   }
   if(!out || !out[0])
   {  AwebLog("js","Acid3 dump: (not acid3 / empty)");
      if(out) GoFree(out);
      return;
   }
   Acid3_scrub(out);
   n=(long)strlen(out);
   for(i=0;i<n;i+=650)
   {  for(j=0;j<650 && i+j<n;j++)
         line[j]=out[i+j];
      line[j]='\0';
      if(i==0)
         AwebLog("js","Acid3 dump: %s",line);
      else
         AwebLog("js","Acid3 dump+: %s",line);
   }
   GoFree(out);
}

static void Jstimeout(struct Gocopy *lc)
{  LONG n;
   LONG w,h;
   BOOL dirty;
   static int js_depth;

   if(!lc || !lc->ldoc) return;
   if(js_depth>0)
   {  Armjstimer(lc);
      return;
   }
   js_depth++;
   /* Re-read Debug JavaScript so mid-page menu toggles take effect. */
   Qjsdebug_sync((struct Awindow *)lc->win);
   GoApplyJsDebug(lc->ldoc);
   /* Dynamic <script src=> / slice-paused document-order walks.  During
    * js_script_hold with no slice pause, skip GoRetry — Assurendocext
    * READY wakes Pollsubres/Tryrunheldscripts; a timer re-walk while
    * kevlar downloads freezes scroll. */
   GoSetResourceFetch(Go_net_script_fetch,lc);
   n=0;
   if(!lc->js_script_hold || GoJsScriptsSlicePaused(lc->ldoc))
      n=GoRetryPendingScripts(lc->ldoc);
   if(n>0)
      AwebLog("js","Jstimeout pending scripts ran=%ld",n);
   /* Slice drain finished on the timer with nothing left pending — let
    * Tryrunheldscripts clear js_script_hold and FireLoad. */
   if(lc->js_script_hold && !GoJsHasPendingScripts(lc->ldoc))
      (void)Tryrunheldscripts(lc,lc->layout_w,lc->layout_h);
   AwebLog("js","Jstimeout pump enter");
   n=GoPumpJsTimers(lc->ldoc,(ULONG)(GO_JS_TIMER_MICRO/1000L));
   dirty=GoJsTakeDomDirty(lc->ldoc);
   AwebLog("js","Jstimeout pump leave n=%ld dirty=%d",n,dirty?1:0);
   /* Layout only after JS returned — never under JS_Call. */
   if(dirty)
   {  w=lc->layout_w;
      h=lc->layout_h;
      Jsrelayoutpaint(lc,w,h);
   }
   Dumpacid3log(lc);
   js_depth--;
   Armjstimer(lc);
}

static void Freehit(struct Gocopy *lc)
{  if(lc->hit_href) { FREE(lc->hit_href); lc->hit_href=NULL; }
   if(lc->hit_fragment) { FREE(lc->hit_fragment); lc->hit_fragment=NULL; }
}

static void Freelinks(struct Gocopy *lc)
{  int i;
   for(i=0;i<lc->nlinks;i++)
   {  if(lc->links[i].link) Adisposeobject(lc->links[i].link);
      lc->links[i].link=NULL;
      if(lc->links[i].href) FREE(lc->links[i].href);
      lc->links[i].href=NULL;
   }
   lc->nlinks=0;
}

/* Mark body vlink= colours from the Url visited store before each restyle. */
static void Visitcb(const char *href,ULONG node_id,void *userdata)
{  struct Gocopy *lc=(struct Gocopy *)userdata;
   UBYTE *full,*frag;
   void *url;
   UBYTE *base;
   (void)node_id;
   if(!lc || !href || !href[0]) return;
   full=Dupstr((UBYTE *)href,-1);
   if(!full) return;
   frag=(UBYTE *)strchr((char *)full,'#');
   if(frag) *frag='\0';
   base=Docbasename(lc);
   url=Findurl(base,full,0);
   FREE(full);
   if(url && Agetattr(url,AOURL_Visited))
      GoSetHrefVisited(lc->ldoc,href,TRUE);
}

static void Syncvisited(struct Gocopy *lc)
{  if(!lc || !lc->ldoc) return;
   GoForEachLink(lc->ldoc,Visitcb,lc);
}

static void Freeiframes(struct Gocopy *lc)
{  int i;
   for(i=0;i<lc->niframes;i++)
   {  if(lc->iframes[i].frame) Adisposeobject(lc->iframes[i].frame);
      lc->iframes[i].frame=NULL;
      lc->iframes[i].node_id=0;
   }
   lc->niframes=0;
}

static void Synciframes(struct Gocopy *lc)
{  int i,n;
   if(!lc || !lc->ldoc) return;
   if(!prefs.browser.doframes) return;
   n=GoIFrameCount(lc->ldoc);
   if(n>GO_IFRAME_MAX) n=GO_IFRAME_MAX;
   for(i=lc->niframes-1;i>=0;i--)
   {  int j,found=FALSE;
      ULONG nid=lc->iframes[i].node_id;
      for(j=0;j<n;j++)
      {  ULONG id=0;
         if(GoIFrameInfo(lc->ldoc,j,&id,NULL,NULL,NULL,NULL,NULL,NULL) && id==nid)
         {  found=TRUE; break; }
      }
      if(!found && lc->iframes[i].frame)
      {  Adisposeobject(lc->iframes[i].frame);
         lc->iframes[i].frame=NULL;
         lc->iframes[i].node_id=0;
      }
   }
   for(i=0;i<n;i++)
   {  ULONG id=0;
      const char *src=NULL,*name=NULL;
      LONG x=0,y=0,w=0,h=0;
      int j,slot=-1;
      void *url;
      UBYTE *base;
      if(!GoIFrameInfo(lc->ldoc,i,&id,&src,&name,&x,&y,&w,&h)) continue;
      for(j=0;j<lc->niframes;j++)
         if(lc->iframes[j].node_id==id) { slot=j; break; }
      if(slot<0)
      {  if(lc->niframes>=GO_IFRAME_MAX) continue;
         slot=lc->niframes;
         lc->iframes[slot].node_id=id;
         lc->iframes[slot].frame=NULL;
         lc->niframes++;
      }
      lc->iframes[slot].x=x;
      lc->iframes[slot].y=y;
      lc->iframes[slot].w=w;
      lc->iframes[slot].h=h;
      if(lc->iframes[slot].frame)
      {  ((struct Element *)lc->iframes[slot].frame)->aox=lc->cdv.aox+x;
         ((struct Element *)lc->iframes[slot].frame)->aoy=lc->cdv.aoy+y;
         ((struct Element *)lc->iframes[slot].frame)->aow=w>0?w:300;
         ((struct Element *)lc->iframes[slot].frame)->aoh=h>0?h:150;
         continue;
      }
      if(!src || !src[0]) src="x-nil:";
      base=Docbasename(lc);
      url=Findurl(base,(UBYTE *)src,0);
      if(!url) continue;
      /* AOBJ_Winhis before AOBJ_Window: frame Window-attach must not see
       * a still-NULL fr->whis (that used to clear the window back stack). */
      lc->iframes[slot].frame=Anewobject(AOTP_FRAME,
         AOBJ_Frame,lc->frame,
         AOBJ_Cframe,lc->frame,
         AOBJ_Winhis,Agetattr(lc->frame,AOBJ_Winhis),
         AOBJ_Window,lc->win,
         AOFRM_Url,url,
         AOFRM_Name,name?(UBYTE *)name:NULL,
         AOFRM_Inline,TRUE,
         AOFRM_Pixelwidth,w>0?w:300,
         AOFRM_Pixelheight,h>0?h:150,
         TAG_END);
      if(lc->iframes[slot].frame)
      {  ((struct Element *)lc->iframes[slot].frame)->aox=lc->cdv.aox+x;
         ((struct Element *)lc->iframes[slot].frame)->aoy=lc->cdv.aoy+y;
         ((struct Element *)lc->iframes[slot].frame)->aow=w>0?w:300;
         ((struct Element *)lc->iframes[slot].frame)->aoh=h>0?h:150;
      }
   }
}

static void Freeforms(struct Gocopy *lc)
{  int i;
   /* Fields first — they unregister from their form on dispose. */
   for(i=0;i<lc->nfields;i++)
   {  if(lc->fields[i].field) Adisposeobject(lc->fields[i].field);
      lc->fields[i].field=NULL;
      lc->fields[i].form=NULL;
      lc->fields[i].node_id=0;
   }
   lc->nfields=0;
   for(i=0;i<lc->nforms;i++)
   {  if(lc->forms[i].form) Adisposeobject(lc->forms[i].form);
      lc->forms[i].form=NULL;
      lc->forms[i].node_id=0;
   }
   lc->nforms=0;
   Freeiframes(lc);
}

/* free_subs: dispose image COPYs and CSS waiters. Streaming Rebuild keeps
 * them so in-flight HTTP tasks are not disposed out from under themselves. */
static void Freedoc(struct Gocopy *lc,BOOL free_subs)
{  int i;
   Freepaint(lc);
   Freehit(lc);
   /* Forms/links track paint geometry — always rebuild with the document. */
   Freeforms(lc);
   Freelinks(lc);
   if(free_subs)
   {  Freeimgs(lc);
      Freecss(lc);
      Freescripts(lc);
      /* Drop locked style pens — new page (or dispose) may use other colours. */
      Releasepencache(lc);
      /* A reload starts a new page load: hold its first paint again. */
      Stopcsstimer(lc);
      Stopjstimer(lc);
      lc->css_hold=TRUE;
      lc->allow_css_apply=FALSE;
      lc->eof=FALSE;
      lc->anubis_tried=FALSE;
      lc->js_load_fired=FALSE;
      lc->js_scripts_ran=FALSE;
      lc->js_scripts_started=FALSE;
      lc->js_script_hold=FALSE;
      lc->js_hold_log_bytes=0;
      lc->js_cached_seen=0;
   }
   else
   {  for(i=0;i<lc->nimgs;i++) lc->imgs[i].node_id=0;
      for(i=0;i<lc->ncss;i++) lc->css[i].applied=FALSE;
      /* Relayoutkeepdoc: keep ObtainBestPen share counts so PDTA_Remap
       * cannot steal brand colours mid-scroll on the same document. */
   }
   if(lc->ldoc) { GoDestroy(lc->ldoc); lc->ldoc=NULL; }
   lc->ready=FALSE;
   lc->subres_dirty=FALSE;
   lc->frame_dirty=FALSE;
   lc->js_soft_paint=FALSE;
   lc->stream_soft_paint=FALSE;
   lc->title_set=FALSE;
   lc->layout_w=lc->layout_h=0;
}

static void *Docbaseurl(struct Gocopy *lc)
{  void *url=NULL;
   if(lc->frame) url=(void *)Agetattr(lc->frame,AOFRM_Url);
   if(!url && lc->copy) url=(void *)Agetattr(lc->copy,AOCPY_Url);
   return url;
}

static UBYTE *Docbasename(struct Gocopy *lc)
{  void *url=Docbaseurl(lc);
   if(!url) return NULL;
   /* AOURL_Url follows movedto (Urladdress), so relative hrefs use the
    * post-redirect base (…/datatypes.library/ after trailing-slash 301). */
   return (UBYTE *)Agetattr(url,AOURL_Url);
}

/* Solve Techaro Anubis JS PoW after the Go document has fully arrived.
 * Classic html.c does this in Doeof; text/html prefers AOTP_GOCOPY so the
 * Go path must queue clientpull itself or the wall never clears.
 * Returns TRUE when a pass-challenge pull was queued — caller must NOT
 * Rebuild/layout the wall (that started xess.css + webp/svg fetches which
 * then raced the pass-challenge HTTP task and hung the UI). */
static BOOL Tryanubis(struct Gocopy *lc)
{  UBYTE *buf;
   long len;
   UBYTE *pageurl;
   UBYTE *pull;
   struct Copy *cop;

   if(!lc || !lc->copy || lc->anubis_tried) return FALSE;
   if(!Gosourceeof(lc->sdriver)) return FALSE;
   lc->anubis_tried=TRUE;
   lc->eof=TRUE;

   cop=(struct Copy *)lc->copy;
   /* HTTP Refresh may already have queued a pull — do not replace it. */
   if(cop->clientpull) return FALSE;

   len=0;
   buf=Gosourcebuffer(lc->sdriver,&len);
   if(!buf || len<=0) return FALSE;

   pageurl=Docbasename(lc);
   pull=Anubis_clientpull(buf,len,pageurl);
   if(!pull) return FALSE;

   /* Drop any subresources from a prior mid-stream Rebuild of the wall. */
   Freeimgs(lc);
   Freecss(lc);
   Freescripts(lc);
   Stopcsstimer(lc);
   lc->css_hold=FALSE;

   Asetattrs(lc->copy,AOURL_Clientpull,pull,TAG_END);
   if(lc->win)
      Asetattrs(lc->win,AOWIN_Status,"Passing Anubis check",TAG_END);
   /* copy Dupstr's the string; free our solver buffer. */
   FREE(pull);
   return TRUE;
}

/* Start the AOTP_COPY fetch for a queued slot (url already set). */
static BOOL Startimgcopy(struct Gocopy *lc,struct Goimg *slot)
{  void *referer;
   if(!slot || slot->copy || !slot->url) return FALSE;
   referer=Docbaseurl(lc);
   /* Layoutparent=gocopy so AOBJ_Changedchild reaches Setgo when decode finishes.
    * Omit AOCPY_Width/Height unless the markup specified them so imgcopy keeps
    * the decoded intrinsic size. */
   if(slot->author_w>0 || slot->author_h>0)
   {  slot->copy=Anewobject(AOTP_COPY,
         AOBJ_Frame,lc->frame,
         AOBJ_Cframe,lc->frame,
         AOBJ_Window,lc->win,
         AOBJ_Layoutparent,lc,
         AOCPY_Url,slot->url,
         AOCPY_Embedded,TRUE,
         AOCPY_Trueimage,TRUE,
         AOCPY_Referer,referer,
         AOCPY_Defaulttype,"image/x-unknown",
         (slot->author_w>0)?AOCPY_Width:TAG_IGNORE,slot->author_w,
         (slot->author_h>0)?AOCPY_Height:TAG_IGNORE,slot->author_h,
         TAG_END);
   }
   else
   {  slot->copy=Anewobject(AOTP_COPY,
         AOBJ_Frame,lc->frame,
         AOBJ_Cframe,lc->frame,
         AOBJ_Window,lc->win,
         AOBJ_Layoutparent,lc,
         AOCPY_Url,slot->url,
         AOCPY_Embedded,TRUE,
         AOCPY_Trueimage,TRUE,
         AOCPY_Referer,referer,
         AOCPY_Defaulttype,"image/x-unknown",
         TAG_END);
   }
   if(!slot->copy) return FALSE;
   slot->owned=TRUE;
   /* <input type=image> — same COPY blit path, but registered with the form
    * so a click submits name.x / name.y like classic Dofldimage().
    * CSS background-image node_ids are XOR'd — never pass them to
    * GoElementTagName / GoElementAttr (invalid Element*). */
   if(slot->node_id && lc->ldoc && !slot->bgimage)
   {  const char *tag=GoElementTagName(lc->ldoc,slot->node_id);
      const char *type=GoElementAttr(lc->ldoc,slot->node_id,"type");
      if(tag && STRIEQUAL((UBYTE *)tag,"input") &&
         type && STRIEQUAL((UBYTE *)type,"image"))
      {  ULONG form_id=GoNearestFormId(lc->ldoc,slot->node_id);
         void *form=Ensureformobj(lc,form_id);
         const char *nm=GoElementAttr(lc->ldoc,slot->node_id,"name");
         Asetattrs(slot->copy,
            AOFLD_Form,form,
            AOFLD_Name,nm?(UBYTE *)nm:NULL,
            TAG_END);
      }
   }
   return TRUE;
}

/* TRUE while a known sheet is still unapplied (fetching or waiting to parse). */
static BOOL Cssstillpending(struct Gocopy *lc)
{  int i;
   if(!lc) return FALSE;
   for(i=0;i<lc->ncss;i++)
   {  if(lc->css[i].applied || lc->css[i].failed || !lc->css[i].url)
         continue;
      return TRUE;
   }
   return FALSE;
}

/* Start every queued image COPY once the first-paint CSS hold ends.
 * css_hold is the only gate: it clears when every <link> fetch has arrived
 * or when Csstimeout fires.  Do not also require Cssstillpending() — after a
 * timeout sheets can remain DOCEXT_PENDING (e.g. en.wikipedia.org HTTPS CSS
 * still handshaking) and that check blocked Startimgcopy forever, so the
 * article showed a near-empty unstyled shell with no images.  Late sheets
 * still apply via Pollsubres / ApplyreadyCss. */
static void Startpendingimgs(struct Gocopy *lc)
{  int i;
   if(!lc || lc->css_hold || !lc->ready) return;
   /* Content <img> first, then CSS backgrounds — keeps decode bandwidth on
    * visible article art instead of Vector chrome icons. */
   for(i=0;i<lc->nimgs;i++)
   {  if(lc->imgs[i].bgimage) continue;
      if(lc->imgs[i].url && !lc->imgs[i].copy)
         (void)Startimgcopy(lc,&lc->imgs[i]);
   }
   for(i=0;i<lc->nimgs;i++)
   {  if(!lc->imgs[i].bgimage) continue;
      if(lc->imgs[i].url && !lc->imgs[i].copy)
         (void)Startimgcopy(lc,&lc->imgs[i]);
   }
}

/* Ensure an embedded image slot exists for this paint item.  The AOTP_COPY
 * fetch may wait until CSS has settled (Startpendingimgs). */
static void Ensureimg(struct Gocopy *lc,const GoItem *it)
{  int i;
   UBYTE *base;
   void *url;
   struct Goimg *slot;
   void *existing=NULL;
   BOOL is_bg;

   if(!it || !it->src || !it->src[0] || !(it->flags&GOIF_IMAGE)) return;
   is_bg=BOOLVAL(it->flags&GOIF_BGIMAGE);
   for(i=0;i<lc->nimgs;i++)
   {  if(lc->imgs[i].node_id==it->node_id)
      {  /* Keep emoji em-square in sync across Freepaint rebuilds. */
         if(it->flags&GOIF_NOSIZE)
         {  lc->imgs[i].nosize=TRUE;
            if(it->w>0) lc->imgs[i].author_w=it->w;
            if(it->h>0) lc->imgs[i].author_h=it->h;
         }
         if(is_bg) lc->imgs[i].bgimage=TRUE;
         return;
      }
   }
   /* Rebind a freed-node slot with the same src (keeps in-flight COPY). */
   for(i=0;i<lc->nimgs;i++)
   {  if(lc->imgs[i].src && STRIEQUAL(lc->imgs[i].src,it->src))
      {  if(lc->imgs[i].copy) existing=lc->imgs[i].copy;
         if(lc->imgs[i].node_id==0)
         {  lc->imgs[i].node_id=it->node_id;
            if(is_bg) lc->imgs[i].bgimage=TRUE;
            if(it->flags&GOIF_NOSIZE)
            {  lc->imgs[i].nosize=TRUE;
               if(it->w>0) lc->imgs[i].author_w=it->w;
               if(it->h>0) lc->imgs[i].author_h=it->h;
            }
            /* sized=FALSE so Syncimgsizes re-pushes iw/ih and Relayoutkeepdoc
             * takes another pass (autodocs subpage after index). */
            if(lc->imgs[i].sized && !lc->imgs[i].nosize)
            {  lc->imgs[i].sized=FALSE;
               lc->subres_dirty=TRUE;
            }
            return;
         }
      }
   }
   if(lc->nimgs>=GO_IMG_MAX) return;
   /* Background icons are optional chrome — do not exhaust the table. */
   if(is_bg && lc->nbgimgs>=GO_BGIMG_MAX) return;

   base=Docbasename(lc);
   /* postnr must be 0: a negative postnr makes Findurl allocate a fresh
    * POST number, i.e. a new Url object per call that is never shared with
    * other pages, never disk-cached and never revalidated. */
   url=Findurl(base,(UBYTE *)it->src,0);
   if(!url) return;

   slot=&lc->imgs[lc->nimgs];
   slot->src=Dupstr((UBYTE *)it->src,-1);
   if(!slot->src) return;
   slot->node_id=it->node_id;
   slot->url=url;
   slot->nosize=BOOLVAL(it->flags&GOIF_NOSIZE);
   slot->bgimage=is_bg;
   if(is_bg) lc->nbgimgs++;
   /* Author size from HTML only — never from the layout paint box.  Go's
    * default IMG intrinsic is 48x48; feeding that back as AOCPY_Width would
    * BitMapScale a 16x16 forum icon up and lock layout at the wrong size
    * (amigaworld.net small_*.gif topic icons).
    * width="100%" must NOT become 100px via atoi — that distorted the
    * developer.amigaos3.net/autodocs banner (2003×145 into a square).
    * Exception: GOIF_NOSIZE emoji SVGs use the em-square paint box.
    * GOIF_BGIMAGE node_id is XOR'd — never GoElementAttr on it. */
   if(slot->nosize || slot->bgimage)
   {  /* Em-square / bg paint box — pin COPY scale immediately so OpenMoji's
       * natural 72×72 SVG never blits at full size (~5× too big) then
       * vanishes on the next Relayoutkeepdoc pass. */
      slot->author_w=(it->w>0)?it->w:16;
      slot->author_h=(it->h>0)?it->h:16;
      if(slot->author_w<8) slot->author_w=8;
      if(slot->author_h<8) slot->author_h=8;
      if(slot->bgimage) slot->nosize=TRUE;
   }
   else
   {  const char *wa,*ha;
      LONG aw=0,ah=0;
      wa=GoElementAttr(lc->ldoc,it->node_id,"width");
      ha=GoElementAttr(lc->ldoc,it->node_id,"height");
      if(wa && wa[0])
      {  const char *p=wa;
         while(*p>='0' && *p<='9') { aw=aw*10+(*p-'0'); p++; }
         if(*p!='\0' && *p!=' ' && *p!='\t') aw=0; /* reject % and units */
      }
      if(ha && ha[0])
      {  const char *p=ha;
         while(*p>='0' && *p<='9') { ah=ah*10+(*p-'0'); p++; }
         if(*p!='\0' && *p!=' ' && *p!='\t') ah=0;
      }
      slot->author_w=aw;
      slot->author_h=ah;
      if(slot->author_w<0) slot->author_w=0;
      if(slot->author_h<0) slot->author_h=0;
   }
   slot->iw=slot->author_w;
   slot->ih=slot->author_h;
   slot->sized=FALSE;
   slot->copy=NULL;
   slot->owned=FALSE;
   lc->nimgs++;
   if(existing)
   {  /* Same src already loading — share pointer, do not dispose twice. */
      slot->copy=existing;
      slot->owned=FALSE;
      if(Copyisready(existing))
         lc->subres_dirty=TRUE;
      return;
   }
   /* Queue only — Startpendingimgs starts COPYs after CSS has settled;
    * fetch.c queues excess past maxconnect. */
}

/* DOM <img> discovery — paint-list Ensureimg alone misses collapsed logos
 * (0×0 before decode, culled by overflow clip / shrink-to-fit). */
struct Syncimgdom
{  struct Gocopy *lc;
};

static void Syncimgdom_cb(const char *src,ULONG node_id,void *userdata)
{  struct Syncimgdom *ud=(struct Syncimgdom *)userdata;
   GoItem it;

   if(!ud || !ud->lc || !src || !src[0] || !node_id) return;
   memset(&it,0,sizeof(it));
   it.kind=GO_DI_REPLACED;
   it.flags=GOIF_IMAGE;
   it.src=src;
   it.node_id=node_id;
   Ensureimg(ud->lc,&it);
}

static void Syncimgs(struct Gocopy *lc)
{  int i;
   struct Syncimgdom ud;
   if(!lc->ldoc) return;
   /* Content images before CSS backgrounds so GO_IMG_MAX fills with
    * article art first (Wikipedia Vector emits many bg-image icons). */
   for(i=0;i<lc->paint.n;i++)
   {  GoItem *it=&lc->paint.items[i];
      if(it->kind==GO_DI_REPLACED && (it->flags&GOIF_IMAGE) &&
         !(it->flags&GOIF_BGIMAGE))
         Ensureimg(lc,it);
   }
   /* DOM walk catches <img> never emitted to the paint list (homepage
    * .logo img { max-width:100% } at intrinsic 0×0 on developer.amigaos3.net). */
   ud.lc=lc;
   GoForEachImage(lc->ldoc,Syncimgdom_cb,&ud);
   for(i=0;i<lc->paint.n;i++)
   {  GoItem *it=&lc->paint.items[i];
      if(it->kind==GO_DI_REPLACED && (it->flags&GOIF_BGIMAGE))
         Ensureimg(lc,it);
   }
   Startpendingimgs(lc);
}

/* Get or create an AOTP_LINK for this href (uses link.c Followlink path). */
static void *Ensurelink(struct Gocopy *lc,const char *href)
{  int i;
   void *url;
   UBYTE *base;
   UBYTE *full,*frag;
   struct Golink *slot;

   if(!href || !href[0]) return NULL;
   for(i=0;i<lc->nlinks;i++)
   {  if(lc->links[i].href && STREQUAL(lc->links[i].href,(UBYTE *)href))
      {  Asetattrs(lc->links[i].link,
            AOBJ_Frame,lc->frame,
            AOBJ_Cframe,lc->frame,
            AOBJ_Window,lc->win,
            TAG_END);
         return lc->links[i].link;
      }
   }
   if(lc->nlinks>=GO_LINK_MAX) return NULL;

   full=Dupstr((UBYTE *)href,-1);
   if(!full) return NULL;
   frag=(UBYTE *)strchr((char *)full,'#');
   if(frag) { *frag='\0'; frag++; }
   base=Docbasename(lc);
   /* postnr 0 (plain GET): shares the Url with history and visited state. */
   url=Findurl(base,full,0);
   if(!url) { FREE(full); return NULL; }

   slot=&lc->links[lc->nlinks];
   slot->href=Dupstr((UBYTE *)href,-1);
   slot->link=Anewobject(AOTP_LINK,
      AOBJ_Frame,lc->frame,
      AOBJ_Cframe,lc->frame,
      AOBJ_Window,lc->win,
      AOLNK_Url,url,
      AOLNK_Fragment,(frag && frag[0])?frag:NULL,
      TAG_END);
   FREE(full);
   if(!slot->link)
   {  if(slot->href) FREE(slot->href);
      slot->href=NULL;
      return NULL;
   }
   lc->nlinks++;
   return slot->link;
}

static void *Ensureformobj(struct Gocopy *lc,ULONG form_id)
{  int i;
   const char *action,*method,*name,*target;
   void *url;
   UBYTE *base;
   USHORT mth=FORMTH_GET;
   struct Goform *slot;

   if(!form_id) return NULL;
   for(i=0;i<lc->nforms;i++)
   {  if(lc->forms[i].node_id==form_id) return lc->forms[i].form;
   }
   if(lc->nforms>=GO_FORM_MAX) return NULL;

   action=GoElementAttr(lc->ldoc,form_id,"action");
   method=GoElementAttr(lc->ldoc,form_id,"method");
   name=GoElementAttr(lc->ldoc,form_id,"name");
   target=GoElementAttr(lc->ldoc,form_id,"target");
   /* ISINDEX expansion uses data-aweb-isindex → FORMTH_INDEX (?keywords). */
   if(GoElementAttr(lc->ldoc,form_id,"data-aweb-isindex"))
      mth=FORMTH_INDEX;
   else if(method && STRIEQUAL((UBYTE *)method,"POST")) mth=FORMTH_POST;

   /* GET form actions use postnr 0 like classic html.c Doform(); -1 would
    * mint a unique POST id per form and confuse later GET submits. */
   base=Docbasename(lc);
   if(action && action[0])
      url=Findurl(base,(UBYTE *)action,0);
   else
      url=Docbaseurl(lc);
   if(!url) return NULL;

   slot=&lc->forms[lc->nforms];
   slot->node_id=form_id;
   slot->form=Anewobject(AOTP_FORM,
      AOBJ_Frame,lc->frame,
      AOBJ_Cframe,lc->frame,
      AOBJ_Window,lc->win,
      AOFOR_Method,mth,
      AOFOR_Action,url,
      AOFOR_Target,target?(UBYTE *)target:NULL,
      AOFOR_Name,name?(UBYTE *)name:NULL,
      TAG_END);
   if(!slot->form) { slot->node_id=0; return NULL; }
   lc->nforms++;
   return slot->form;
}

static BOOL Isformcontrol(const char *tag)
{  if(!tag) return FALSE;
   if(STRIEQUAL((UBYTE *)tag,"input")) return TRUE;
   if(STRIEQUAL((UBYTE *)tag,"button")) return TRUE;
   if(STRIEQUAL((UBYTE *)tag,"select")) return TRUE;
   if(STRIEQUAL((UBYTE *)tag,"textarea")) return TRUE;
   return FALSE;
}

/* Diskfont for Go form gadgets — they paint with graphics Text(), not ttengine.
 * Prefer the configured body proportional face at the CSS px size. */
static struct TextFont *Goformdiskfont(LONG css_px)
{  struct TextAttr ta={0};
   struct TextFont *tf;
   UBYTE name[64];
   LONG ysize;

   ysize=css_px;
   if(ysize<8) ysize=8;
   if(ysize>24) ysize=24;
   if(lc_formfont && lc_formfont_ysize==ysize) return lc_formfont;
   if(lc_formfont)
   {  CloseFont(lc_formfont);
      lc_formfont=NULL;
   }
   name[0]='\0';
   if(prefs.browser.font[0][2].fontname && prefs.browser.font[0][2].fontname[0])
   {  strncpy((char *)name,(char *)prefs.browser.font[0][2].fontname,sizeof(name)-1);
      name[sizeof(name)-1]='\0';
   }
   if(!name[0] || STRIEQUAL(name,"topaz.font") || STRIEQUAL(name,"topaz"))
   {  strcpy((char *)name,"helvetica.font");
   }
   ta.ta_Name=(STRPTR)name;
   ta.ta_YSize=(UWORD)ysize;
   ta.ta_Style=FS_NORMAL;
   ta.ta_Flags=FPF_DISKFONT|FPF_DESIGNED;
   tf=OpenDiskFont(&ta);
   if(!tf)
   {  strcpy((char *)name,"helvetica.font");
      ta.ta_Name=(STRPTR)name;
      tf=OpenDiskFont(&ta);
   }
   if(!tf)
   {  strcpy((char *)name,"topaz.font");
      ta.ta_Name=(STRPTR)name;
      ta.ta_YSize=8;
      ysize=8;
      tf=OpenDiskFont(&ta);
   }
   lc_formfont=tf;
   lc_formfont_ysize=ysize;
   return tf;
}

/* Returns TRUE when a control's measured size changed the Go intrinsic map
 * (caller should Relayoutkeepdoc so neighbours no longer overlap). */
static BOOL Ensurefield(struct Gocopy *lc,const GoItem *it)
{  int i;
   const char *tag,*type,*name,*value,*sizeattr;
   ULONG form_id;
   void *form,*field=NULL;
   USHORT inptype=INPTP_TEXT;
   USHORT buttype=BUTTP_SUBMIT;
   long size=20;
   BOOL visible=TRUE;
   BOOL sizechg=FALSE;
   struct Gofield *slot;
   struct Ammeasure amm={0};

   if(!it || !it->node_id || !lc->ldoc) return FALSE;
   /* Images (incl. OpenMoji emoji SVGs) use synthetic node_ids / DIF_IMAGE;
    * never treat them as form controls — GoElementTagName would deref a
    * non-Element pointer and crash. */
   if(it->flags&GOIF_IMAGE) return FALSE;
   /* Bootstrap burger is a <button> but must not become an AOTP_BUTTON
    * gadget — the engine paints .icon-bar children and awebgo:collapse. */
   {  const char *dt=GoElementAttr(lc->ldoc,it->node_id,"data-toggle");
      const char *cls;
      if(!dt || !dt[0])
         dt=GoElementAttr(lc->ldoc,it->node_id,"data-bs-toggle");
      if(dt && STRIEQUAL((UBYTE *)dt,"collapse"))
         return FALSE;
      cls=GoElementAttr(lc->ldoc,it->node_id,"class");
      if(cls && (strstr(cls,"navbar-toggle") || strstr(cls,"navbar-toggler")))
         return FALSE;
   }
   for(i=0;i<lc->nfields;i++)
   {  if(lc->fields[i].node_id==it->node_id)
      {  struct TextFont *ff;
         LONG fs;
         /* Follow the current CSS box — Wikipedia #searchInput is width:100%
          * of a 73% row; a stale size=20 measure left a stub on the left and
          * the Search button out on the right. */
         lc->fields[i].x=it->x;
         lc->fields[i].y=it->y;
         if(it->w>0) lc->fields[i].w=it->w;
         if(lc->fields[i].field)
         {  LONG want_h;
            BOOL sizechg;
            struct Ammeasure amm2={0};
            /* AWeb3 Measureinput: aoh = tf_YSize + 2*bevelh + 4 after the
             * diskfont is installed.  Do not invent height from CSS px. */
            fs=it->font_size>0?it->font_size:14;
            ff=Goformdiskfont(fs);
            sizechg=FALSE;
            if(ff) Asetattrs(lc->fields[i].field,AOELT_Font,ff,TAG_END);
            amm2.method=AOM_MEASURE;
            AmethodA(lc->fields[i].field,&amm2);
            want_h=((struct Element *)lc->fields[i].field)->aoh;
            if(want_h<1) want_h=fs+2*2+4;
            if(want_h!=lc->fields[i].h)
            {  lc->fields[i].h=want_h;
               if(lc->fields[i].w>0 && want_h>0)
                  sizechg=GoSetReplacedSize(lc->ldoc,it->node_id,lc->fields[i].w,want_h);
            }
            ((struct Element *)lc->fields[i].field)->aox=lc->cdv.aox+it->x;
            ((struct Element *)lc->fields[i].field)->aoy=lc->cdv.aoy+it->y;
            ((struct Element *)lc->fields[i].field)->aow=lc->fields[i].w;
            ((struct Element *)lc->fields[i].field)->aoh=lc->fields[i].h;
            return sizechg;
         }
         return FALSE;
      }
   }
   if(lc->nfields>=GO_FIELD_MAX) return FALSE;

   tag=GoElementTagName(lc->ldoc,it->node_id);
   if(!Isformcontrol(tag)) return FALSE;

   type=GoElementAttr(lc->ldoc,it->node_id,"type");
   name=GoElementAttr(lc->ldoc,it->node_id,"name");
   value=GoElementAttr(lc->ldoc,it->node_id,"value");
   sizeattr=GoElementAttr(lc->ldoc,it->node_id,"size");
   if(sizeattr && sizeattr[0]) size=atoi(sizeattr);
   if(size<4) size=4;
   if(size>80) size=80;

   form_id=GoNearestFormId(lc->ldoc,it->node_id);
   form=Ensureformobj(lc,form_id);

   if(STRIEQUAL((UBYTE *)tag,"select"))
   {  int oi,nopt;
      const char *oval,*otxt,*ogrp;
      const char *lastgrp=NULL;
      BOOL osel;
      field=Anewobject(AOTP_SELECT,
         AOBJ_Frame,lc->frame,
         AOBJ_Cframe,lc->frame,
         AOBJ_Window,lc->win,
         AOFLD_Form,form,
         AOFLD_Name,name?(UBYTE *)name:NULL,
         TAG_END);
      if(field)
      {  nopt=GoSelectOptionCount(lc->ldoc,it->node_id);
         for(oi=0;oi<nopt;oi++)
         {  if(!GoSelectOption(lc->ldoc,it->node_id,oi,&oval,&otxt,&osel))
               break;
            /* OPTGROUP label as a non-value separator row when the group changes. */
            ogrp=GoSelectOptionGroupLabel(lc->ldoc,it->node_id,oi);
            if(ogrp && ogrp[0] && (!lastgrp || !STRIEQUAL((UBYTE *)ogrp,(UBYTE *)lastgrp)))
            {  UBYTE hdr[96];
               strcpy((char *)hdr,"— ");
               strncat((char *)hdr,ogrp,(sizeof hdr)-4);
               Asetattrs(field,
                  AOSEL_Option,TRUE,
                  AOSEL_Optionvalue,(UBYTE *)"",
                  AOSEL_Selected,FALSE,
                  AOSEL_Optiontext,hdr,
                  TAG_END);
               lastgrp=ogrp;
            }
            Asetattrs(field,
               AOSEL_Option,TRUE,
               AOSEL_Optionvalue,oval?(UBYTE *)oval:NULL,
               AOSEL_Selected,osel,
               AOSEL_Optiontext,otxt?(UBYTE *)otxt:(oval?(UBYTE *)oval:(UBYTE *)""),
               TAG_END);
         }
         Asetattrs(field,AOSEL_Complete,TRUE,TAG_END);
      }
   }
   else if(STRIEQUAL((UBYTE *)tag,"textarea"))
   {  const char *rows,*cols,*tx;
      long nrows=4,ncols=40;
      rows=GoElementAttr(lc->ldoc,it->node_id,"rows");
      cols=GoElementAttr(lc->ldoc,it->node_id,"cols");
      if(rows && rows[0]) nrows=atoi(rows);
      if(cols && cols[0]) ncols=atoi(cols);
      if(nrows<1) nrows=1;
      if(ncols<4) ncols=4;
      tx=GoElementText(lc->ldoc,it->node_id);
      field=Anewobject(AOTP_TEXTAREA,
         AOBJ_Frame,lc->frame,
         AOBJ_Cframe,lc->frame,
         AOBJ_Window,lc->win,
         AOFLD_Form,form,
         AOFLD_Name,name?(UBYTE *)name:NULL,
         AOTXA_Rows,nrows,
         AOTXA_Cols,ncols,
         TAG_END);
      if(field && tx)
         Asetattrs(field,AOTXA_Text,(UBYTE *)tx,AOTXA_Complete,TRUE,TAG_END);
      else if(field)
         Asetattrs(field,AOTXA_Complete,TRUE,TAG_END);
   }
   else if(tag[0]=='b' || tag[0]=='B')
   {  /* <button> — label from value= or first text child */
      if(type && STRIEQUAL((UBYTE *)type,"reset")) buttype=BUTTP_RESET;
      else if(type && STRIEQUAL((UBYTE *)type,"button")) buttype=BUTTP_BUTTON;
      else buttype=BUTTP_SUBMIT;
      if(!value || !value[0]) value=GoElementText(lc->ldoc,it->node_id);
      if(!value || !value[0]) value="Submit";
      field=Anewobject(AOTP_BUTTON,
         AOBJ_Frame,lc->frame,
         AOBJ_Cframe,lc->frame,
         AOBJ_Window,lc->win,
         AOFLD_Form,form,
         AOFLD_Name,name?(UBYTE *)name:NULL,
         AOFLD_Value,(UBYTE *)value,
         AOBUT_Type,buttype,
         TAG_END);
   }
   else
   {  /* <input> */
      if(type && STRIEQUAL((UBYTE *)type,"hidden"))
      {  visible=FALSE;
         field=Anewobject(AOTP_HIDDEN,
            AOBJ_Frame,lc->frame,
            AOELT_Visible,FALSE,
            AOFLD_Form,form,
            AOFLD_Name,name?(UBYTE *)name:NULL,
            AOFLD_Value,value?(UBYTE *)value:(UBYTE *)"",
            TAG_END);
      }
      else if(type && (STRIEQUAL((UBYTE *)type,"submit")
                    || STRIEQUAL((UBYTE *)type,"reset")
                    || STRIEQUAL((UBYTE *)type,"button")))
      {  if(STRIEQUAL((UBYTE *)type,"reset")) buttype=BUTTP_RESET;
         else if(STRIEQUAL((UBYTE *)type,"button")) buttype=BUTTP_BUTTON;
         else buttype=BUTTP_SUBMIT;
         if(!value || !value[0])
            value=(buttype==BUTTP_RESET)?"Reset":"Submit";
         field=Anewobject(AOTP_BUTTON,
            AOBJ_Frame,lc->frame,
            AOBJ_Cframe,lc->frame,
            AOBJ_Window,lc->win,
            AOFLD_Form,form,
            AOFLD_Name,name?(UBYTE *)name:NULL,
            AOFLD_Value,(UBYTE *)value,
            AOBUT_Type,buttype,
            TAG_END);
      }
      else if(type && STRIEQUAL((UBYTE *)type,"checkbox"))
      {  BOOL checked=FALSE;
         const char *chk;
         chk=GoElementAttr(lc->ldoc,it->node_id,"checked");
         if(chk) checked=TRUE;
         field=Anewobject(AOTP_CHECKBOX,
            AOBJ_Frame,lc->frame,
            AOBJ_Cframe,lc->frame,
            AOBJ_Window,lc->win,
            AOFLD_Form,form,
            AOFLD_Name,name?(UBYTE *)name:NULL,
            AOFLD_Value,value?(UBYTE *)value:NULL,
            AOCHB_Checked,checked,
            TAG_END);
      }
      else if(type && STRIEQUAL((UBYTE *)type,"radio"))
      {  BOOL checked=FALSE;
         const char *chk;
         chk=GoElementAttr(lc->ldoc,it->node_id,"checked");
         if(chk) checked=TRUE;
         field=Anewobject(AOTP_RADIO,
            AOBJ_Frame,lc->frame,
            AOBJ_Cframe,lc->frame,
            AOBJ_Window,lc->win,
            AOFLD_Form,form,
            AOFLD_Name,name?(UBYTE *)name:NULL,
            AOFLD_Value,value?(UBYTE *)value:NULL,
            AORAD_Checked,checked,
            TAG_END);
      }
      else if(type && (STRIEQUAL((UBYTE *)type,"file")
                    || STRIEQUAL((UBYTE *)type,"image")))
      {  /* file/image inputs not wired yet — silent placeholder (no value=). */
         return FALSE;
      }
      else
      {  if(type && STRIEQUAL((UBYTE *)type,"password")) inptype=INPTP_PASSWORD;
         else inptype=INPTP_TEXT;
         field=Anewobject(AOTP_INPUT,
            AOBJ_Frame,lc->frame,
            AOBJ_Cframe,lc->frame,
            AOBJ_Window,lc->win,
            AOFLD_Form,form,
            AOFLD_Name,name?(UBYTE *)name:NULL,
            AOFLD_Value,value?(UBYTE *)value:NULL,
            AOINP_Type,inptype,
            AOINP_Size,size,
            TAG_END);
      }
   }
   if(!field) return FALSE;

   /* Inherit a real diskfont so input/button labels are not Topaz 8. */
   {  struct TextFont *ff;
      ff=Goformdiskfont(it->font_size>0?it->font_size:14);
      if(ff) Asetattrs(field,AOELT_Font,ff,TAG_END);
   }

   slot=&lc->fields[lc->nfields];
   slot->node_id=it->node_id;
   slot->field=field;
   slot->form=form;
   slot->x=it->x;
   slot->y=it->y;
   slot->w=it->w;
   slot->h=it->h;
   slot->visible=visible;
   if(visible)
   {  LONG meas_w,meas_h;
      /* After AOELT_Font, Measureinput/Measurebutton set
       * aoh = tf_YSize+2*bevelh+4 (AWeb3).  Keep CSS width; take height
       * from that measure so the gadget matches the glyph + bevel. */
      amm.method=AOM_MEASURE;
      AmethodA(field,&amm);
      meas_w=((struct Element *)field)->aow;
      meas_h=((struct Element *)field)->aoh;
      if(slot->w<1 && meas_w>0) slot->w=meas_w;
      if(meas_h>0) slot->h=meas_h;
      else if(slot->h<1) slot->h=20;
      ((struct Element *)field)->aox=lc->cdv.aox+it->x;
      ((struct Element *)field)->aoy=lc->cdv.aoy+it->y;
      ((struct Element *)field)->aow=slot->w;
      ((struct Element *)field)->aoh=slot->h;
      if(slot->w>0 && slot->h>0)
         sizechg=GoSetReplacedSize(lc->ldoc,it->node_id,slot->w,slot->h);
   }
   lc->nfields++;
   return sizechg;
}

static BOOL Syncforms(struct Gocopy *lc)
{  int i;
   BOOL sizechg=FALSE;
   if(!lc->ldoc) return FALSE;
   for(i=0;i<lc->paint.n;i++)
   {  GoItem *it=&lc->paint.items[i];
      if(it->kind==GO_DI_REPLACED && it->node_id)
      {  if(Ensurefield(lc,it))
            sizechg=TRUE;
      }
   }
   for(i=0;i<lc->nforms;i++)
   {  if(lc->forms[i].form)
         Asetattrs(lc->forms[i].form,AOFOR_Complete,TRUE,TAG_END);
   }
   return sizechg;
}

static struct Gofield *Fieldat(struct Gocopy *lc,LONG x,LONG y)
{  int i;
   for(i=lc->nfields-1;i>=0;i--)
   {  struct Gofield *f=&lc->fields[i];
      if(!f->visible || !f->field) continue;
      if(x>=f->x && y>=f->y && x<f->x+f->w && y<f->y+f->h)
         return f;
   }
   return NULL;
}

/* Remember stylesheet text keyed by absolute URL for the next document. */
static void Remembercssbody(void *url,UBYTE *buf,ULONG len)
{  UBYTE *key;
   UBYTE *kdup;
   UBYTE *bdup;
   int i,slot;

   if(!url || !buf || len==0 || len>GO_CSSBODY_MAXLEN) return;
   key=(UBYTE *)Agetattr(url,AOURL_Url);
   if(!key || !key[0]) return;
   for(i=0;i<GO_CSSBODY_SLOTS;i++)
   {  if(g_cssbody[i].key && STRIEQUAL(g_cssbody[i].key,key))
      {  if(g_cssbody[i].len==len
         && g_cssbody[i].buf
         && memcmp(g_cssbody[i].buf,buf,(size_t)len)==0)
            return;
         if(g_cssbody[i].buf) FREE(g_cssbody[i].buf);
         bdup=ALLOCTYPE(UBYTE,len+1,MEMF_PUBLIC);
         if(!bdup) return;
         memcpy(bdup,buf,(size_t)len);
         bdup[len]='\0';
         g_cssbody[i].buf=bdup;
         g_cssbody[i].len=len;
         return;
      }
   }
   slot=g_cssbody_clock%GO_CSSBODY_SLOTS;
   g_cssbody_clock++;
   if(g_cssbody[slot].key) FREE(g_cssbody[slot].key);
   if(g_cssbody[slot].buf) FREE(g_cssbody[slot].buf);
   g_cssbody[slot].key=NULL;
   g_cssbody[slot].buf=NULL;
   g_cssbody[slot].len=0;
   kdup=Dupstr(key,-1);
   bdup=ALLOCTYPE(UBYTE,len+1,MEMF_PUBLIC);
   if(!kdup || !bdup)
   {  if(kdup) FREE(kdup);
      if(bdup) FREE(bdup);
      return;
   }
   memcpy(bdup,buf,(size_t)len);
   bdup[len]='\0';
   g_cssbody[slot].key=kdup;
   g_cssbody[slot].buf=bdup;
   g_cssbody[slot].len=len;
}

static BOOL Recallcssbody(void *url,UBYTE **buf,ULONG *len)
{  UBYTE *key;
   int i;

   if(buf) *buf=NULL;
   if(len) *len=0;
   if(!url) return FALSE;
   key=(UBYTE *)Agetattr(url,AOURL_Url);
   if(!key || !key[0]) return FALSE;
   for(i=0;i<GO_CSSBODY_SLOTS;i++)
   {  if(g_cssbody[i].key && g_cssbody[i].buf && g_cssbody[i].len>0
      && STRIEQUAL(g_cssbody[i].key,key))
      {  if(buf) *buf=g_cssbody[i].buf;
         if(len) *len=g_cssbody[i].len;
         return TRUE;
      }
   }
   return FALSE;
}

/* TRUE while a kicked sheet still occupies the network pipe.  READY counts
 * as free so the next Assurendocext can start; apply happens on hold release.
 * Do not treat "no Docext node yet" as free — that is still PENDING. */
static BOOL Cssinflight(struct Gocopy *lc)
{  int i;
   if(!lc) return FALSE;
   for(i=0;i<lc->ncss;i++)
   {  struct Gocss *slot=&lc->css[i];
      long st;
      if(!slot->started || slot->applied || slot->failed || !slot->url)
         continue;
      if(slot->body && slot->bodylen>0) continue;
      st=Statedocext(slot->url);
      if(st==DOCEXT_READY) continue;
      if(st==DOCEXT_FAILED)
      {  slot->failed=TRUE;
         continue;
      }
      return TRUE;
   }
   return FALSE;
}

/* Kick at most one Assurendocext.  Two concurrent CSS Httptasks (especially
 * Wikipedia http→https) hard-lock UAE bsdsocket; pipeline instead.
 * If Assure returns with the slot already FAILED (e.g. transient), mark it
 * and try the next sheet in the same call so the hold cannot stall. */
static void Startpendingcss(struct Gocopy *lc)
{  int i;
   void *referer;
   int guard;

   if(!lc) return;
   referer=Docbaseurl(lc);
   for(guard=0;guard<lc->ncss;guard++)
   {  if(Cssinflight(lc)) return;
      for(i=0;i<lc->ncss;i++)
      {  long st;
         UBYTE *body;
         ULONG blen;
         if(lc->css[i].started || !lc->css[i].url) continue;
         body=NULL;
         blen=0;
         if(Recallcssbody(lc->css[i].url,&body,&blen))
         {  lc->css[i].body=body;
            lc->css[i].bodylen=blen;
            lc->css[i].started=TRUE;
            AwebLog("gocopy","CSS start serial n=%d body-cache hit len=%lu href=%s",
               i+1,(unsigned long)blen,
               lc->css[i].href?(char *)lc->css[i].href:"?");
            break; /* not in flight — continue pipeline */
         }
         Assurendocext(lc->css[i].url,referer,lc->frame,lc->copy);
         lc->css[i].started=TRUE;
         AwebLog("gocopy","CSS start serial n=%d href=%s",i+1,
            lc->css[i].href?(char *)lc->css[i].href:"?");
         st=Statedocext(lc->css[i].url);
         /* READY (DOCEXT still holding bytes) and FAILED do not occupy
          * the net pipe — kick the next sheet in this same call. */
         if(st==DOCEXT_FAILED)
         {  lc->css[i].failed=TRUE;
            AwebLog("gocopy","CSS start serial n=%d already failed — next",
               i+1);
            break;
         }
         if(st==DOCEXT_READY)
         {  AwebLog("gocopy","CSS start serial n=%d already ready — next",
               i+1);
            break;
         }
         return; /* PENDING: one in the pipe */
      }
      return; /* nothing left to start */
   }
}

/* Stylesheets must use DOCEXT fetch — text/css maps to the HTML document
 * driver if loaded as AOTP_COPY, which nests a document and crashes. */
static void Ensurecss(struct Gocopy *lc,const char *href)
{  int i;
   UBYTE *base;
   void *url;
   struct Gocss *slot;
   const char *p;

   if(!href || !href[0]) return;
   if(lc->ncss>=GO_CSS_MAX) return;
   /* Foundation Icons is @font-face webfont CSS; we hide fi-* placeholders
    * in the UA sheet and never load the font — skip the 40KB+ fetch/parse. */
   for(p=href;*p;p++)
   {  if(STRNIEQUAL((UBYTE *)p,"foundation-icons",16))
         return;
   }
   /* Register ships a ~572KB main.css.  Even skipping the parse after
    * download still burned SSL + ~572KB Chip; do not start the fetch. */
   for(p=href;*p;p++)
   {  if(STRNIEQUAL((UBYTE *)p,"view/css/main.css",17))
         return;
   }
   for(i=0;i<lc->ncss;i++)
   {  if(lc->css[i].href && STRIEQUAL(lc->css[i].href,href)) return;
   }
   base=Docbasename(lc);
   /* postnr 0 (plain GET) so stylesheets are disk-cached and shared. */
   url=Findurl(base,(UBYTE *)href,0);
   if(!url) return;
   slot=&lc->css[lc->ncss];
   slot->href=Dupstr((UBYTE *)href,-1);
   if(!slot->href) return;
   slot->url=url;
   slot->body=NULL;
   slot->bodylen=0;
   slot->started=FALSE;
   slot->applied=FALSE;
   slot->failed=FALSE;
   lc->ncss++;
   AwebLog("gocopy","CSS register n=%d href=%s",lc->ncss,href);
   /* Start immediately when the pipe is free — do not wait for HTML EOF. */
   Startpendingcss(lc);
   /* Streaming HTML registers sheets before parse finishes.  Restart the
    * hold timer so GO_CSS_WAIT_SECS is measured from the last new sheet,
    * not from the first mid-stream registration. */
   if(lc->css_hold && lc->csstimer)
      Stopcsstimer(lc);
}

static void Registerscript(struct Gocopy *lc,const char *src);
static int Startpendingscripts(struct Gocopy *lc);
static int Cachescriptbodies(struct Gocopy *lc);
static int Countscriptbodies(struct Gocopy *lc);

/* Serve cached Goscript.body, else Peek Assurendocext (Acid3 / detect.js). */
static int Go_net_script_fetch(void *userdata,const char *url,
   char **out_bytes,ULONG *out_len)
{  struct Gocopy *lc=(struct Gocopy *)userdata;
   void *u=NULL;
   UBYTE *buf;
   ULONG n=0;
   ULONG j;
   char *copy;
   int i;
   int slot;
   UBYTE *abs;
   long st;

   if(out_bytes) *out_bytes=NULL;
   if(out_len) *out_len=0;
   if(!url || !url[0]) return -1;
   slot=-1;
   if(lc)
   {  Cachescriptbodies(lc);
      for(i=0;i<lc->nscripts;i++)
      {  if(!lc->scripts[i].url && !lc->scripts[i].src) continue;
         abs=NULL;
         if(lc->scripts[i].url)
            abs=(UBYTE *)Agetattr(lc->scripts[i].url,AOURL_Url);
         if((abs && STRIEQUAL(abs,(UBYTE *)url))
            || (lc->scripts[i].src && lc->scripts[i].src[0]
                && strstr(url,(char *)lc->scripts[i].src)!=NULL))
         {  slot=i;
            u=lc->scripts[i].url;
            break;
         }
      }
      /* Prefer the owned cache — Docext may already be gone. */
      if(slot>=0 && lc->scripts[slot].body && lc->scripts[slot].bodylen>0)
      {  n=lc->scripts[slot].bodylen;
         copy=(char *)GoAlloc(n+1,FALSE);
         if(!copy) return -1;
         for(j=0;j<n;j++) copy[j]=(char)lc->scripts[slot].body[j];
         copy[n]='\0';
         if(out_bytes) *out_bytes=copy;
         if(out_len) *out_len=n;
         return 0;
      }
      if(slot>=0 && lc->scripts[slot].failed)
      {  copy=(char *)GoAlloc(1,FALSE);
         if(!copy) return -1;
         copy[0]='\0';
         if(out_bytes) *out_bytes=copy;
         if(out_len) *out_len=0;
         return 0;
      }
   }
   if(!u)
      u=Findurl(NULL,(UBYTE *)url,0);
   if(!u) return -1;
   st=Statedocext(u);
   if(st==DOCEXT_FAILED)
   {  if(slot>=0) lc->scripts[slot].failed=TRUE;
      copy=(char *)GoAlloc(1,FALSE);
      if(!copy) return -1;
      copy[0]='\0';
      if(out_bytes) *out_bytes=copy;
      if(out_len) *out_len=0;
      AwebLog("js","script fetch FAILED src=%s",url);
      return 0;
   }
   if(st!=DOCEXT_READY)
   {  if(lc)
      {  Registerscript(lc,url);
         Startpendingscripts(lc);
         /* One line per blocking miss — Pollsubres used to spam hundreds. */
         if(slot<0 || !lc->scripts[slot].started)
            AwebLog("js","script fetch miss — Assurendocext src=%s",url);
      }
      return -1;
   }
   buf=Peekdocextlen(u,&n);
   if(!buf || n==0) return -1;
   /* Also stash into the slot so later retries survive Docext reclaim. */
   if(lc && slot>=0 && !lc->scripts[slot].body)
   {  UBYTE *stash;
      stash=(UBYTE *)ALLOCTYPE(UBYTE,n+1,MEMF_PUBLIC);
      if(stash)
      {  for(j=0;j<n;j++) stash[j]=buf[j];
         stash[n]='\0';
         lc->scripts[slot].body=stash;
         lc->scripts[slot].bodylen=n;
      }
   }
   /* Realm sys_free's this — must be GoAlloc, not ALLOCTYPE. */
   copy=(char *)GoAlloc(n+1,FALSE);
   if(!copy) return -1;
   for(j=0;j<n;j++) copy[j]=(char)buf[j];
   copy[n]='\0';
   if(out_bytes) *out_bytes=copy;
   if(out_len) *out_len=n;
   return 0;
}

/* Bridge QuickJS window.alert/confirm to the same Syncrequest as awebjs. */
static void Go_js_alert(void *userdata,const char *message)
{  (void)userdata;
   AwebJsAlert(message);
}

static int Go_js_confirm(void *userdata,const char *message)
{  (void)userdata;
   return AwebJsConfirm(message)?1:0;
}

static void Go_install_js_dialogs(void)
{  GoSetAlertFns(Go_js_alert,Go_js_confirm,NULL);
}

/* Pull READY Docext bytes into Goscript.body before the Docext is reclaimed. */
static int Cachescriptbodies(struct Gocopy *lc)
{  int i;
   int got;
   long st;
   UBYTE *buf;
   ULONG len;
   ULONG j;
   UBYTE *copy;

   if(!lc) return 0;
   got=0;
   for(i=0;i<lc->nscripts;i++)
   {  if(!lc->scripts[i].url || lc->scripts[i].body) continue;
      if(lc->scripts[i].failed) continue;
      st=Statedocext(lc->scripts[i].url);
      if(st==DOCEXT_FAILED)
      {  lc->scripts[i].failed=TRUE;
         continue;
      }
      if(st!=DOCEXT_READY) continue;
      buf=Peekdocextlen(lc->scripts[i].url,&len);
      if(!buf || len==0) continue;
      copy=(UBYTE *)ALLOCTYPE(UBYTE,len+1,MEMF_PUBLIC);
      if(!copy) continue;
      for(j=0;j<len;j++) copy[j]=buf[j];
      copy[len]='\0';
      lc->scripts[i].body=copy;
      lc->scripts[i].bodylen=len;
      got++;
      AwebLog("js","script cache READY len=%lu src=%s",
         (unsigned long)len,
         lc->scripts[i].src?(char *)lc->scripts[i].src:"?");
   }
   return got;
}

static int Countscriptbodies(struct Gocopy *lc)
{  int i;
   int n;

   if(!lc) return 0;
   n=0;
   for(i=0;i<lc->nscripts;i++)
   {  if(lc->scripts[i].body) n++;
   }
   return n;
}

/* Start Assurendocext for uncached scripts; cache any that are READY.
 * Returns how many bodies were newly copied this call (for GoRetry gating). */
static int Startpendingscripts(struct Gocopy *lc)
{  int i;
   void *referer;
   long st;
   ULONG bytes;

   if(!lc) return 0;
   referer=Docbaseurl(lc);
   /* One-shot: Docext reclaimed after READY but before we cached — clear
    * started once so Assurendocext runs again.  Never loop (refetch_tried).
    * Only for scripts that precede a already-cached sibling (lost early
    * polyfill); never restart the still-downloading tail (kevlar). */
   if(lc->js_scripts_started)
   {  for(i=0;i<lc->nscripts;i++)
      {  int j;
         int later_cached;

         if(!lc->scripts[i].url || lc->scripts[i].body
            || lc->scripts[i].failed || !lc->scripts[i].started
            || lc->scripts[i].refetch_tried)
            continue;
         later_cached=0;
         for(j=i+1;j<lc->nscripts;j++)
         {  if(lc->scripts[j].body) later_cached=1;
         }
         if(!later_cached) continue;
         st=Statedocext(lc->scripts[i].url);
         bytes=Docextbytecount(lc->scripts[i].url);
         if(st==DOCEXT_READY || bytes>0) continue;
         if(st==DOCEXT_FAILED)
         {  lc->scripts[i].failed=TRUE;
            continue;
         }
         lc->scripts[i].started=FALSE;
         lc->scripts[i].refetch_tried=TRUE;
         AwebLog("js","script Assurendocext retry-once src=%s",
            lc->scripts[i].src?(char *)lc->scripts[i].src:"?");
      }
   }
   for(i=0;i<lc->nscripts;i++)
   {  if(lc->scripts[i].body) continue; /* already cached — no re-fetch */
      if(lc->scripts[i].failed) continue;
      if(lc->scripts[i].started || !lc->scripts[i].url) continue;
      Assurendocext(lc->scripts[i].url,referer,lc->frame,lc->copy);
      lc->scripts[i].started=TRUE;
      AwebLog("js","script Assurendocext src=%s",
         lc->scripts[i].src?(char *)lc->scripts[i].src:"?");
   }
   return Cachescriptbodies(lc);
}

static BOOL Scriptsready(struct Gocopy *lc)
{  int i;
   long st;
   if(!lc) return TRUE;
   Cachescriptbodies(lc);
   for(i=0;i<lc->nscripts;i++)
   {  if(!lc->scripts[i].url) continue;
      if(lc->scripts[i].body) continue; /* cached = ready for eval */
      if(lc->scripts[i].failed) continue;
      if(!lc->scripts[i].started) return FALSE;
      st=Statedocext(lc->scripts[i].url);
      if(st==DOCEXT_PENDING) return FALSE;
      if(st==DOCEXT_FAILED) lc->scripts[i].failed=TRUE;
   }
   return TRUE;
}

/* Log which Assurendocext URL is still holding progressive script eval.
 * Rate-limited to byte-count changes so Pollsubres stays quiet. */
static void Logscriptwait(struct Gocopy *lc)
{  int i;
   long st;
   ULONG bytes;
   ULONG block_bytes;
   const char *block_src;
   int pending;
   int ready;
   int failed;

   if(!lc || !lc->js_script_hold) return;
   pending=0;
   ready=0;
   failed=0;
   block_bytes=0;
   block_src=NULL;
   for(i=0;i<lc->nscripts;i++)
   {  if(!lc->scripts[i].url) continue;
      if(lc->scripts[i].body)
      {  ready++;
         continue;
      }
      if(lc->scripts[i].failed)
      {  failed++;
         continue;
      }
      st=Statedocext(lc->scripts[i].url);
      bytes=Docextbytecount(lc->scripts[i].url);
      if(st==DOCEXT_PENDING || (st!=DOCEXT_READY && st!=DOCEXT_FAILED))
      {  pending++;
         if(!block_src)
         {  block_src=lc->scripts[i].src?(char *)lc->scripts[i].src:"?";
            block_bytes=bytes;
         }
      }
      else if(st==DOCEXT_READY) ready++;
      else
      {  failed++;
         lc->scripts[i].failed=TRUE;
      }
   }
   if(pending==0)
   {  if(lc->js_hold_log_bytes!=0 || ready>0)
         AwebLog("js","script hold clear ready=%d failed=%d n=%d",
            ready,failed,lc->nscripts);
      lc->js_hold_log_bytes=0;
      return;
   }
   if(block_bytes==lc->js_hold_log_bytes && lc->js_hold_log_bytes!=0)
      return;
   lc->js_hold_log_bytes=block_bytes;
   AwebLog("js","script hold pending=%d ready=%d failed=%d bytes=%lu src=%s",
      pending,ready,failed,(unsigned long)block_bytes,
      block_src?block_src:"?");
}

static void Registerscript(struct Gocopy *lc,const char *src)
{  int i;
   UBYTE *base;
   void *url;
   struct Goscript *slot;

   if(!lc || !src || !src[0]) return;
   if(lc->nscripts>=GO_SCRIPT_MAX) return;
   for(i=0;i<lc->nscripts;i++)
   {  if(lc->scripts[i].src && STRIEQUAL(lc->scripts[i].src,(UBYTE *)src))
         return;
   }
   base=Docbasename(lc);
   url=Findurl(base,(UBYTE *)src,0);
   if(!url) return;
   slot=&lc->scripts[lc->nscripts];
   slot->src=Dupstr((UBYTE *)src,-1);
   if(!slot->src) return;
   slot->url=url;
   slot->body=NULL;
   slot->bodylen=0;
   slot->started=FALSE;
   slot->failed=FALSE;
   slot->refetch_tried=FALSE;
   lc->nscripts++;
   AwebLog("js","script register n=%d src=%s",lc->nscripts,src);
}

static void Syncscripts(struct Gocopy *lc,GoDoc *doc)
{  const char *urls[GO_SCRIPT_MAX];
   int n,i;
   if(!lc || !doc) return;
   n=GoScriptSrcUrls(doc,urls,GO_SCRIPT_MAX);
   for(i=0;i<n;i++)
      Registerscript(lc,urls[i]);
   Startpendingscripts(lc);
}

static void Synccss(struct Gocopy *lc)
{  const char *urls[GO_CSS_MAX];
   int n,i;
   if(!lc->ldoc) return;
   n=GoStylesheetUrls(lc->ldoc,urls,GO_CSS_MAX);
   for(i=0;i<n;i++) Ensurecss(lc,urls[i]);
}

static BOOL Copyisready(void *copy)
{  void *drv;
   if(!copy) return FALSE;
   drv=(void *)Agetattr(copy,AOCPY_Driver);
   if(!drv) return FALSE;
   return (BOOL)Agetattr(drv,AOCDV_Ready);
}

/* TRUE when a sheet is fetched and waiting for GoAddLinkStylesheet. */
static BOOL Cssslotready(struct Gocss *slot)
{  UBYTE *buf;
   ULONG len;
   if(!slot || slot->applied || slot->failed || !slot->url) return FALSE;
   if(slot->body && slot->bodylen>0) return TRUE;
   if(Statedocext(slot->url)!=DOCEXT_READY) return FALSE;
   buf=Peekdocextlen(slot->url,&len);
   return (BOOL)(buf!=NULL && len>0);
}

/* Pull ready CSS text into the Go engine when new sheets arrive.
 * Stops after GO_CSS_APPLY_MAX bytes so a site like apple.com cannot stall
 * the UI thread parsing every pending sheet in one go.
 * Refuses to run until allow_css_apply (set when the CSS fetch hold ends,
 * before the first layout — applying after paint caused FOUC).
 *
 * Bootstrap on developer.amigaos3.net is ~120KB: after a small Drupal sheet
 * uses part of the budget, that large sheet used to be skipped with
 * subres_dirty cleared and never retried (CDN already EOF → no Changedchild).
 * Leftover ready sheets keep subres_dirty so Rendergo's drain loop continues;
 * a Changedchild poke is only used when we are not already inside that
 * Updatecopy (frame_dirty clear). */
/*
 * Acid3 empty.css is served as text/html with an embedded h1{color:red}.
 * Applying it as CSS turns the title red — classic "ignored stylesheet"
 * failure.  Match classic html.c: only text/css (or missing type) applies.
 * Also sniff obvious HTML payloads when the server omits Content-Type.
 */
static BOOL Csspayloadok(void *url,UBYTE *buf,ULONG len)
{  UBYTE *ctype;
   ULONG i;
   if(url)
   {  ctype=(UBYTE *)Agetattr(url,AOURL_Contenttype);
      if(ctype && ctype[0])
      {  if(strnicmp((char *)ctype,"text/css",8)==0)
            return TRUE;
         /* charset parameters: "text/css; charset=utf-8" */
         if(strnicmp((char *)ctype,"text/css;",9)==0)
            return TRUE;
         AwebLog("gocopy","CSS reject mime=%s",ctype);
         return FALSE;
      }
   }
   if(!buf || len==0) return FALSE;
   i=0;
   while(i<len && (buf[i]==' ' || buf[i]=='\t' || buf[i]=='\r' || buf[i]=='\n'))
      i++;
   if(i+5<=len && buf[i]=='<' &&
      (strnicmp((char *)buf+i,"<!doc",5)==0 ||
       strnicmp((char *)buf+i,"<html",5)==0 ||
       strnicmp((char *)buf+i,"<head",5)==0 ||
       strnicmp((char *)buf+i,"<!--",4)==0))
   {  AwebLog("gocopy","CSS reject html-sniff len=%lu",(unsigned long)len);
      return FALSE;
   }
   return TRUE;
}

/* Parse one stylesheet into the Go document.  Keep the DOCEXT body so a
 * later page can Assurendocext-hit the same URL without a stuck reload. */
static BOOL Applyonecss(struct Gocopy *lc,struct Gocss *slot,ULONG len,
   UBYTE *buf)
{  ULONG t0s,t0m,ms;
   if(!slot || !buf || len==0) return FALSE;
   if(!Csspayloadok(slot->url,buf,len))
   {  slot->failed=TRUE;
      if(slot->url) Releasedocextbuf(slot->url);
      AwebLog("gocopy","CSS apply SKIP href=%s len=%lu",
         slot->href?(char *)slot->href:"?",(unsigned long)len);
      return FALSE;
   }
   t0s=0;
   t0m=0;
   GoProfStamp(&t0s,&t0m);
   AwebLog("gocopy","CSS apply START href=%s len=%lu",
      slot->href?(char *)slot->href:"?",(unsigned long)len);
   if(!GoAddLinkStylesheet(lc->ldoc,(const char *)slot->href,
      (const char *)buf,len))
   {  ms=GoProfElapsedMs(t0s,t0m);
      AwebLog("gocopy","CSS apply FAIL href=%s len=%lu ms=%lu",
         slot->href?(char *)slot->href:"?",(unsigned long)len,
         (unsigned long)ms);
      return FALSE;
   }
   slot->applied=TRUE;
   ms=GoProfElapsedMs(t0s,t0m);
   AwebLog("gocopy","CSS apply OK href=%s len=%lu ms=%lu",
      slot->href?(char *)slot->href:"?",(unsigned long)len,
      (unsigned long)ms);
   Remembercssbody(slot->url,buf,len);
   /* Keep the DOCEXT body when present — body-cache covers the next page
    * even if Flushsource later drops the Docext driver. */
   return TRUE;
}

static BOOL ApplyreadyCss(struct Gocopy *lc)
{  int i;
   BOOL changed=FALSE;
   BOOL deferred=FALSE;
   ULONG budget=GO_CSS_APPLY_MAX;
   if(!lc->allow_css_apply || !lc->ldoc) return FALSE;

   for(i=0;i<lc->ncss;i++)
   {  UBYTE *buf;
      ULONG len;
      struct Gocss *slot=&lc->css[i];
      if(slot->applied || slot->failed || !slot->url) continue;
      if(!slot->started)
      {  /* Pipeline: kick the next sheet only when none are in flight. */
         Startpendingcss(lc);
         continue;
      }
      if(Statedocext(slot->url)==DOCEXT_FAILED && !(slot->body && slot->bodylen))
      {  slot->failed=TRUE;
         Startpendingcss(lc);
         continue;
      }
      if(slot->body && slot->bodylen>0)
      {  buf=slot->body;
         len=slot->bodylen;
      }
      else
      {  buf=Peekdocextlen(slot->url,&len);
         /* Started but no bytes yet: keep waiting. */
         if(!buf || len==0)
         {  Startpendingcss(lc);
            continue;
         }
      }
      /* Defer additional ready sheets once this pass has work, so a
       * multi-hundred-KB page does not parse every sheet in one frame. */
      if(changed && len>budget)
      {  deferred=TRUE;
         break;
      }
      if(Applyonecss(lc,slot,len,buf))
      {  changed=TRUE;
         /* Free the CSS net slot so the next queued sheet can start. */
         Startpendingcss(lc);
         if(len>=budget)
         {  int j;
            for(j=i+1;j<lc->ncss;j++)
               if(Cssslotready(&lc->css[j])) { deferred=TRUE; break; }
            break;
         }
         budget-=len;
      }
      else if(slot->failed)
      {  /* Rejected MIME / HTML sniff (Acid3 empty.css) — free the slot. */
         Startpendingcss(lc);
      }
      else
      {  deferred=TRUE;
         break;
      }
   }
   if(deferred)
   {  /* Rendergo loops on subres_dirty; poke only if no Updatecopy is
       * already in flight for us (otherwise the poke is coalesced and
       * Pollsubres clearing frame_dirty leaves nothing to retry). */
      lc->subres_dirty=TRUE;
      if(!lc->frame_dirty && lc->frame && lc->copy)
      {  lc->frame_dirty=TRUE;
         Asetattrs(lc->frame,AOBJ_Changedchild,lc->copy,TAG_END);
      }
   }
   return changed;
}

/* TRUE while a known <link> stylesheet fetch is still in flight.  Ready-but-
 * unparsed sheets do not count: the hold waits on HTTP, then DrainreadyCss
 * parses before the first layout. */
static BOOL Cssfetchpending(struct Gocopy *lc)
{  int i;
   for(i=0;i<lc->ncss;i++)
   {  struct Gocss *slot=&lc->css[i];
      long st;
      if(slot->applied || slot->failed || !slot->url) continue;
      /* Queued behind the single in-flight sheet still counts as pending. */
      if(!slot->started) return TRUE;
      if(slot->body && slot->bodylen>0) continue;
      st=Statedocext(slot->url);
      if(st==DOCEXT_READY)
         continue; /* bytes ready — DrainreadyCss will apply on RELEASE */
      if(st==DOCEXT_FAILED)
      {  slot->failed=TRUE;
         continue;
      }
      /* PENDING (in flight or Auload not yet attached a Docext). */
      return TRUE;
   }
   return FALSE;
}

/* Parse every ready author sheet (budget-sliced) before the first layout so
 * the first paint is already styled — no FOUC flash of UA-only layout. */
static void DrainreadyCss(struct Gocopy *lc)
{  int pass;
   if(!lc->ldoc) return;
   AwebLog("gocopy","DrainreadyCss enter ncss=%d",lc->ncss);
   lc->allow_css_apply=TRUE;
   for(pass=0;pass<GO_CSS_DRAIN_PASSES;pass++)
   {  BOOL changed;
      BOOL ready_left;
      int i;
      lc->subres_dirty=FALSE;
      changed=ApplyreadyCss(lc);
      ready_left=FALSE;
      for(i=0;i<lc->ncss;i++)
      {  if(Cssslotready(&lc->css[i]))
         {  ready_left=TRUE;
            break;
         }
      }
      AwebLog("gocopy","DrainreadyCss pass=%d changed=%d ready_left=%d",
         pass,changed?1:0,ready_left?1:0);
      if(!ready_left)
         break;
      /* Ready sheet left but this pass applied nothing — OOM retry later. */
      if(!changed)
      {  lc->subres_dirty=TRUE;
         break;
      }
   }
   AwebLog("gocopy","DrainreadyCss done");
}

/* The first layout of a page waits while known <link> stylesheet *fetches*
 * are still in flight.  When the hold ends, arrived sheets are parsed
 * immediately (DrainreadyCss) so Relayoutkeepdoc is not an unstyled FOUC.
 * Returns TRUE while layout must still wait. */
static BOOL Cssgated(struct Gocopy *lc)
{  if(!lc->css_hold) return FALSE;
   if(lc->ldoc)
   {  /* Advance the one-at-a-time CSS pipe while paint is held — otherwise
       * a READY first sheet would block forever (DrainreadyCss only runs
       * on RELEASE, and Pollsubres is gated on allow_css_apply). */
      Startpendingcss(lc);
      if(Cssfetchpending(lc))
      {        if(!lc->csstimer)
         {  lc->csstimer=Anewobject(AOTP_TIMER,
               AOBJ_Target,lc,
               AOBJ_Map,mapcsstimer,
               AOTIM_Waitseconds,GO_CSS_WAIT_SECS,
               TAG_END);
            AwebLog("gocopy","Cssgated HOLD pending ncss=%d timer=%p waitsecs=%d",
               lc->ncss,lc->csstimer,GO_CSS_WAIT_SECS);
         }
         /* Without a timer nothing could end the hold: draw now. */
         if(lc->csstimer) return TRUE;
      }
   }
   AwebLog("gocopy","Cssgated RELEASE ncss=%d",lc->ncss);
   lc->css_hold=FALSE;
   Stopcsstimer(lc);
   DrainreadyCss(lc);
   /* DrainreadyCss clears subres_dirty; keep the script-hold drain alive. */
   if(lc->js_script_hold) lc->subres_dirty=TRUE;
   return FALSE;
}

/* The CSS hold timer ran out: parse whatever has arrived, then layout.
 * Runs inside the timer's own update, so the (now idle) timer object is
 * left for Freedoc to dispose — do not Adisposeobject it here.
 * Late-arriving sheets still apply via Pollsubres (subres_dirty). */
static void Csstimeout(struct Gocopy *lc)
{  LONG w,h;
   int pending,i;
   AwebLog("paint","Csstimeout ENTER hold=%d ncss=%d",
      lc->css_hold?1:0,lc->ncss);
   if(!lc->css_hold) return;
   lc->css_hold=FALSE;
   pending=0;
   for(i=0;i<lc->ncss;i++)
   {  if(!lc->css[i].applied && !lc->css[i].failed && lc->css[i].url
         && Statedocext(lc->css[i].url)==DOCEXT_PENDING)
         pending++;
   }
   AwebLog("paint","Csstimeout ncss=%d pending=%d",lc->ncss,pending);
   w=lc->layout_w;
   h=lc->layout_h;
   if(w<1 && lc->frame) w=(LONG)Agetattr(lc->frame,AOBJ_Width);
   if(h<1 && lc->frame) h=(LONG)Agetattr(lc->frame,AOBJ_Height);
   if(w<1) w=640;
   if(h<1) h=480;
   AwebLog("paint","Csstimeout DrainreadyCss...");
   DrainreadyCss(lc);
   AwebLog("paint","Csstimeout Relayoutkeepdoc...");
   if(lc->ldoc)
      Relayoutkeepdoc(lc,w,h);
   AwebLog("paint","Csstimeout Startpendingcss/imgs...");
   /* Hold is over — start deferred images even while CSS Httptasks are still
    * stuck on TLS (common for http→https redirects under UAE). */
   Startpendingcss(lc);
   Startpendingimgs(lc);
   /* Images / late CSS / held scripts may still be in flight. */
   lc->subres_dirty=TRUE;
   if(lc->js_script_hold)
      Pollsubres(lc,w,h);
   if(lc->frame && lc->copy)
   {  lc->frame_dirty=TRUE;
      Asetattrs(lc->frame,AOBJ_Changedchild,lc->copy,TAG_END);
      /* Relayoutkeepdoc built paint; schedule Updatecopy so Rendergo runs
       * (frame Changedchild does not set updateframes by itself). */
      Changedlayout();
   }
   AwebLog("paint","Csstimeout LEAVE");
}

/* Ready image still waiting for a real bitmap size push into Go. */
static BOOL Imgsneedsize(struct Gocopy *lc)
{  int i;
   for(i=0;i<lc->nimgs;i++)
   {  struct Goimg *slot=&lc->imgs[i];
      if(!slot->copy || slot->nosize) continue;
      if(Copyisready(slot->copy) && !slot->sized)
         return TRUE;
   }
   return FALSE;
}

/* When an image COPY reports size, push intrinsic size into Go and relayout.
 * Use the imgsource's natural bitmap only — never Element aow/aoh (may still
 * be the 48×48 layout placeholder from Drawreplaced).  Locking sized on that
 * placeholder made landingpage_0.png / autodocs banners stay tiny forever. */
static BOOL Syncimgsizes(struct Gocopy *lc)
{  int i;
   BOOL changed=FALSE;
   for(i=0;i<lc->nimgs;i++)
   {  struct Goimg *slot=&lc->imgs[i];
      void *drv;
      struct Imgsource *ims;
      LONG w,h,nw,nh;
      if(!slot->copy) continue;
      if(!Copyisready(slot->copy)) continue;
      /* OpenMoji / CSS background-image: paint box is final (GOIF_NOSIZE).
       * Do NOT report changed — that forced Relayoutfast (multi-second) on
       * every Vector icon decode and killed the Amiga emulator on en.wiki.
       * Changedchild already schedules Updatecopy → Paintgo, which blits
       * the ready COPY into the existing layout box. */
      if(slot->nosize)
      {  slot->sized=TRUE;
         continue;
      }
      drv=(void *)Agetattr(slot->copy,AOCPY_Driver);
      ims=NULL;
      nw=nh=0;
      if(drv)
         ims=(struct Imgsource *)Agetattr(drv,AOCDV_Sourcedriver);
      /* Wait for the real decode — do not invent size from the Element. */
      if(!ims || !ims->bitmap || ims->width<1 || ims->height<1)
         continue;
      nw=ims->width;
      nh=ims->height;

      w=nw;
      h=nh;
      if(slot->author_w>0 && slot->author_h>0)
      {  w=slot->author_w;
         h=slot->author_h;
      }
      else if(slot->author_w>0)
      {  w=slot->author_w;
         h=nh*slot->author_w/nw;
         if(h<1) h=1;
      }
      else if(slot->author_h>0)
      {  h=slot->author_h;
         w=nw*slot->author_h/nh;
         if(w<1) w=1;
      }

      /* Re-push if a prior pass locked the wrong size, or first time. */
      if(slot->sized && slot->iw==w && slot->ih==h)
         continue;
      slot->iw=w;
      slot->ih=h;
      if(GoSetReplacedSize(lc->ldoc,slot->node_id,w,h) || !slot->sized)
         changed=TRUE;
      slot->sized=TRUE;
   }
   return changed;
}

/* Publish content size to the frame scrollers (not just the viewport). */
static void Publishsize(struct Gocopy *lc,LONG viewport_w,LONG viewport_h)
{  LONG cw,ch,i;
   cw=GoContentWidth(lc->ldoc);
   ch=GoContentHeight(lc->ldoc);
   if(cw<viewport_w) cw=viewport_w;
   if(ch<viewport_h) ch=viewport_h;
   /* Height only: burger collapse can extend paint before root->h settles.
    * Do not widen from paint items — Acid3 abspos / clipped ink still report
    * full it->x+it->w, so every Jsrelayoutpaint opened a horizontal scroller
    * (doc~651 vs view 614) and Scrollframe jumped left=37 then snapped back. */
   for(i=0;i<lc->paint.n;i++)
   {  GoItem *it=&lc->paint.items[i];
      LONG b;
      b=it->y+it->h;
      if((it->flags&GOIF_CLIPPED)!=0)
         b=it->clip_y+it->clip_h;
      if(b>ch) ch=b;
   }
   lc->cdv.aow=cw;
   lc->cdv.aoh=ch;
   /* Keep the owning AOTP_COPY Element in sync so fr->doch updates even
    * when the next Alayout is deferred or skipped. */
   if(lc->copy)
   {  Asetattrs(lc->copy,
         AOBJ_Width,cw,
         AOBJ_Height,ch,
         TAG_END);
   }
}

static BOOL Relayoutkeepdoc(struct Gocopy *lc,LONG width,LONG height)
{  int pass;
   ULONG t0s,t0m;
   ULONG tlayout;
   ULONG tpaint;
   LONG lastn;

   t0s=0;
   t0m=0;
   tlayout=0;
   tpaint=0;
   lastn=0;
   if(!lc->ldoc) return FALSE;
   if(width<64) width=64;
   if(height<64) height=64;
   if(httpdebug) GoProfStamp(&t0s,&t0m);
   AwebLog("paint","Relayoutkeepdoc ENTER %ldx%ld",width,height);
   /* Pass 0 lays out with stored/estimated intrinsics.  Syncimgs may bind a
    * already-decoded COPY (autodocs subpage after the index cached the
    * banner); Syncimgsizes then writes the real intrinsic.  Syncforms may
    * measure gadgets.  Further passes pick up those sizes so %-width images
    * and adjacent submit buttons are not stuck at placeholders.
    *
    * Never Freepaint before GoLayout/GoBuildPaint succeed: a failed restyle
    * after late CSS (article pages pulling Bootstrap from the parse cache
    * under memory pressure) used to leave an empty display list and a blank
    * white screen while ready stayed TRUE. */
   for(pass=0;pass<3;pass++)
   {  BOOL sizechg;
      GoPaint newport;
      ULONG tas,tam;
      ULONG tbs,tbm;
      ULONG pms;

      newport.items=NULL;
      newport.n=0;
      newport.width=0;
      newport.height=0;
      Syncvisited(lc);
      GoProfStamp(&tas,&tam);
      AwebLog("paint","Relayoutkeepdoc GoLayout pass=%d...",pass);
      if(!GoLayout(lc->ldoc,width,height))
      {  AwebLog("paint","Relayoutkeepdoc GoLayout FAIL pass=%d",pass);
         return FALSE; /* keep previous paint */
      }
      pms=GoProfElapsedMs(tas,tam);
      if(httpdebug) tlayout+=pms;
      AwebLog("paint","Relayoutkeepdoc GoLayout done pass=%d ms=%lu",
         pass,(unsigned long)pms);
      GoProfStamp(&tbs,&tbm);
      AwebLog("paint","Relayoutkeepdoc GoBuildPaint pass=%d...",pass);
      if(!GoBuildPaint(lc->ldoc,&newport))
      {  AwebLog("paint","Relayoutkeepdoc GoBuildPaint FAIL pass=%d",pass);
         return FALSE; /* newport empty; previous paint intact */
      }
      pms=GoProfElapsedMs(tbs,tbm);
      if(httpdebug) tpaint+=pms;
      AwebLog("paint","Relayoutkeepdoc GoBuildPaint done pass=%d ms=%lu",
         pass,(unsigned long)pms);
      Freepaint(lc);
      lc->paint=newport;
      lastn=lc->paint.n;
   lc->layout_w=width;
   lc->layout_h=height;
      Publishsize(lc,width,height);
   lc->ready=TRUE;
      Syncimgs(lc);
      sizechg=Syncimgsizes(lc);
      if(Syncforms(lc)) sizechg=TRUE;
      Synciframes(lc);
      if(!sizechg || pass==2)
         break;
   }
   Syncframebg(lc);
   if(httpdebug)
   {  AwebLog("paint",
         "Relayoutkeepdoc %ldx%ld passes=%d items=%ld layout=%lums build=%lums total=%lums",
         width,height,pass+1,lastn,
         (unsigned long)tlayout,(unsigned long)tpaint,
         (unsigned long)GoProfElapsedMs(t0s,t0m));
   }
   return TRUE;
}

/* One layout+paint pass for interactive toggles (burger menu).  Skips the
 * image/form size-retry loop — those sizes are already in the GoDoc map. */
static BOOL Relayoutfast(struct Gocopy *lc,LONG width,LONG height,BOOL restyle)
{  GoPaint newport;
   ULONG t0s,t0m;
   ULONG tlayout;
   ULONG tpaint;

   t0s=0;
   t0m=0;
   tlayout=0;
   tpaint=0;
   if(!lc->ldoc) return FALSE;
   if(width<64) width=64;
   if(height<64) height=64;
   if(httpdebug) GoProfStamp(&t0s,&t0m);
   newport.items=NULL;
   newport.n=0;
   newport.width=0;
   newport.height=0;
   Syncvisited(lc);
   {  ULONG tas,tam;
      BOOL ok;
      if(httpdebug) GoProfStamp(&tas,&tam);
      else { tas=0; tam=0; }
      /* restyle: dirty cascade + incremental layout.  Else keep
       * styles/boxes and re-run layout_document_incremental (images).
       * Display-changing toggles (burger) call GoLayout separately. */
      if(restyle)
         ok=GoLayoutDirty(lc->ldoc,width,height);
      else
         ok=GoLayoutIntrinsic(lc->ldoc,width,height);
      if(!ok)
         return FALSE;
      if(httpdebug) tlayout=GoProfElapsedMs(tas,tam);
   }
   {  ULONG tbs,tbm;
      if(httpdebug) GoProfStamp(&tbs,&tbm);
      else { tbs=0; tbm=0; }
      if(!GoBuildPaint(lc->ldoc,&newport))
         return FALSE;
      if(httpdebug) tpaint=GoProfElapsedMs(tbs,tbm);
   }
   Freepaint(lc);
   lc->paint=newport;
   lc->layout_w=width;
   lc->layout_h=height;
   /* GoBuildPaint is scroll 0 — force sticky rebuild on next Paintgo. */
   lc->paint_scroll=-1;
   Publishsize(lc,width,height);
   lc->ready=TRUE;
   Syncimgs(lc);
   (void)Syncforms(lc);
   Synciframes(lc);
   Syncframebg(lc);
   if(httpdebug)
   {  AwebLog("paint",
         "Relayoutfast %ldx%ld items=%ld layout=%lums build=%lums total=%lums restyle=%d",
         width,height,lc->paint.n,
         (unsigned long)tlayout,(unsigned long)tpaint,
         (unsigned long)GoProfElapsedMs(t0s,t0m),restyle?1:0);
   }
   return TRUE;
}

/* Apply late CSS / image sizes during Measure/Layout/Render only.
 * Returns TRUE if layout geometry changed (caller may need scrollbar update).
 * Image-only size updates use Relayoutfast — full Relayoutkeepdoc per WebP
 * arrival on busy websites (50+ concurrent) locked/crashed OS3. */
static BOOL Tryrunheldscripts(struct Gocopy *lc,LONG width,LONG height)
{  LONG njs;
   LONG fired;
   BOOL dirty;
   LONG h;
   const char *why;
   BOOL still;
   int got;

   if(!lc || !lc->js_script_hold || !lc->ldoc) return FALSE;
   njs=0;
   /* Startpendingscripts both Assures and caches; its return is the only
    * reliable "new bodies" signal — a follow-up Cachescriptbodies is always 0. */
   got=Startpendingscripts(lc);
   Logscriptwait(lc);
   GoSetResourceFetch(Go_net_script_fetch,lc);
   Go_install_js_dialogs();
   {  UBYTE *pageurl=Docbasename(lc);
      if(pageurl && pageurl[0])
         GoSetDocumentUrl(lc->ldoc,(const char *)pageurl);
   }
   Qjsdebug_sync((struct Awindow *)lc->win);
   /* Progressive: first call creates the realm and runs a ready prefix;
    * later polls re-walk via GoRetryPendingScripts (NF_SCRIPT_EXECUTED).
    * While Assurendocext has nothing new, skip the DOM walk — a YouTube
    * re-walk every Paintgo/scroll while kevlar downloads freezes input. */
   if(!lc->js_scripts_started)
   {  njs=GoRunScripts(lc->ldoc);
      lc->js_scripts_started=TRUE;
      lc->js_cached_seen=Countscriptbodies(lc);
      if(njs==GORUNSCRIPTS_NOENGINE)
      {  why=qjs_realm_last_error();
         if(!why || !why[0]) why="unavailable";
         AwebLog("js","GoRunScripts (held): %s",why);
         lc->js_script_hold=FALSE;
         return FALSE;
      }
      if(httpdebug)
         AwebLog("js","GoRunScripts (held progressive) evaluated %ld",njs);
   }
   else if(got<=0 && Countscriptbodies(lc)<=lc->js_cached_seen
           && !GoJsScriptsSlicePaused(lc->ldoc)
           && !Scriptsready(lc))
   {  /* Blocking miss still in flight — wait for READY/cache. */
      return FALSE;
   }
   else
   {  njs=GoRetryPendingScripts(lc->ldoc);
      lc->js_cached_seen=Countscriptbodies(lc);
      if(njs>0 && httpdebug)
         AwebLog("js","GoRetryPendingScripts (held) ran=%ld slice=%d",
            njs,GoJsScriptsSlicePaused(lc->ldoc)?1:0);
   }
   if(njs>0)
      lc->js_scripts_ran=TRUE;
   still=BOOLVAL(!Scriptsready(lc) || GoJsHasPendingScripts(lc->ldoc));
   if(still)
   {  /* Continue a slice-paused walk on the JS timer so Paintgo/scroll
       * are not glued to multi-script eval.  A plain blocking miss must
       * stop the timer — READY/EOF wakes Pollsubres (no 50ms busy-wait). */
      if(GoJsScriptsSlicePaused(lc->ldoc) || GoJsHasTimers(lc->ldoc))
         Armjstimer(lc);
      else
         Stopjstimer(lc);
      return FALSE;
   }
   lc->js_script_hold=FALSE;
   lc->js_hold_log_bytes=0;
   AwebLog("js","script hold released; scripts_ran=%d",
      lc->js_scripts_ran?1:0);
   if(lc->js_scripts_ran && !lc->js_load_fired)
   {  h=height>0?height:lc->layout_h;
      if(h<64) h=480;
      Stopjstimer(lc);
      fired=GoFireLoad(lc->ldoc);
      lc->js_load_fired=TRUE;
      dirty=GoJsTakeDomDirty(lc->ldoc);
      if(httpdebug)
         AwebLog("js","GoFireLoad (held) rc=%ld timers=%d dirty=%d",
            fired,GoJsHasTimers(lc->ldoc)?1:0,dirty?1:0);
      if(dirty || GoJsHasTimers(lc->ldoc))
         Jsrelayoutpaint(lc,width>0?width:lc->layout_w,h);
      Armjstimer(lc);
   }
   return TRUE;
}

static BOOL Pollsubres(struct Gocopy *lc,LONG width,LONG height)
{  BOOL csschg,imgchg,changed;
   BOOL again_css,again_img;
   BOOL jschg;
   LONG h;
   if(lc->in_subres)
      return FALSE;
   lc->in_subres=TRUE;
   AwebLog("gocopy","Pollsubres ENTER ncss=%d",lc->ncss);
   /* ApplyreadyCss may set subres_dirty when a sheet was deferred for the
    * per-tick byte budget (Bootstrap ~120KB after a small Drupal sheet).
    * Clear dirty first; ApplyreadyCss re-sets it when more sheets remain. */
   lc->subres_dirty=FALSE;
   h=height>0?height:480;
   /* Advance the one-at-a-time CSS pipe before applying ready bytes.
    * While js_script_hold, Tryrunheldscripts owns Startpendingscripts so its
    * newly-cached count is not discarded before the GoRetry gate. */
   Startpendingcss(lc);
   if(!lc->js_script_hold)
      Startpendingscripts(lc);
   jschg=FALSE;
   if(lc->js_script_hold)
   {  if(Tryrunheldscripts(lc,width,h))
         jschg=TRUE;
      if(lc->js_script_hold)
         lc->subres_dirty=TRUE;
   }
   /* detect.js (and other appendChild scripts) after Assurendocext READY.
    * While js_script_hold, Tryrunheldscripts owns the document-order walk —
    * do not double-retry here on every Pollsubres (scroll lockup). */
   if(lc->ldoc && GoJsHasPendingScripts(lc->ldoc) && !lc->js_script_hold)
   {  LONG pr;
      GoSetResourceFetch(Go_net_script_fetch,lc);
      pr=GoRetryPendingScripts(lc->ldoc);
      if(pr>0)
      {  jschg=TRUE;
         AwebLog("js","Pollsubres pending scripts ran=%ld",pr);
         if(GoJsHasTimers(lc->ldoc) || GoJsHasPendingScripts(lc->ldoc))
            Armjstimer(lc);
      }
      else
         lc->subres_dirty=TRUE;
   }
   csschg=ApplyreadyCss(lc);
   imgchg=Syncimgsizes(lc);
   changed=csschg || imgchg || jschg;
   AwebLog("gocopy","Pollsubres css=%d img=%d",csschg?1:0,imgchg?1:0);
   if(changed)
   {  if(csschg)
      {  if(!Relayoutkeepdoc(lc,width,h))
         {  lc->in_subres=FALSE;
            return FALSE;
         }
      }
      else
      {  if(!Relayoutfast(lc,width,h,FALSE))
         {  lc->in_subres=FALSE;
            return FALSE;
         }
      }
      /* A large banner can finish decoding during the slow Relayoutkeepdoc
       * above; its Changedchild poke was coalesced.  One more sync+layout
       * in this same Updatecopy picks it up without spinning the main loop. */
      again_css=ApplyreadyCss(lc);
      again_img=Syncimgsizes(lc);
      if(again_css || again_img)
      {  changed=TRUE;
         if(again_css)
            (void)Relayoutkeepdoc(lc,width,h);
         else
            (void)Relayoutfast(lc,width,h,FALSE);
      }
   }
   /* Start more deferred image COPYs now that slots may have freed. */
   Startpendingimgs(lc);
   /* Ready-but-unsized only — never poke for still-loading images (that
    * plus Changedlayout locked the machine on image-heavy pages). */
   if(Imgsneedsize(lc))
      lc->subres_dirty=TRUE;
   if(!lc->subres_dirty)
      lc->frame_dirty=FALSE;
   else if(!lc->frame_dirty && lc->frame && lc->copy)
   {  lc->frame_dirty=TRUE;
      Asetattrs(lc->frame,AOBJ_Changedchild,lc->copy,TAG_END);
   }
   lc->in_subres=FALSE;
   return changed;
}

static BOOL Rebuild(struct Gocopy *lc,LONG width,LONG height)
{  UBYTE *buf;
   long len=0;
   struct Window *win=(struct Window *)Agetattr(lc->win,AOWIN_Window);
   GoDoc *olddoc;
   GoPaint oldpaint;
   GoDoc *newdoc;
   int i;
   BOOL had_paint;
   BOOL at_eof;
   BOOL ok;

   buf=Gosourcebuffer(lc->sdriver,&len);
   if(!buf || len<=0) return FALSE;

   at_eof=BOOLVAL(lc->eof || Gosourceeof(lc->sdriver));

   /* Stash any READY script Docexts before GoParse allocates a ~1MB tree
    * and memory pressure drops the polyfill buffers. */
   if(lc->nscripts>0)
      Cachescriptbodies(lc);

   /* Install ttengine metrics before layout so wrapping matches glyphs. */
   if(win) Gcinitfonts(win);

   /* Parse first while the previous paint stays on screen.  The old path
    * Freedoc'd then Relayoutkeepdoc-failed (Register main.css OOM) and
    * Freedoc(TRUE)'d again — permanent blank after the FOUC. */
   if(httpdebug)
      AwebLog("paint","Rebuild GoParse len=%ld eof=%d",len,at_eof?1:0);
   newdoc=GoParse(buf,(ULONG)len);
   if(!newdoc) return FALSE;
   if(httpdebug)
      AwebLog("paint","Rebuild GoParse done len=%ld",len);
   /*
    * Prefs dojs: QuickJS via Go.  Only eval after HTML EOF — mid-stream
    * Rebuild truncates <script> and QuickJS SyntaxError'd
    * while still proving the library open path works.
    */
   if(prefs.browser.dojs==DOJS_QUICKJS)
   {  LONG njs;
      static BOOL qjs_warned;
      if(!at_eof)
      {  if(httpdebug)
            AwebLog("js","GoRunScripts deferred until HTML EOF (len=%ld)",len);
         /* Prefetch <script src=> while HTML is still streaming. */
         Syncscripts(lc,newdoc);
         /* Streaming replace: do not FireLoad on a doc that never ran JS. */
         lc->js_scripts_ran=FALSE;
         lc->js_scripts_started=FALSE;
         lc->js_load_fired=FALSE;
         lc->js_script_hold=FALSE;
         lc->js_hold_log_bytes=0;
         lc->js_cached_seen=0;
      }
      else
      {  /* Control / Debug JavaScript → QuickJS script-boundary debugger. */
         Qjsdebug_sync((struct Awindow *)lc->win);
         /* object.data / iframe relative URLs need the live page base. */
         {  UBYTE *pageurl=Docbasename(lc);
            if(pageurl && pageurl[0])
               GoSetDocumentUrl(newdoc,(const char *)pageurl);
         }
         /* Kick Assurendocext, then eval a ready prefix (parser-blocking
          * stop).  Large later scripts (YouTube kevlar) stay pending. */
         Syncscripts(lc,newdoc);
         GoSetResourceFetch(Go_net_script_fetch,lc);
         Go_install_js_dialogs();
         njs=GoRunScripts(newdoc);
         lc->js_scripts_started=TRUE;
         if(njs==GORUNSCRIPTS_NOENGINE)
         {  const char *why=qjs_realm_last_error();
            if(!why || !why[0]) why="QuickJS unavailable";
            AwebLog("js","GoRunScripts: %s",why);
            if(!qjs_warned)
            {  qjs_warned=TRUE;
               Syncrequest("AWebGo QuickJS",
                  "JavaScript engine is set to QuickJS, but the "
                  "engine did not start.\n\n"
                  "Check LIBS:quickjs.library (nea-quickjs VBCC build).",
                  "_Ok",0);
            }
            lc->js_scripts_ran=FALSE;
            lc->js_load_fired=FALSE;
            lc->js_script_hold=FALSE;
         }
         else
         {  if(njs>0)
            {  if(httpdebug)
                  AwebLog("js","GoRunScripts evaluated %ld script(s)",njs);
               lc->js_scripts_ran=TRUE;
            }
            else if(njs==0 && httpdebug && Scriptsready(lc)
               && !GoJsHasPendingScripts(newdoc))
               AwebLog("js","GoRunScripts: no scripts at EOF (len=%ld)",len);
            else if(njs<0 && httpdebug)
               AwebLog("js","GoRunScripts: script error");
            if(njs<0)
               lc->js_scripts_ran=TRUE;
            lc->js_load_fired=FALSE;
            if(!Scriptsready(lc) || GoJsHasPendingScripts(newdoc))
            {  /* Keep subres_dirty so Pollsubres retries after DOCEXT EOF. */
               lc->js_script_hold=TRUE;
               lc->subres_dirty=TRUE;
               lc->js_hold_log_bytes=0;
               Logscriptwait(lc);
               if(httpdebug)
                  AwebLog("js","GoRunScripts progressive hold n=%d ran=%ld",
                     lc->nscripts,njs);
            }
            else
               lc->js_script_hold=FALSE;
         }
      }
   }
   else if(httpdebug)
   {  if(prefs.browser.dojs==DOJS_AWEBJS)
         AwebLog("js","GoRunScripts skipped (prefs=AWebJS; classic engine only)");
      else
         AwebLog("js","GoRunScripts skipped (prefs dojs off)");
   }

   olddoc=lc->ldoc;
   oldpaint=lc->paint;
   had_paint=BOOLVAL(oldpaint.items!=NULL && oldpaint.n>0);
   lc->ldoc=newdoc;
   /* Detach old paint so a successful Relayoutkeepdoc Freepaint does not
    * free it before we decide the new layout is good. */
   lc->paint.items=NULL;
   lc->paint.n=0;
   lc->paint.width=0;
   lc->paint.height=0;
   lc->ready=FALSE;
   lc->title_set=FALSE;
   lc->layout_w=lc->layout_h=0;
   Freehit(lc);
   Freeforms(lc);
   Freelinks(lc);
   for(i=0;i<lc->nimgs;i++) lc->imgs[i].node_id=0;
   for(i=0;i<lc->ncss;i++) lc->css[i].applied=FALSE;

   if(width<64) width=64;
   if(height<64) height=64;
   Synccss(lc);
   if(prefs.browser.dojs==DOJS_QUICKJS)
      Syncscripts(lc,lc->ldoc);
   /* Ensurecss starts at most one sheet; kick again if a prior fetch ended
    * between Rebuild passes with sheets still queued. */
   Startpendingcss(lc);
   /*
    * css_hold / Cssgated still track in-flight <link> fetches (timer +
    * restyle when they arrive).  Do NOT blank the window while they are
    * pending — that left en.wikipedia.org looking hard-locked for the
    * entire HTML body download.  Layout unstyled now; DrainreadyCss /
    * Layoutgo restyle when sheets land (or Csstimeout fires).
    */
   (void)Cssgated(lc);
   if(!lc->css_hold && lc->ncss>0)
      DrainreadyCss(lc);
   /* Head paint (nothing on screen yet): full Relayoutkeepdoc.
    * Replacing an on-screen paint (typical head→EOF): one-pass Relayoutfast
    * so the full page appears ~1 pass sooner; Pollsubres refines image/form
    * sizes.  Soft-paint skips CLEAR so the head content does not flash away. */
   if(had_paint)
      ok=Relayoutfast(lc,width,height,FALSE);
   else
      ok=Relayoutkeepdoc(lc,width,height);
   if(!ok)
   {  /* Put the previous page back — never Freedoc(TRUE) here. */
      GoDestroy(newdoc);
      lc->ldoc=olddoc;
      lc->paint=oldpaint;
      lc->ready=had_paint;
      for(i=0;i<lc->ncss;i++) lc->css[i].applied=FALSE;
      lc->subres_dirty=TRUE;
      return FALSE;
   }
   /* New layout installed; drop the previous paint/doc. */
   if(oldpaint.items)
   {  GoPaint kept;
      kept=lc->paint;
      lc->paint=oldpaint;
      Freepaint(lc);
      lc->paint=kept;
   }
   if(olddoc) GoDestroy(olddoc);
   /* Images wait on css_hold (Startpendingimgs); mark dirty for later. */
   if(lc->nimgs>0) lc->subres_dirty=TRUE;
   Startpendingimgs(lc);
   Updatetitle(lc,TRUE);
   if(had_paint)
   {  lc->stream_soft_paint=TRUE;
      lc->subres_dirty=TRUE;
   }
   else
      lc->stream_soft_paint=FALSE;
   /*
    * QuickJS: body onload starts Acid3's update() loop; arm the setTimeout
    * pump so score / DOM mutations reach the screen.
    */
   /* Do not FireLoad while Assurendocext scripts are still in flight. */
   if(prefs.browser.dojs==DOJS_QUICKJS && lc->ldoc
      && lc->js_scripts_ran && !lc->js_load_fired && !lc->js_script_hold)
   {  LONG fired;
      BOOL dirty;

      Stopjstimer(lc);
      Qjsdebug_sync((struct Awindow *)lc->win);
      fired=GoFireLoad(lc->ldoc);
      lc->js_load_fired=TRUE;
      dirty=GoJsTakeDomDirty(lc->ldoc);
      if(httpdebug)
         AwebLog("js","GoFireLoad rc=%ld timers=%d dirty=%d",
            fired,GoJsHasTimers(lc->ldoc)?1:0,dirty?1:0);
      /* First update() mutates #score — blit so "JS" becomes "0" without scroll. */
      if(dirty || GoJsHasTimers(lc->ldoc))
         Jsrelayoutpaint(lc,width,height);
      Armjstimer(lc);
   }
   return TRUE;
}

static LONG Bestpen(struct ColorMap *cm,ULONG rgba)
{  ULONG r,g,b;
   LONG pen;
   if(!cm) return 1;
   r=((rgba>>16)&0xFF)*0x01010101UL;
   g=((rgba>>8)&0xFF)*0x01010101UL;
   b=(rgba&0xFF)*0x01010101UL;
   /* PRECISION_EXACT: prefer allocating a dedicated shared entry for CSS
    * brand colours so a later PDTA_Remap cannot "almost match" them away. */
   pen=ObtainBestPen(cm,r,g,b,
      OBP_Precision,PRECISION_EXACT,
      TAG_END);
   if(pen<0) pen=1;
   return pen;
}

static void Releasepencache(struct Gocopy *lc)
{  int i;
   struct ColorMap *cm;
   if(!lc) return;
   cm=lc->stylepens_cm;
   for(i=0;i<GO_PEN_CACHE;i++)
   {  if(lc->stylepens[i].used)
      {  if(cm) ReleasePen(cm,lc->stylepens[i].pen);
         lc->stylepens[i].used=FALSE;
         lc->stylepens[i].rgba=0;
         lc->stylepens[i].pen=0;
         lc->stylepens[i].age=0;
      }
   }
   lc->stylepens_cm=NULL;
   lc->stylepens_tick=0;
}

/* Obtain (or reuse) a style pen and keep the share count alive across paints
 * for this ColorMap.  graphics.doc: ReleasePen at refcount 0 may reset RGB —
 * that is what made BBC News red/green flip while images remapped. */
static LONG Cachepen(struct Gocopy *lc,struct ColorMap *cm,ULONG rgba)
{  int i,victim;
   UWORD oldest;
   LONG pen;
   if(!lc || !cm) return 1;
   if(lc->stylepens_cm!=cm)
   {  /* Screen/mode changed — drop pens tied to the old ColorMap. */
      Releasepencache(lc);
      lc->stylepens_cm=cm;
   }
   lc->stylepens_tick++;
   if(lc->stylepens_tick==0) lc->stylepens_tick=1;
   for(i=0;i<GO_PEN_CACHE;i++)
   {  if(lc->stylepens[i].used && lc->stylepens[i].rgba==rgba)
      {  lc->stylepens[i].age=lc->stylepens_tick;
         return lc->stylepens[i].pen;
      }
   }
   for(i=0;i<GO_PEN_CACHE;i++)
   {  if(!lc->stylepens[i].used)
      {  pen=Bestpen(cm,rgba);
         lc->stylepens[i].pen=pen;
         lc->stylepens[i].rgba=rgba;
         lc->stylepens[i].used=TRUE;
         lc->stylepens[i].age=lc->stylepens_tick;
         return pen;
      }
   }
   /* Cache full: LRU-release one held pen and reuse the slot. */
   victim=0;
   oldest=lc->stylepens[0].age;
   for(i=1;i<GO_PEN_CACHE;i++)
   {  if(lc->stylepens[i].age<oldest)
      {  oldest=lc->stylepens[i].age;
         victim=i;
      }
   }
   ReleasePen(cm,lc->stylepens[victim].pen);
   pen=Bestpen(cm,rgba);
   lc->stylepens[victim].pen=pen;
   lc->stylepens[victim].rgba=rgba;
   lc->stylepens[victim].used=TRUE;
   lc->stylepens[victim].age=lc->stylepens_tick;
   return pen;
}

/* Push html/body background into AOFRM_Bgcolor before Scrollframe's
 * Installbg runs.  Doing this only inside Paintgo is too late — scroll
 * already filled the exposed strip with the Amiga browsebg pen (often
 * blue) on ibrowse-dev.net. */
static void Syncframebg(struct Gocopy *lc)
{  struct Window *win;
   struct ColorMap *cm;
   ULONG rgba;
   LONG pen;
   if(!lc || !lc->ldoc || !lc->frame || !lc->win) return;
   win=(struct Window *)Agetattr(lc->win,AOWIN_Window);
   if(!win || !win->WScreen) return;
   cm=win->WScreen->ViewPort.ColorMap;
   if(!cm) return;
   rgba=GoDocumentBgcolor(lc->ldoc);
   pen=Cachepen(lc,cm,rgba);
   Asetattrs(lc->frame,AOFRM_Bgcolor,pen,TAG_END);
}

/* ox/oy already include coo->dx/dy (frame scroll). Do not subtract Toppos again.
 * Optional clip_* are document-space overflow clip bounds (GOIF_CLIPPED).
 * dmg_*: screen-space strip/hover damage — software intersect so a tall
 * DI_RECT cannot RectFill past the dirty region when nested Clipto fails
 * (InstallClipRegion replaces; LockLayer nesting can return 0). */
static void Fillrectclip(struct Gocopy *lc,struct RastPort *rp,struct ColorMap *cm,
   LONG ox,LONG oy,LONG x,LONG y,LONG w,LONG h,ULONG rgba,
   LONG clip_x,LONG clip_y,LONG clip_w,LONG clip_h,BOOL clipped,
   LONG dmg_minx,LONG dmg_miny,LONG dmg_maxx,LONG dmg_maxy,BOOL dmg_clip)
{  LONG x1,y1,x2,y2;
   LONG pen;
   if(w<1 || h<1) return;
   if(((rgba>>24)&0xFF)==0) return; /* fully transparent */
   x1=ox+x;
   y1=oy+y;
   x2=x1+w-1;
   y2=y1+h-1;
   if(clipped && clip_w>0 && clip_h>0)
   {  LONG cx1=ox+clip_x, cy1=oy+clip_y;
      LONG cx2=cx1+clip_w-1, cy2=cy1+clip_h-1;
      if(x1<cx1) x1=cx1;
      if(y1<cy1) y1=cy1;
      if(x2>cx2) x2=cx2;
      if(y2>cy2) y2=cy2;
   }
   if(dmg_clip)
   {  if(x1<dmg_minx) x1=dmg_minx;
      if(y1<dmg_miny) y1=dmg_miny;
      if(x2>dmg_maxx) x2=dmg_maxx;
      if(y2>dmg_maxy) y2=dmg_maxy;
   }
   /* Clip to WORD range for graphics.library RectFill. */
   if(x2<x1 || y2<y1) return;
   pen=Cachepen(lc,cm,rgba);
   SetAPen(rp,(ULONG)pen);
   SetDrMd(rp,JAM1);
   RectFill(rp,(WORD)x1,(WORD)y1,(WORD)x2,(WORD)y2);
}

static void Fillrect(struct Gocopy *lc,struct RastPort *rp,struct ColorMap *cm,
   LONG ox,LONG oy,LONG x,LONG y,LONG w,LONG h,ULONG rgba)
{  Fillrectclip(lc,rp,cm,ox,oy,x,y,w,h,rgba,0,0,0,0,FALSE,
      0,0,0,0,FALSE);
}

static void Drawborder(struct Gocopy *lc,struct RastPort *rp,struct ColorMap *cm,
   LONG ox,LONG oy,const GoItem *it,
   LONG dmg_minx,LONG dmg_miny,LONG dmg_maxx,LONG dmg_maxy,BOOL dmg_clip)
{  LONG t,r,b,l;
   t=it->bw[0]; r=it->bw[1]; b=it->bw[2]; l=it->bw[3];
   if(t<1 && r<1 && b<1 && l<1)
   {  t=r=b=l=1;
   }
   if(t>0) Fillrectclip(lc,rp,cm,ox,oy,it->x,it->y,it->w,t,
         it->bc[0]?it->bc[0]:it->color,0,0,0,0,FALSE,
         dmg_minx,dmg_miny,dmg_maxx,dmg_maxy,dmg_clip);
   if(b>0) Fillrectclip(lc,rp,cm,ox,oy,it->x,it->y+it->h-b,it->w,b,
         it->bc[2]?it->bc[2]:it->color,0,0,0,0,FALSE,
         dmg_minx,dmg_miny,dmg_maxx,dmg_maxy,dmg_clip);
   if(l>0) Fillrectclip(lc,rp,cm,ox,oy,it->x,it->y,l,it->h,
         it->bc[3]?it->bc[3]:it->color,0,0,0,0,FALSE,
         dmg_minx,dmg_miny,dmg_maxx,dmg_maxy,dmg_clip);
   if(r>0) Fillrectclip(lc,rp,cm,ox,oy,it->x+it->w-r,it->y,r,it->h,
         it->bc[1]?it->bc[1]:it->color,0,0,0,0,FALSE,
         dmg_minx,dmg_miny,dmg_maxx,dmg_maxy,dmg_clip);
}

static void Drawtext(struct Gocopy *lc,struct RastPort *rp,struct ColorMap *cm,
   LONG ox,LONG oy,const GoItem *it)
{  struct Lcfont *slot;
   struct Window *win;
   LONG base;
   ULONG soft=AWEB_TT_SOFT_NONE;
   LONG pen;

   if(!it->text || !it->tlen) return;

   win=(struct Window *)Agetattr(lc->win,AOWIN_Window);
   slot=Lcfontfor(it->font_size,it->font_weight,it->font_style,it->font_family);
   pen=Cachepen(lc,cm,it->color);
   SetAPen(rp,(ULONG)pen);
      SetDrMd(rp,JAM1);

   if(it->decoration&0x01) soft|=AWEB_TT_SOFT_UNDERLINED;
   if(it->decoration&0x04) soft|=AWEB_TT_SOFT_OVERSTRIKED;

   if(!slot || !slot->font || !Lcbind(rp,slot->font,win,soft))
   {  /* Fallback: diskfont Text() is Latin-1.  Feeding it UTF-8 turns each
       * lead byte into a .notdef box (Register: —, →, ’).  Draw only ASCII.
       * SoftStyle must still underline/strike — TT SoftStyle is unavailable
       * here, and geometry-only space advances never reach this path.
       * Must ClearRastPort + SetFont first: a failed TT_SetFont leaves the
       * window RP claiming a TT face; graphics Text() through that state
       * paints garbage glyphs for every character. */
      UBYTE ascii[256];
      ULONG n,i,o;
      UBYTE softbits;
      struct TextFont *df;
      TTEngineClearRastPort(rp);
      df=Goformdiskfont(it->font_size>0?it->font_size:8);
      if(df) SetFont(rp,df);
      n=it->tlen;
      if(n>sizeof(ascii)) n=(ULONG)sizeof(ascii);
      o=0;
      for(i=0;i<n;i++)
      {  UBYTE c=(UBYTE)it->text[i];
         if(c=='\t' || c=='\n' || c=='\r' || c=='\f')
            c=' ';
         if(c<0x80)
         {  ascii[o++]=c;
         }
         else if((c&0xC0)!=0x80)
         {  /* UTF-8 lead — one space per glyph, skip continuations. */
            if(o<sizeof(ascii)) ascii[o++]=' ';
         }
      }
      softbits=0;
      if(it->decoration&0x01) softbits|=FSF_UNDERLINED;
      if(o>0)
      {  SetSoftStyle(rp,softbits,FSF_UNDERLINED);
         Move(rp,(WORD)(ox+it->x),(WORD)(oy+it->y+it->font_size*8/10));
         Text(rp,(STRPTR)ascii,o);
         SetSoftStyle(rp,0,FSF_UNDERLINED);
      }
      /* SoftStyle can still miss a space-only frag; ink the gap width. */
      if((it->decoration&0x01) && it->w>0 && o>0)
      {  BOOL allws;
         ULONG i;
         allws=TRUE;
         for(i=0;i<o;i++)
         {  if(ascii[i]!=' ')
            {  allws=FALSE;
               break;
            }
         }
         if(allws)
         {  LONG uy=oy+it->y+it->font_size*8/10+1;
            Move(rp,(WORD)(ox+it->x),(WORD)uy);
            Draw(rp,(WORD)(ox+it->x+it->w-1),(WORD)uy);
         }
      }
      /* Diskfont SoftStyle has no strike; ink a mid-line for line-through. */
      if((it->decoration&0x04) && it->w>0)
      {  LONG mid=oy+it->y+it->font_size/2;
         Move(rp,(WORD)(ox+it->x),(WORD)mid);
         Draw(rp,(WORD)(ox+it->x+it->w-1),(WORD)mid);
      }
      return;
   }

   base=it->y+slot->ascent;
   Move(rp,(WORD)(ox+it->x),(WORD)(oy+base));
   TTEngineText(rp,(UBYTE *)it->text,it->tlen);
   /*
    * ttengine SoftStyle often skips underlining space advances.  Layout
    * emits one-byte space frags for collapsed gaps in links
    * (<a>hello world</a>); ink those gaps so the underline is continuous.
    */
   if((it->decoration&0x01) && it->w>0 && it->text && it->tlen>0)
   {  BOOL allws;
      ULONG i;
      allws=TRUE;
      for(i=0;i<it->tlen;i++)
      {  UBYTE c=(UBYTE)it->text[i];
         if(c!=' ' && c!='\t' && c!='\n' && c!='\r' && c!='\f')
         {  allws=FALSE;
            break;
         }
      }
      if(allws)
      {  LONG uy=oy+base+1;
         Move(rp,(WORD)(ox+it->x),(WORD)uy);
         Draw(rp,(WORD)(ox+it->x+it->w-1),(WORD)uy);
      }
   }
}

static struct Goimg *Findimg(struct Gocopy *lc,ULONG node_id,const char *src)
{  int i;
   for(i=0;i<lc->nimgs;i++)
   {  if(node_id && lc->imgs[i].node_id==node_id) return &lc->imgs[i];
   }
   if(src)
   {  for(i=0;i<lc->nimgs;i++)
      {  if(lc->imgs[i].src && STRIEQUAL(lc->imgs[i].src,src))
            return &lc->imgs[i];
      }
   }
   return NULL;
}

static struct Gofield *Findfield(struct Gocopy *lc,ULONG node_id)
{  int i;
   for(i=0;i<lc->nfields;i++)
   {  if(lc->fields[i].node_id==node_id) return &lc->fields[i];
   }
   return NULL;
}

static void Drawreplaced(struct Gocopy *lc,struct Coords *coo,struct RastPort *rp,
   struct ColorMap *cm,LONG ox,LONG oy,const GoItem *it)
{  struct Goimg *slot;
   struct Gofield *fld;
   const GoCtx2DFns *cfns;
   GoCtx2D *ctx2d;
   LONG sx,sy;

   /* Invisible hit target for Bootstrap burger (see paint_collapse_hit). */
   if(it->href && STRIEQUAL((UBYTE *)it->href,"awebgo:collapse"))
      return;

   /* Canvas 2D ExprSurface when this node owns a live context. */
   cfns=GoGetCtx2DFns();
   ctx2d=NULL;
   if(cfns && cfns->find_by_node && it->node_id)
      ctx2d=cfns->find_by_node(it->node_id);
   if(ctx2d && cfns->blit && rp)
   {  sx=ox+it->x;
      sy=oy+it->y;
      if(rp->BitMap && cfns->set_friend)
         cfns->set_friend(rp->BitMap);
      if(cfns->blit(ctx2d,rp,sx,sy,it->w,it->h))
         return;
   }

   /* Real form gadgets from form.c / input.c / button.c. */
   fld=Findfield(lc,it->node_id);
   if(fld && fld->field && fld->visible && coo)
   {  struct Element *el=(struct Element *)fld->field;
      el->aox=lc->cdv.aox+it->x;
      el->aoy=lc->cdv.aoy+it->y;
      /* Width follows the CSS layout box (%-width search rows).  Height
       * stays on the measured gadget (tf_YSize+2*bevelh+4) — painting at
       * it->h reintroduced Google's tall padding-box around a small glyph. */
      if(it->w>0) el->aow=it->w;
      else if(fld->w>0) el->aow=fld->w;
      else if(el->aow<1) el->aow=1;
      if(fld->h>0) el->aoh=fld->h;
      else if(it->h>0) el->aoh=it->h;
      else if(el->aoh<1) el->aoh=1;
      fld->x=it->x;
      fld->y=it->y;
      fld->w=el->aow;
      /* Keep measured height; do not absorb CSS it->h into fld->h. */
      Arender((struct Aobject *)el,coo,el->aox,el->aoy,
         el->aox+el->aow-1,el->aoy+el->aoh-1,0,NULL);
      return;
   }
   if(fld && !fld->visible)
      return; /* hidden inputs */

   slot=Findimg(lc,it->node_id,it->src);
   /* Always Arender when we have a COPY - Rendercopy sets DISPLAYED which
    * kicks lazy image decode. Waiting for Ready first deadlocks decode. */
   if(slot && slot->copy && coo)
   {  struct Element *el=(struct Element *)slot->copy;
      struct Copydriver *drv;
      LONG dw,dh;

      dw=it->w;
      dh=it->h;
      if(dw<1) dw=1;
      if(dh<1) dh=1;

      el->aox=lc->cdv.aox+it->x;
      el->aoy=lc->cdv.aoy+it->y;
      el->aow=dw;
      el->aoh=dh;

      /* Always scale to the layout box before Arender.  Waiting for
       * Syncimgsizes left banners/OpenMoji painting at natural bitmap size
       * first (multi‑MB decode blit, then a second scaled pass).  awebsvg
       * honours AOCDV_Width/Height (BitMapScale when viewBox ≠ layout).
       * NOSIZE emoji: keep the paint em-square; white backdrop for
       * transparent OpenMoji.  CSS backgrounds skip the white fill. */
      if(slot->nosize)
      {  dw=(it->w>0)?it->w:((slot->author_w>0)?slot->author_w:16);
         dh=(it->h>0)?it->h:((slot->author_h>0)?slot->author_h:16);
         if(dw<8) dw=8;
         if(dh<8) dh=8;
         el->aow=dw;
         el->aoh=dh;
         slot->author_w=dw;
         slot->author_h=dh;
         if(rp && !slot->bgimage)
            Fillrect(lc,rp,cm,ox,oy,it->x,it->y,dw,dh,0xFFFFFFFFUL);
      }
      Asetattrs(slot->copy,
         AOCPY_Width,dw,
         AOCPY_Height,dh,
      TAG_END);
      drv=(struct Copydriver *)Agetattr(slot->copy,AOCPY_Driver);
      if(drv)
      {  Asetattrs((void *)drv,
            AOCDV_Width,dw,
            AOCDV_Height,dh,
            TAG_END);
         drv->aox=el->aox;
         drv->aoy=el->aoy;
         drv->aow=dw;
         drv->aoh=dh;
      }
      Arender((struct Aobject *)el,coo,el->aox,el->aoy,
         el->aox+el->aow-1,el->aoy+el->aoh-1,0,NULL);
      return;
   }

   /* Placeholder when no COPY / form field yet.  Form faces already have
    * paint_own_ink bg/border — do not flood grey over them (Google Search). */
   if(it->w>2 && it->h>2 && !(it->flags&GOIF_FORMFACE))
   {  Fillrect(lc,rp,cm,ox,oy,it->x,it->y,it->w,it->h,0xFFDDDDDDUL);
      Fillrect(lc,rp,cm,ox,oy,it->x,it->y,it->w,1,0xFF888888UL);
      Fillrect(lc,rp,cm,ox,oy,it->x,it->y+it->h-1,it->w,1,0xFF888888UL);
      Fillrect(lc,rp,cm,ox,oy,it->x,it->y,1,it->h,0xFF888888UL);
      Fillrect(lc,rp,cm,ox,oy,it->x+it->w-1,it->y,1,it->h,0xFF888888UL);
   }
   if(it->text && it->tlen)
      Drawtext(lc,rp,cm,ox,oy,it);
}

static void Paintgo(struct Gocopy *lc,struct RastPort *rp,struct Coords *coo,
   LONG ox,LONG oy,struct Amrender *amr)
{  struct Window *win;
   struct ColorMap *cm=NULL;
   int i;
   LONG cminx,cminy,cmaxx,cmaxy;
   ULONG clearbg;
   LONG scroll_y=0;
   USHORT flags;
   ULONG t0s,t0m;
   ULONG trebuild;
   LONG drawn;
   LONG skipped;
   LONG nrect;
   LONG ntext;
   LONG nrepl;
   LONG nborder;
   BOOL did_sticky;
   BOOL soft_paint;
   BOOL damage_soft;
   BOOL sticky_band;
   LONG sticky_band_miny;
   LONG sticky_band_maxy;
   ULONG clipkey;

   t0s=0;
   t0m=0;
   trebuild=0;
   drawn=0;
   skipped=0;
   nrect=0;
   ntext=0;
   nrepl=0;
   nborder=0;
   did_sticky=FALSE;
   soft_paint=FALSE;
   damage_soft=FALSE;
   sticky_band=FALSE;
   sticky_band_miny=0;
   sticky_band_maxy=-1;
   clipkey=0;

   if(!lc->ready) return;
   if(httpdebug) GoProfStamp(&t0s,&t0m);
   win=(struct Window *)Agetattr(lc->win,AOWIN_Window);
   if(win && win->WScreen) cm=win->WScreen->ViewPort.ColorMap;
   flags=amr?amr->flags:AMRF_CLEAR;

   /* Sticky: patch Y in the existing paint list (no full rebuild).
    * ScrollRaster dragged sticky pixels with the content; only the pin
    * bands (old+new) need erase+repaint — full CLEAR was wasted work. */
   if(lc->cdv.cframe)
      Agetattrs(lc->cdv.cframe,AOFRM_Toppos,&scroll_y,TAG_END);
   if(lc->ldoc && scroll_y!=lc->paint_scroll)
   {  if(GoDocHasSticky(lc->ldoc))
      {  ULONG trs,trm;
         BOOL sticky_moved;
         LONG sticky_dmin,sticky_dmax;

         if(httpdebug) GoProfStamp(&trs,&trm);
         else { trs=0; trm=0; }
         sticky_moved=FALSE;
         sticky_dmin=0;
         sticky_dmax=-1;
         if(GoPatchStickyPaint(lc->ldoc,scroll_y,&lc->paint,
               &sticky_moved,&sticky_dmin,&sticky_dmax))
         {  lc->paint_scroll=scroll_y;
            did_sticky=TRUE;
            if(sticky_moved && sticky_dmax>=sticky_dmin)
            {  /* Keep CLEARBG strip intact; sticky is a second band pass. */
               flags&=~(USHORT)AMRF_CLEAR;
               sticky_band=TRUE;
               sticky_band_miny=sticky_dmin+oy;
               sticky_band_maxy=sticky_dmax+oy;
            }
         }
         else
         {  /* No pin groups yet — rebuild once at this scroll. */
            GoPaint newport;
            newport.items=NULL;
            newport.n=0;
            newport.width=0;
            newport.height=0;
            if(GoBuildPaintScroll(lc->ldoc,scroll_y,&newport))
            {  Freepaint(lc);
               lc->paint=newport;
               lc->paint_scroll=scroll_y;
               flags|=AMRF_CLEAR;
               did_sticky=TRUE;
            }
         }
         if(httpdebug) trebuild=GoProfElapsedMs(trs,trm);
      }
      else
         lc->paint_scroll=scroll_y;
   }

   /* Viewport clip in screen space (Clipto already matches this). */
   cminx=coo?coo->minx:ox;
   cminy=coo?coo->miny:oy;
   cmaxx=coo?coo->maxx:ox+(lc->layout_w>0?lc->layout_w:640)-1;
   cmaxy=coo?coo->maxy:oy+(lc->layout_h>0?lc->layout_h:480)-1;

   /* Frame bg for the next scroll Installbg (also set at Relayout*). */
   Syncframebg(lc);

   /* Only erase on AMRF_CLEAR.  Scrollframe uses ScrollRasterBF + CLEARBG
    * for the exposed strip; wiping the whole viewport here destroyed the
    * blit and caused flicker.
    *
    * JS soft paint (hover / setTimeout): Updatecopy always asks for CLEAR,
    * but wiping first flashed the page on every mouse move.  Overpaint only.
    *
    * Stream soft paint (head→EOF Rebuild): also overpaint — EXCEPT when the
    * new document is shorter than the viewport, where we must CLEAR once or
    * the previous page's ink smears below the new content.  Never apply that
    * exception to js_soft_paint or hover flickers on every short page.
    *
    * Clear to the document canvas colour (body/html bg), not forced white.
    * White clear + body{margin:8px} painted an opaque white ring around
    * every page before DIF_DOC_BG ran; body colour matches Installbg. */
   if(lc->stream_soft_paint)
   {  LONG ch,vh;
      ch=lc->ldoc?GoContentHeight(lc->ldoc):0;
      vh=cmaxy-cminy+1;
      if(ch>0 && vh>0 && ch<vh)
         flags|=(USHORT)AMRF_CLEAR;
      else
      {  flags&=~(USHORT)AMRF_CLEAR;
         soft_paint=TRUE;
      }
      lc->stream_soft_paint=FALSE;
      lc->js_soft_paint=FALSE;
   }
   else if(lc->js_soft_paint)
   {  flags&=~(USHORT)AMRF_CLEAR;
      soft_paint=TRUE;
      lc->js_soft_paint=FALSE;
   }

   /* amr->rect is document/frame content coords (same space as paint items).
    * Map with ox/oy (coo->dx/dy + copy aox/aoy) so strip/hover damage lines
    * up with item screen positions.  Apply for CLEARBG and soft hover —
    * never shrink a full CLEAR (shorter-page smear). */
   if(amr && ((flags&AMRF_CLEARBG) || soft_paint) &&
      amr->rect.maxx>=amr->rect.minx && amr->rect.maxy>=amr->rect.miny)
   {  LONG sminx,sminy,smaxx,smaxy;
      sminx=amr->rect.minx+ox;
      sminy=amr->rect.miny+oy;
      smaxx=amr->rect.maxx+ox;
      smaxy=amr->rect.maxy+oy;
      if(sminx>cminx) cminx=sminx;
      if(sminy>cminy) cminy=sminy;
      if(smaxx<cmaxx) cmaxx=smaxx;
      if(smaxy<cmaxy) cmaxy=smaxy;
      if(soft_paint) damage_soft=TRUE;
   }
   if((flags&AMRF_CLEAR) && cminx<=cmaxx && cminy<=cmaxy)
   {  clearbg=lc->ldoc?GoDocumentBgcolor(lc->ldoc):0xFFFFFFFFUL;
      {  LONG pen=Cachepen(lc,cm,clearbg);
         SetAPen(rp,(ULONG)pen);
         SetDrMd(rp,JAM1);
         RectFill(rp,(WORD)cminx,(WORD)cminy,(WORD)cmaxx,(WORD)cmaxy);
      }
   }
   /* Hover damage wipe (no full CLEAR): erase old :hover ink in-rect. */
   else if(damage_soft && cminx<=cmaxx && cminy<=cmaxy)
   {  clearbg=lc->ldoc?GoDocumentBgcolor(lc->ldoc):0xFFFFFFFFUL;
      {  LONG pen=Cachepen(lc,cm,clearbg);
         SetAPen(rp,(ULONG)pen);
         SetDrMd(rp,JAM1);
         RectFill(rp,(WORD)cminx,(WORD)cminy,(WORD)cmaxx,(WORD)cmaxy);
      }
   }
   /* Clipto helps Text()/BltBitMap; Fillrectclip also software-intersects
    * so scroll strips survive even when nested Clipto returns 0. */
   if(((flags&AMRF_CLEARBG) || damage_soft) &&
      cminx<=cmaxx && cminy<=cmaxy)
   {  clipkey=Clipto(rp,(short)cminx,(short)cminy,(short)cmaxx,(short)cmaxy);
   }

   for(i=0;i<lc->paint.n;i++)
   {  GoItem *li=&lc->paint.items[i];
      LONG sx=ox+li->x;
      LONG sy=oy+li->y;
      BOOL clipped=(li->flags&GOIF_CLIPPED)!=0;
      BOOL dmg_clip;
      if(sy+li->h-1<cminy || sy>cmaxy)
      {  skipped++;
         continue;
      }
      if(sx+li->w-1<cminx || sx>cmaxx)
      {  skipped++;
         continue;
      }
      /* Scroll strip / full-viewport soft: never re-blit html/body canvas
       * rects (flash).  Damage soft must redraw them inside the damage
       * rect so the local wipe above is covered with the right colour. */
      if(((flags&AMRF_CLEARBG) || (soft_paint && !damage_soft)) &&
         (li->flags&GOIF_DOC_BG) && li->kind==GO_DI_RECT)
      {  skipped++;
         continue;
      }

      dmg_clip=((flags&AMRF_CLEARBG) || damage_soft)?TRUE:FALSE;
      drawn++;
      switch(li->kind)
      {  case GO_DI_RECT:
            nrect++;
            Fillrectclip(lc,rp,cm,ox,oy,li->x,li->y,li->w,li->h,li->color,
               li->clip_x,li->clip_y,li->clip_w,li->clip_h,clipped,
               cminx,cminy,cmaxx,cmaxy,dmg_clip);
            break;
         case GO_DI_BORDER:
            nborder++;
            Drawborder(lc,rp,cm,ox,oy,li,
               cminx,cminy,cmaxx,cmaxy,dmg_clip);
            break;
         case GO_DI_TEXT:
         case GO_DI_MARKER:
            ntext++;
            Drawtext(lc,rp,cm,ox,oy,li);
            break;
         case GO_DI_REPLACED:
            nrepl++;
            Drawreplaced(lc,coo,rp,cm,ox,oy,li);
            break;
      }
   }
   if(clipkey) Unclipto(clipkey);

   /* Sticky pin band: erase+repaint only where ScrollRaster dragged the
    * sticky ink.  Kept separate from the CLEARBG strip so a top header and
    * a bottom expose strip do not merge into a full-viewport clear. */
   if(sticky_band && sticky_band_maxy>=sticky_band_miny)
   {  LONG bminx,bminy,bmaxx,bmaxy;
      ULONG bclip;

      bminx=coo?coo->minx:ox;
      bmaxx=coo?coo->maxx:ox+(lc->layout_w>0?lc->layout_w:640)-1;
      bminy=sticky_band_miny;
      bmaxy=sticky_band_maxy;
      if(bminy<(coo?coo->miny:oy)) bminy=coo?coo->miny:oy;
      if(bmaxy>(coo?coo->maxy:oy+(lc->layout_h>0?lc->layout_h:480)-1))
         bmaxy=coo?coo->maxy:oy+(lc->layout_h>0?lc->layout_h:480)-1;
      if(bminx<=bmaxx && bminy<=bmaxy)
      {  clearbg=lc->ldoc?GoDocumentBgcolor(lc->ldoc):0xFFFFFFFFUL;
         {  LONG pen=Cachepen(lc,cm,clearbg);
            SetAPen(rp,(ULONG)pen);
            SetDrMd(rp,JAM1);
            RectFill(rp,(WORD)bminx,(WORD)bminy,(WORD)bmaxx,(WORD)bmaxy);
         }
         bclip=Clipto(rp,(short)bminx,(short)bminy,(short)bmaxx,(short)bmaxy);
   for(i=0;i<lc->paint.n;i++)
   {  GoItem *li=&lc->paint.items[i];
            LONG sx=ox+li->x;
            LONG sy=oy+li->y;
            BOOL clipped=(li->flags&GOIF_CLIPPED)!=0;

            if(sy+li->h-1<bminy || sy>bmaxy) continue;
            if(sx+li->w-1<bminx || sx>bmaxx) continue;
            if((li->flags&GOIF_DOC_BG) && li->kind==GO_DI_RECT) continue;
            drawn++;
            switch(li->kind)
            {  case GO_DI_RECT:
                  nrect++;
                  Fillrectclip(lc,rp,cm,ox,oy,li->x,li->y,li->w,li->h,li->color,
                     li->clip_x,li->clip_y,li->clip_w,li->clip_h,clipped,
                     bminx,bminy,bmaxx,bmaxy,TRUE);
                  break;
               case GO_DI_BORDER:
                  nborder++;
                  Drawborder(lc,rp,cm,ox,oy,li,
                     bminx,bminy,bmaxx,bmaxy,TRUE);
                  break;
               case GO_DI_TEXT:
               case GO_DI_MARKER:
                  ntext++;
                  Drawtext(lc,rp,cm,ox,oy,li);
                  break;
               case GO_DI_REPLACED:
                  nrepl++;
                  Drawreplaced(lc,coo,rp,cm,ox,oy,li);
                  break;
            }
         }
         if(bclip) Unclipto(bclip);
      }
   }
   /* Style pens stay Obtained until Freedoc — do not ReleasePen here. */

   /* Drop TT RenderEnv from shared window/clip RastPorts before return. */
   TTEngineClearRastPort(rp);

   if(httpdebug)
   {  AwebLog("paint",
         "Paintgo scroll=%ld items=%ld drawn=%ld skip=%ld rect=%ld text=%ld repl=%ld border=%ld clear=%d sticky=%d rebuild=%lums total=%lums clip=(%ld,%ld)-(%ld,%ld)",
         scroll_y,lc->paint.n,drawn,skipped,nrect,ntext,nrepl,nborder,
         (flags&AMRF_CLEAR)?1:0,did_sticky?1:0,
         (unsigned long)trebuild,(unsigned long)GoProfElapsedMs(t0s,t0m),
         cminx,cminy,cmaxx,cmaxy);
   }
}

/*------------------------------------------------------------------------*/

static long Measurego(struct Gocopy *lc,struct Ammeasure *amm)
{  if(!lc->ready)
   {  if(amm->ammr)
      {  amm->ammr->width=amm->width;
         amm->ammr->minwidth=64;
      }
      return 0;
   }
   if(lc->js_script_hold) lc->subres_dirty=TRUE;
   if(lc->subres_dirty && (lc->allow_css_apply || lc->js_script_hold))
      Pollsubres(lc,lc->layout_w,lc->layout_h);
   Publishsize(lc,lc->layout_w>0?lc->layout_w:amm->width,
      lc->layout_h>0?lc->layout_h:480);
   if(amm->ammr)
   {  amm->ammr->width=lc->cdv.aow;
      amm->ammr->minwidth=64;
      amm->ammr->minheight=lc->cdv.aoh;
   }
   return 0;
}

static long Layoutgo(struct Gocopy *lc,struct Amlayout *aml)
{  LONG w=aml->width;
   LONG h=aml->height;
   if(w<1) w=lc->layout_w;
   if(h<1) h=lc->layout_h;
   if(w<1 && lc->frame) w=(LONG)Agetattr(lc->frame,AOBJ_Width);
   if(!lc->ldoc)
   {  AwebLog("paint","Layoutgo Rebuild w=%ld h=%ld",w,h);
      Rebuild(lc,w,h>0?h:600);
   }
   else if(!lc->ready)
   {  /* Parsed but not yet laid out — Cssgated arms the hold timer. */
      AwebLog("paint","Layoutgo !ready hold=%d ncss=%d",
         lc->css_hold?1:0,lc->ncss);
      (void)Cssgated(lc);
      if(!lc->css_hold && lc->ncss>0)
         DrainreadyCss(lc);
      Relayoutkeepdoc(lc,w,h>0?h:600);
      if(lc->nimgs>0) lc->subres_dirty=TRUE;
      Startpendingimgs(lc);
   }
   else if(w!=lc->layout_w)
   {  /* Scroller chrome can shrink the viewport after a menu open — restyle
     * at the new width.  Never Rebuild (full reparse); that made the burger
     * toggle multi-second on Bootstrap pages. */
      AwebLog("paint","Layoutgo resize %ld->%ld",lc->layout_w,w);
      Relayoutkeepdoc(lc,w,h>0?h:lc->layout_h);
   }
   else if(lc->css_hold)
   {  /* Unstyled first paint already on screen; sheets still in flight.
       * Cssgated releases the hold when every fetch has arrived (or fails)
       * and DrainreadyCss's the ready bytes — then restyle once. */
      AwebLog("paint","Layoutgo css_hold ncss=%d subres=%d jshold=%d",
         lc->ncss,lc->subres_dirty?1:0,lc->js_script_hold?1:0);
      if(Cssgated(lc))
      {  /* Script EOFs must drain during CSS hold too — allow_css_apply is
          * still FALSE so ApplyreadyCss no-ops; Tryrunheldscripts still runs. */
         if(lc->js_script_hold || (lc->subres_dirty && lc->allow_css_apply))
            Pollsubres(lc,w,h>0?h:lc->layout_h);
   }
   else
      {  Relayoutkeepdoc(lc,w,h>0?h:lc->layout_h);
         if(lc->nimgs>0) lc->subres_dirty=TRUE;
         /* DrainreadyCss cleared subres_dirty; re-arm for held scripts. */
         if(lc->js_script_hold) lc->subres_dirty=TRUE;
         Startpendingimgs(lc);
         if(lc->subres_dirty)
            Pollsubres(lc,w,h>0?h:lc->layout_h);
      }
      Publishsize(lc,w,h>0?h:lc->layout_h);
   }
   else
   {  if(lc->js_script_hold) lc->subres_dirty=TRUE;
      if(lc->subres_dirty && (lc->allow_css_apply || lc->js_script_hold))
      {  AwebLog("paint","Layoutgo Pollsubres ncss=%d jshold=%d",
            lc->ncss,lc->js_script_hold?1:0);
         Pollsubres(lc,w,h>0?h:lc->layout_h);
      }
      Publishsize(lc,w,h>0?h:lc->layout_h);
   }
   return 0;
}

static void Updatetitle(struct Gocopy *lc,BOOL force)
{  const char *title;
   UBYTE latin[256];
   ULONG srclen,n;
   if(!lc->win || !lc->ldoc) return;
   title=GoDocumentTitle(lc->ldoc);
   if(!title || !title[0]) return;
   if(!force && lc->title_set) return;
   /* Intuition window titles are Amiga Latin-1, not UTF-8. */
   srclen=(ULONG)strlen(title);
   n=AwebUtf8ToAmigaLatin((UBYTE *)title,srclen,latin,sizeof(latin),0UL);
   if(n<1)
   {  /* Fallback: ASCII bytes only. */
      ULONG i,o;
      o=0;
      for(i=0;i<srclen && o+1UL<sizeof(latin);i++)
      {  if((UBYTE)title[i]<0x80) latin[o++]=(UBYTE)title[i];
      }
      latin[o]='\0';
   }
   Asetattrs(lc->win,AOWIN_Title,latin,TAG_END);
   lc->title_set=TRUE;
}

static long Rendergo(struct Gocopy *lc,struct Amrender *amr)
{  struct Coords *coo;
   LONG ox,oy;
   LONG layh;
   ULONG t0s,t0m;
   ULONG tsub;
   int subpasses;

   t0s=0;
   t0m=0;
   tsub=0;
   subpasses=0;
   if(!lc->ready) return 0;
   if(httpdebug) GoProfStamp(&t0s,&t0m);

   coo=Clipcoords(lc->cdv.cframe,amr->coords);
   if(!coo || !coo->rp)
   {  Unclipcoords(coo);
      return 0;
   }

   /* coo->dx/dy already include -Leftpos/-Toppos from the frame. */
   ox=coo->dx+lc->cdv.aox;
   oy=coo->dy+lc->cdv.aoy;

   if(amr->flags&AMRF_DISPTITLE)
      Updatetitle(lc,TRUE);

   /* CSS / image sizes: apply on full paints, not scroll strip updates.
    * Relayoutfast mid-scroll froze en.wikipedia for multi-second pauses.
    * Held <script src=> must also drain on CLEARBG first paints — otherwise
    * html5test waits forever after CSS RELEASE cleared subres_dirty. */
   lc->allow_css_apply=TRUE;
   layh=lc->layout_h>0?lc->layout_h:480;
   if(lc->js_script_hold) lc->subres_dirty=TRUE;
   if(!(amr->flags&AMRF_CLEARBG) || lc->js_script_hold)
   {  int pass;
      ULONG tss,tsm;

      if(httpdebug) GoProfStamp(&tss,&tsm);
      else { tss=0; tsm=0; }
      for(pass=0;pass<GO_SUBRES_PASSES;pass++)
      {  if(!lc->subres_dirty) break;
         if(!Pollsubres(lc,lc->layout_w,layh)) break;
         subpasses++;
      }
      if(httpdebug) tsub=GoProfElapsedMs(tss,tsm);
   }
   Paintgo(lc,coo->rp,coo,ox,oy,amr);

   /* Only re-poke when a COPY is ready but not yet sized into Go.  Poking
    * for every still-loading image + Changedlayout() spun Doupdateframes
    * forever on The Register (system lockup mid-fetch).  In-flight decodes
    * already deliver AOBJ_Changedchild when they finish. */
   if(Imgsneedsize(lc))
   {  lc->subres_dirty=TRUE;
      if(!lc->frame_dirty && lc->frame && lc->copy)
      {  lc->frame_dirty=TRUE;
         Asetattrs(lc->frame,AOBJ_Changedchild,lc->copy,TAG_END);
      }
   }

   Unclipcoords(coo);
   if(httpdebug)
   {  AwebLog("paint",
         "Rendergo flags=0x%04x ox=%ld oy=%ld subpasses=%d subres=%lums total=%lums",
         (unsigned)amr->flags,ox,oy,subpasses,
         (unsigned long)tsub,(unsigned long)GoProfElapsedMs(t0s,t0m));
   }
   return 0;
}

/* Grow (dmin*) to cover paint items under hover leaf hover_id. */
static void Hoverdamageadd(struct Gocopy *lc,ULONG hover_id,
   LONG *dminx,LONG *dminy,LONG *dmaxx,LONG *dmaxy,BOOL *any)
{  int i;
   if(!lc || !hover_id || !any) return;
   for(i=0;i<lc->paint.n;i++)
   {  GoItem *li=&lc->paint.items[i];
      LONG x0,y0,x1,y1;
      if(li->node_id==0) continue;
      if(!GoNodeIsUnder(lc->ldoc,li->node_id,hover_id)) continue;
      if(li->flags&GOIF_DOC_BG) continue;
      x0=li->x;
      y0=li->y;
      x1=li->x+li->w-1;
      y1=li->y+li->h-1;
      if(x0<*dminx) *dminx=x0;
      if(y0<*dminy) *dminy=y0;
      if(x1>*dmaxx) *dmaxx=x1;
      if(y1>*dmaxy) *dmaxy=y1;
      *any=TRUE;
   }
}

/* CSS :hover via NF_HOVER — paint-only restyle when the target changes.
 * Paints in-place with soft damage.  Do NOT route through Changedlayout. */
static void Updatehovergo(struct Gocopy *lc,LONG x,LONG y)
{  ULONG id;
   ULONG old_id;
   LONG w,h;
   struct Coords coords={0};
   struct Amrender amr;
   LONG ox,oy;
   LONG dminx,dminy,dmaxx,dmaxy;
   BOOL any;

   if(!lc || !lc->ldoc || !lc->ready) return;
   w=lc->layout_w;
   h=lc->layout_h;
   if(w<1 && lc->frame) w=(LONG)Agetattr(lc->frame,AOBJ_Width);
   if(h<1 && lc->frame) h=(LONG)Agetattr(lc->frame,AOBJ_Height);
   /* Size check before GoSetHover — otherwise NF_HOVER changes with no
    * repaint and :hover colours stick until the next successful update. */
   if(w<64 || h<64) return;

   old_id=GoHoverNodeId(lc->ldoc);
   id=GoHitElementAt(lc->ldoc,x,y);
   if(old_id==id) return;

   /* Damage from the PRE-restyle paint (old :hover ink) before the cascade
    * drops hover backgrounds that shrink the post-restyle bounds. */
   dminx=0x7fffffffL;
   dminy=0x7fffffffL;
   dmaxx=-0x7fffffffL;
   dmaxy=-0x7fffffffL;
   any=FALSE;
   Hoverdamageadd(lc,old_id,&dminx,&dminy,&dmaxx,&dmaxy,&any);

   if(!GoSetHover(lc->ldoc,id)) return;
   if(!Relayoutfast(lc,w,h,TRUE))
   {  /* Restyle/paint failed — revert NF_HOVER and re-resolve so el->style
       * matches the still-on-screen (old) paint list. */
      (void)GoSetHover(lc->ldoc,old_id);
      (void)Relayoutfast(lc,w,h,TRUE);
      return;
   }

   /* Union post-restyle bounds for old∪new (new :hover ink). */
   Hoverdamageadd(lc,old_id,&dminx,&dminy,&dmaxx,&dmaxy,&any);
   Hoverdamageadd(lc,id,&dminx,&dminy,&dmaxx,&dmaxy,&any);

   Framecoords(lc->cdv.cframe,&coords);
   if(!coords.rp) return;
   ox=coords.dx+lc->cdv.aox;
   oy=coords.dy+lc->cdv.aoy;
   memset(&amr,0,sizeof(amr));
   amr.method=AOM_RENDER;
   amr.coords=&coords;
   amr.flags=0;
   amr.rect.maxx=-1;
   amr.rect.maxy=-1;
   if(any)
   {  /* Pad for underline / AA; un-hover must wipe old ink fully. */
      if(dminx>4) dminx-=4;
      else dminx=0;
      if(dminy>4) dminy-=4;
      else dminy=0;
      dmaxx+=4;
      dmaxy+=4;
      amr.rect.minx=dminx;
      amr.rect.miny=dminy;
      amr.rect.maxx=dmaxx;
      amr.rect.maxy=dmaxy;
      lc->hover_dmg_minx=dminx;
      lc->hover_dmg_miny=dminy;
      lc->hover_dmg_maxx=dmaxx;
      lc->hover_dmg_maxy=dmaxy;
      lc->hover_dmg_valid=TRUE;
   }
   else if(old_id!=0 && id==0 && lc->hover_dmg_valid)
   {  /* Un-hover: reuse last hover damage so old :hover ink is wiped. */
      amr.rect.minx=lc->hover_dmg_minx;
      amr.rect.miny=lc->hover_dmg_miny;
      amr.rect.maxx=lc->hover_dmg_maxx;
      amr.rect.maxy=lc->hover_dmg_maxy;
      lc->hover_dmg_valid=FALSE;
   }
   else if(old_id!=0 && id==0)
   {  /* Last resort — pointer-local wipe. */
      amr.rect.minx=x-8;
      amr.rect.miny=y-8;
      amr.rect.maxx=x+8;
      amr.rect.maxy=y+8;
      if(amr.rect.minx<0) amr.rect.minx=0;
      if(amr.rect.miny<0) amr.rect.miny=0;
   }
   if(id==0) lc->hover_dmg_valid=FALSE;
   lc->js_soft_paint=TRUE;
   Paintgo(lc,coords.rp,&coords,ox,oy,&amr);
}

static long Hittestgo(struct Gocopy *lc,struct Amhittest *amh)
{  GoHit hit;
   LONG x,y;
   struct Coords coords={0};
   struct Gofield *fld;
   void *link;

   if(!lc->ready || !lc->ldoc) return AMHR_NOHIT;
   Framecoords(lc->cdv.cframe,&coords);
   /* coords.dx/dy already include scroll; do not add Toppos again. */
   x=amh->xco-coords.dx-lc->cdv.aox;
   y=amh->yco-coords.dy-lc->cdv.aoy;

   /* Update :hover before link/field hit routing. */
   Updatehovergo(lc,x,y);

   /* Form fields take priority — real AOTP_INPUT / AOTP_BUTTON hit tests. */
   fld=Fieldat(lc,x,y);
   if(fld && fld->field)
      return (long)AmethodA(fld->field,amh);

   /* Inline IFRAME children. */
   {  int i;
      for(i=0;i<lc->niframes;i++)
      {  struct Goiframe *ifr=&lc->iframes[i];
         if(!ifr->frame) continue;
         if(x>=ifr->x && y>=ifr->y && x<ifr->x+ifr->w && y<ifr->y+ifr->h)
            return (long)AmethodA(ifr->frame,amh);
      }
   }

   if(!GoHitTest(lc->ldoc,x,y,&hit))
   {  lc->collapse_node=0;
      return AMHR_NOHIT;
   }

   /* <label> / <input type=image> — real Element* only.  GOIF_BGIMAGE
    * node_ids are XOR'd and must not be passed to GoElementTagName. */
   if(hit.node_id && !(hit.flags&GOIF_BGIMAGE))
   {  const char *tag=GoElementTagName(lc->ldoc,hit.node_id);
      if(tag && STRIEQUAL((UBYTE *)tag,"label"))
      {  ULONG cid=GoLabelControlId(lc->ldoc,hit.node_id);
         int i;
         for(i=0;i<lc->nfields;i++)
         {  if(lc->fields[i].node_id==cid && lc->fields[i].field)
               return (long)AmethodA(lc->fields[i].field,amh);
         }
      }
      /* <input type=image> — forward to the form-bound AOTP_COPY. */
      if(tag && STRIEQUAL((UBYTE *)tag,"input"))
      {  const char *type=GoElementAttr(lc->ldoc,hit.node_id,"type");
         if(type && STRIEQUAL((UBYTE *)type,"image"))
         {  int i;
            for(i=0;i<lc->nimgs;i++)
            {  if(lc->imgs[i].node_id==hit.node_id && lc->imgs[i].copy)
                  return (long)AmethodA(lc->imgs[i].copy,amh);
            }
         }
      }
   }

   if(!hit.href)
   {  lc->collapse_node=0;
      return AMHR_NOHIT;
   }

   /* Synthetic burger hit — gocopy becomes the active object on click. */
   if(STRIEQUAL((UBYTE *)hit.href,"awebgo:collapse"))
   {  lc->collapse_node=hit.node_id;
      if(amh->oldobject==lc)
         return AMHR_OLDHIT;
      if(amh->amhr)
      {  amh->amhr->object=lc;
         if(amh->amhr->text) FREE(amh->amhr->text);
         amh->amhr->text=Dupstr("Menu",-1);
         if(prefs.browser.handpointer) amh->amhr->ptrtype=APTR_HAND;
      }
      return AMHR_NEWHIT;
   }

   lc->collapse_node=0;
   /* Alink while this href is the hit target; cleared on inactive. */
   GoSetHrefActive(lc->ldoc,hit.href,TRUE);
   /* Hand off to AOTP_LINK so link.c owns follow / visited / popup. */
   link=Ensurelink(lc,hit.href);
   if(!link) return AMHR_NOHIT;
   return (long)AmethodA(link,amh);
}

static long Goactivego(struct Gocopy *lc,struct Amgoactive *amg)
{  ULONG node;
   LONG w,h;
   (void)amg;
   /* Toggle on press (not SELECTUP) so a missed re-hit cannot cancel. */
   node=lc->collapse_node;
   lc->collapse_node=0;
   if(!node || !lc->ldoc)
      return AMR_NOREUSE;
   if(!GoToggleCollapse(lc->ldoc,node))
      return AMR_NOREUSE;
   w=lc->layout_w;
   h=lc->layout_h;
   if(w<1 && lc->frame) w=(LONG)Agetattr(lc->frame,AOBJ_Width);
   if(h<1 && lc->frame) h=(LONG)Agetattr(lc->frame,AOBJ_Height);
   if(w<1) w=640;
   if(h<1) h=480;
   /* Full Relayoutkeepdoc: collapse toggles display and needs box_build. */
   if(Relayoutkeepdoc(lc,w,h) && lc->frame && lc->copy)
   {  lc->frame_dirty=TRUE;
      /* Mark dirty then Updatecopy immediately so fr->doch / scrollers see
       * the new content height before the next event tick. */
      Asetattrs(lc->frame,AOBJ_Changedchild,lc->copy,TAG_END);
      Asetattrs(lc->frame,AOFRM_Updatecopy,TRUE,TAG_END);
   }
   return AMR_NOREUSE;
}

static long Handleinputgo(struct Gocopy *lc,struct Aminput *ami)
{  (void)lc;
   (void)ami;
   return AMR_NOREUSE;
}

static long Goinactivego(struct Gocopy *lc)
{  lc->collapse_node=0;
   Freehit(lc);
   if(lc->ldoc)
   {  GoClearHrefActive(lc->ldoc);
      GoClearHover(lc->ldoc);
   }
   return 0;
}

static long Setgo(struct Gocopy *lc,struct Amset *ams)
{  struct TagItem *tag,*tstate=ams->tags;
   while(tag=NextTagItem(&tstate))
   {  switch(tag->ti_Tag)
      {  case AOCDV_Copy:
            lc->copy=(void *)tag->ti_Data;
            break;
         case AOCDV_Sourcedriver:
            lc->sdriver=(void *)tag->ti_Data;
            break;
         case AOBJ_Frame:
            lc->frame=(void *)tag->ti_Data;
            break;
         case AOBJ_Cframe:
            lc->cdv.cframe=(struct Aobject *)tag->ti_Data;
            break;
         case AOBJ_Window:
            lc->win=(void *)tag->ti_Data;
            break;
         case AOGO_Srcupdate:
            /* Anubis first on EOF — never Rebuild the wall page (its CSS/img
             * fetches raced pass-challenge and locked the browser). */
            if(Tryanubis(lc))
               break;
            {  LONG w=lc->layout_w;
               LONG h=lc->layout_h;
               if(w<1 && lc->frame) w=(LONG)Agetattr(lc->frame,AOBJ_Width);
               if(h<1 && lc->frame) h=(LONG)Agetattr(lc->frame,AOBJ_Height);
               if(w<1) w=640;
               if(h<1) h=480;
               if(Rebuild(lc,w,h) && lc->frame)
               {  lc->frame_dirty=TRUE;
                  Asetattrs(lc->frame,AOBJ_Changedchild,lc->copy,TAG_END);
                  /* After Rebuild (styled paint or CSS hold) ensure the
                   * event loop runs Updatecopy — otherwise a hold that
                   * ends via Extref never re-enters Layoutgo either. */
                  Changedlayout();
               }
            }
            break;
         case AOGO_Reload:
            Freedoc(lc,TRUE);
            break;
         case AOBJ_Changedchild:
            /* Coalesce: Aminet fires this once per icon decode. One frame
             * poke batches them into a single Updatecopy; Pollsubres then
             * relayouts only if intrinsic sizes actually changed.
             * While in_subres, only mark dirty — Startimgcopy mid-layout
             * must not poke the frame (nested Updatecopy killed OS3). */
            lc->subres_dirty=TRUE;
            /* Script Docext EOF also lands here via Extref — stash bodies
             * before HTML Rebuild / memory pressure drops the Docext. */
            if(lc->nscripts>0)
               Cachescriptbodies(lc);
            if(lc->in_subres)
               break;
            /* CSS Extref EOF lands here — free the serial pipe for the next
             * sheet before images (images still wait on css_hold). */
            Startpendingcss(lc);
            Startpendingimgs(lc);
            if(!lc->frame_dirty && lc->frame && lc->copy)
            {  lc->frame_dirty=TRUE;
               Asetattrs(lc->frame,AOBJ_Changedchild,lc->copy,TAG_END);
            }
            break;
      }
   }
   return 0;
}

/* AOM_UPDATE: CSS hold timer and QuickJS setTimeout pump. */
static long Updatego(struct Gocopy *lc,struct Amset *ams)
{  struct TagItem *tag,*tstate=ams->tags;
   while(tag=NextTagItem(&tstate))
   {  switch(tag->ti_Tag)
      {  case AOTIM_Ready:
            /* Legacy unmapped timer — treat as CSS hold. */
            if(tag->ti_Data) Csstimeout(lc);
            break;
         case AOGO_Csstimerready:
            if(tag->ti_Data) Csstimeout(lc);
            break;
         case AOGO_Jstimerready:
            if(tag->ti_Data) Jstimeout(lc);
            break;
      }
   }
   return 0;
}

static long Getgo(struct Gocopy *lc,struct Amset *ams)
{  struct TagItem *tag,*tstate=ams->tags;
   while(tag=NextTagItem(&tstate))
   {  switch(tag->ti_Tag)
      {  case AOCDV_Ready:
            /* TRUE once we have a parsed tree, even during the stylesheet
             * first-paint hold.  Layoutcopy only forwards AOM_LAYOUT when
             * Ready is set; returning FALSE here prevented Layoutgo from
             * ever running Cssgated after CSS arrived (blank first load). */
            PUTATTR(tag,BOOLVAL(lc->ready || lc->ldoc!=NULL));
            break;
         case AOCDV_Shapes:
            /* TRUE so Hittestcopy forwards pointer hits to this driver
             * (links via AOTP_LINK, form fields via AOTP_INPUT/BUTTON). */
            PUTATTR(tag,TRUE);
            break;
         case AOCDV_Title:
            PUTATTR(tag,GoDocumentTitle(lc->ldoc));
            break;
         case AOCDV_Hlayout:
         case AOCDV_Vlayout:
            PUTATTR(tag,TRUE);
            break;
      }
   }
   return 0;
}

static long Notifygo(struct Gocopy *lc,struct Amnotify *amn)
{  if(amn->nmsg && amn->nmsg->method==AOM_SET)
      return Setgo(lc,(struct Amset *)amn->nmsg);
   return 0;
}

static struct Gocopy *Newgo(struct Amset *ams)
{  struct Gocopy *lc;
   if(lc=Allocobject(AOTP_GOCOPY,sizeof(struct Gocopy),ams))
   {  lc->css_hold=TRUE;
      lc->allow_css_apply=FALSE;
      lc->in_subres=FALSE;
      lc->nbgimgs=0;
      Setgo(lc,ams);
   }
   return lc;
}

static void Disposego(struct Gocopy *lc)
{  Freedoc(lc,TRUE);
   Amethodas(AOTP_OBJECT,lc,AOM_DISPOSE);
}

static long Dispatch(struct Gocopy *lc,struct Amessage *amsg)
{  long result=0;
   switch(amsg->method)
   {  case AOM_NEW:
         result=(long)Newgo((struct Amset *)amsg);
         break;
      case AOM_SET:
         result=Setgo(lc,(struct Amset *)amsg);
         break;
      case AOM_UPDATE:
         result=Updatego(lc,(struct Amset *)amsg);
         break;
      case AOM_GET:
         result=Getgo(lc,(struct Amset *)amsg);
         break;
      case AOM_MEASURE:
         result=Measurego(lc,(struct Ammeasure *)amsg);
         break;
      case AOM_LAYOUT:
         result=Layoutgo(lc,(struct Amlayout *)amsg);
         break;
      case AOM_RENDER:
         result=Rendergo(lc,(struct Amrender *)amsg);
         break;
      case AOM_HITTEST:
         result=Hittestgo(lc,(struct Amhittest *)amsg);
         break;
      case AOM_GOACTIVE:
         result=Goactivego(lc,(struct Amgoactive *)amsg);
         break;
      case AOM_HANDLEINPUT:
         result=Handleinputgo(lc,(struct Aminput *)amsg);
         break;
      case AOM_GOINACTIVE:
         result=Goinactivego(lc);
         break;
      case AOM_NOTIFY:
         result=Notifygo(lc,(struct Amnotify *)amsg);
         break;
      case AOM_DISPOSE:
         Disposego(lc);
         break;
      case AOM_DEINSTALL:
         Freegocopyfonts();
         break;
   }
   return result;
}

BOOL Gocopywheel(void *copy,long mousex,long mousey,long dy)
{  struct Gocopy *lc;
   struct Coords coords={0};
   LONG x,y;
   GoPaint newport;

   if(!copy || dy==0) return FALSE;
   lc=(struct Gocopy *)Agetattr(copy,AOCPY_Driver);
   if(!lc || ((struct Aobject *)lc)->objecttype!=AOTP_GOCOPY)
      return FALSE;
   if(!lc->ready || !lc->ldoc) return FALSE;
   Framecoords(lc->cdv.cframe,&coords);
   x=mousex-coords.dx-lc->cdv.aox;
   y=mousey-coords.dy-lc->cdv.aoy;
   if(!GoWheelAt(lc->ldoc,x,y,dy))
      return FALSE;
   /* Rebuild paint at the new nested scroll; soft-paint the viewport. */
   newport.items=NULL;
   newport.n=0;
   newport.width=0;
   newport.height=0;
   if(!GoBuildPaint(lc->ldoc,&newport))
      return TRUE;
   Freepaint(lc);
   lc->paint=newport;
   lc->paint_scroll=-1;
   lc->js_soft_paint=TRUE;
   if(lc->frame && lc->copy)
   {  lc->frame_dirty=TRUE;
      Asetattrs(lc->frame,AOBJ_Changedchild,lc->copy,TAG_END);
      Changedlayout();
   }
   return TRUE;
}

BOOL Installgocopy(void)
{  if(!Amethod(NULL,AOM_INSTALL,AOTP_GOCOPY,Dispatch)) return FALSE;
   go_installed=TRUE;
   /* Ensure faces/RastPorts are cleared before FreeTTEngine CloseLibrary. */
   TTEngineSetPreClose(Freegocopyfonts);
   return TRUE;
}

BOOL Godriversready(void)
{  return go_installed;
}
