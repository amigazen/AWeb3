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

/* mtimgsource.c - AOTP_MTIMGSOURCE: all picture MIMEs via mediatypes.library
 *
 * ListMediaTypes(MTLT_Interface, MTIID_PICTURE) (+ aliases) builds the
 * session MIME table; source.c routes matches here.  Classic
 * AOTP_IMGSOURCE remains for everything else.  struct Imgsource is first
 * so AOTP_IMGCOPY can peek bitmap/size.
 *
 * Decode: async SubmitMTJobA (pooled MTDecode worker).  Remap takes
 * AOAPP_Semaphore via Obtaintasksemaphore.  AOSRC_Memory reports
 * encoded + MTImage derived (Chip/Fast) + local friend BitMap so
 * source.c totalmemory / Flushexcess see the full cost.
 */

#include "aweb.h"
#include "source.h"
#include "sourcedriver.h"
#include "copy.h"
#include "url.h"
#include "file.h"
#include "imgprivate.h"
#include "application.h"
#include "task.h"
#include "fetch.h"
#include "object.h"
#include "aweblog.h"

#include <string.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <exec/lists.h>
#include <dos/dos.h>
#include <graphics/gfx.h>
#include <graphics/rastport.h>
#include <proto/exec.h>
#include <proto/alib.h>
#include <proto/graphics.h>
#include <proto/utility.h>
#include <proto/intuition.h>

#include <libraries/mediatypes.h>
#include <libraries/mediatypesclass.h>
#include <libraries/mtimage.h>
#include <libraries/mtsource.h>
#include <libraries/mtinterface.h>
#include <proto/mediatypes.h>

/*------------------------------------------------------------------------*/

struct Library *MediaTypesBase;

#define MT_MIME_MAX  24
#define MT_MIME_LEN  40

struct Mtimgsource
{  struct Imgsource ims;           /* must be first — imgcopy peeks these fields */
   Object *mtobj;
   struct MTImage *mtimage;
   UBYTE mime[MT_MIME_LEN];       /* Content-Type used for NewMTObjectA */
   long out_w;                    /* MTJA_OutWidth hint (0 = native) */
   long out_h;                    /* MTJA_OutHeight hint (0 = native) */
   BOOL animating;                /* registered with PulseMTAnimations */
   ULONG anim_gen;                /* last seen mti_AnimGeneration */
};

/* Host-side autoplay list: Pulse advances MTImage; we remap BitMaps. */
struct Mtimganimnode
{  struct MinNode node;
   struct Mtimgsource *mt;
};

static struct SignalSemaphore mtimgscreensema;
static struct Screen *mtimgscreen;
static BOOL mtimgtried;
static BOOL mtimgok;
static UBYTE mtmimes[MT_MIME_MAX][MT_MIME_LEN];
static short nmtmimes;
static struct MinList mtimganims;
static BOOL mtimganiminited;
static ULONG mtimgtickms;         /* synthetic ms clock from IntuiTicks */

static UBYTE *Copymaskplane(struct MTImage *img,struct BitMap *bm,long *addmem);

#define AOMTP_Dummy        AOBJ_DUMMYTAG(AOTP_MTIMGSOURCE)
#define AOMTP_Bitmap       (AOMTP_Dummy+1)
#define AOMTP_Mask         (AOMTP_Dummy+2)
#define AOMTP_Width        (AOMTP_Dummy+3)
#define AOMTP_Height       (AOMTP_Dummy+4)
#define AOMTP_Depth        (AOMTP_Dummy+5)
#define AOMTP_Memsize      (AOMTP_Dummy+6)
#define AOMTP_Ourmask      (AOMTP_Dummy+7)

/*------------------------------------------------------------------------*/

static void Addcachedmime(STRPTR mime)
{  short i;

   if(!mime || !*mime || nmtmimes>=MT_MIME_MAX) return;
   for(i=0;i<nmtmimes;i++)
   {  if(STRIEQUAL(mtmimes[i],mime)) return;
   }
   strncpy(mtmimes[nmtmimes],mime,MT_MIME_LEN-1);
   mtmimes[nmtmimes][MT_MIME_LEN-1]='\0';
   nmtmimes++;
}

/* Interrogate mediatypes once per session for picture-capable MIME types. */
static void Probepicturemimes(void)
{  struct TagItem tags[2];
   struct TagItem empty[1];
   struct List *types;
   struct Node *n;
   struct MTTypeNode *tn;
   struct MediaType *mt;
   static const char *aliases[]=
   {  "image/x-png","image/jpg","image/pjpeg","image/svg",NULL
   };
   const char **ap;

   nmtmimes=0;
   tags[0].ti_Tag=MTLT_Interface;
   tags[0].ti_Data=MTIID_PICTURE;
   tags[1].ti_Tag=TAG_END;
   tags[1].ti_Data=0;
   types=ListMediaTypesA(tags);
   if(types)
   {  for(n=types->lh_Head;n->ln_Succ;n=n->ln_Succ)
      {  tn=(struct MTTypeNode *)n;
         if(tn->mtyn_MIME) Addcachedmime(tn->mtyn_MIME);
      }
      FreeMediaTypeList(types);
   }
   /* Primary MIME from the list omits common aliases; resolve those too. */
   empty[0].ti_Tag=TAG_END;
   empty[0].ti_Data=0;
   for(ap=aliases;*ap;ap++)
   {  mt=FindMediaTypeByMIMEA((STRPTR)*ap,empty);
      if(mt && MediaTypeHasInterface(mt,MTIID_PICTURE)>=1)
      {  Addcachedmime((STRPTR)*ap);
      }
   }
   if(httpdebug)
   {  short i;
      AwebLog("img","Mtimg: session picture MIMEs=%ld", (long)nmtmimes);
      for(i=0;i<nmtmimes;i++)
      {  AwebLog("img","Mtimg:   %s",mtmimes[i]);
      }
   }
}

BOOL Mtimgsourceavailable(void)
{  if(!mtimgtried)
   {  mtimgtried=TRUE;
      MediaTypesBase=OpenLibrary(MEDIATYPESNAME,MEDIATYPES_VERSION);
      if(MediaTypesBase)
      {  Probepicturemimes();
         mtimgok=BOOLVAL(nmtmimes>0);
         if(!mtimgok)
         {  CloseLibrary(MediaTypesBase);
            MediaTypesBase=NULL;
         }
      }
      else mtimgok=FALSE;
   }
   return mtimgok;
}

/* TRUE if Content-Type was offered by mediatypes as a picture this session. */
BOOL Mtimgsourcehandles(UBYTE *mime)
{  UBYTE buf[MT_MIME_LEN];
   UBYTE *sc;
   short i;

   if(!mime || !*mime) return FALSE;
   if(!Mtimgsourceavailable()) return FALSE;
   strncpy(buf,mime,MT_MIME_LEN-1);
   buf[MT_MIME_LEN-1]='\0';
   sc=strchr(buf,';');
   if(sc) *sc='\0';
   for(i=0;i<nmtmimes;i++)
   {  if(STRIEQUAL(mtmimes[i],buf)) return TRUE;
   }
   return FALSE;
}

/* HTTPDEBUG timing (facility "img"). Seconds and micros kept apart —
 * Amiga epoch seconds * 1000 overflows ULONG. */
static ULONG Mtimgelapsedms(ULONG s0,ULONG m0)
{  ULONG s1,m1,ds,dm;

   CurrentTime(&s1,&m1);
   if(s1<s0 || (s1==s0 && m1<m0)) return 0;
   ds=s1-s0;
   if(m1>=m0) dm=(m1-m0)/1000UL;
   else
   {  ds--;
      dm=(1000000UL-m0+m1)/1000UL;
   }
   return ds*1000UL+dm;
}

static void Closemediatypes(void)
{  if(MediaTypesBase)
   {  CloseLibrary(MediaTypesBase);
      MediaTypesBase=NULL;
   }
   mtimgok=FALSE;
   mtimgtried=FALSE;
   nmtmimes=0;
}

static void Bindmime(struct Mtimgsource *mt)
{  void *url;
   UBYTE *ctype;
   UBYTE *sc;

   if(!mt || mt->mime[0]) return;
   if(!mt->ims.source) return;
   url=(void *)Agetattr(mt->ims.source,AOSRC_Url);
   if(!url) return;
   ctype=(UBYTE *)Agetattr(url,AOURL_Contenttype);
   if(!ctype || !*ctype) return;
   strncpy(mt->mime,ctype,MT_MIME_LEN-1);
   mt->mime[MT_MIME_LEN-1]='\0';
   sc=strchr(mt->mime,';');
   if(sc) *sc='\0';
}

static void Freeramdata(struct Imgsource *ims)
{  if(ims->ramdata)
   {  Freemem(ims->ramdata);
      ims->ramdata=NULL;
   }
   ims->ramsize=0;
   ims->ramalloc=0;
}

static BOOL Appendramdata(struct Imgsource *ims,UBYTE *data,long length)
{  UBYTE *nbuf;
   long need,newalloc;

   if(!data || length<=0) return TRUE;
   need=ims->ramsize+length;
   if(need>ims->ramalloc)
   {  newalloc=ims->ramalloc?ims->ramalloc*2:4096;
      while(newalloc<need) newalloc*=2;
      nbuf=Allocmem(newalloc,MEMF_PUBLIC);
      if(!nbuf) return FALSE;
      if(ims->ramdata && ims->ramsize>0)
      {  memcpy(nbuf,ims->ramdata,ims->ramsize);
      }
      if(ims->ramdata) Freemem(ims->ramdata);
      ims->ramdata=nbuf;
      ims->ramalloc=newalloc;
   }
   memcpy(ims->ramdata+ims->ramsize,data,length);
   ims->ramsize+=length;
   if(ims->source)
   {  Asetattrs(ims->source,AOSRC_Memory,ims->ramsize,TAG_END);
   }
   return TRUE;
}

static void Trybindlocalfile(struct Imgsource *ims,struct Amsrcupdate *ams)
{  void *url;
   UBYTE *urlname;

   url=(void *)Agetattr(ims->source,AOSRC_Url);
   if(!url) return;
   urlname=(UBYTE *)Agetattr(url,AOURL_Url);
   if(urlname && (ims->filename=Urllocalfilename(urlname)))
   {  ims->flags|=IMSF_CACHEFILE;
      if(ams) Asetattrs(ams->fetch,AOFCH_Cancellocal,TRUE,TAG_END);
   }
}

static void Mtimganimensure(void)
{  if(mtimganiminited) return;
   NewList((struct List *)&mtimganims);
   mtimganiminited=TRUE;
}

static void Mtimgstopanim(struct Mtimgsource *mt)
{  struct Mtimganimnode *n;
   struct Mtimganimnode *next;

   if(!mt || !mt->animating) return;
   if(mtimganiminited)
   {  for(n=(struct Mtimganimnode *)mtimganims.mlh_Head;
         n->node.mln_Succ;
         n=next)
      {  next=(struct Mtimganimnode *)n->node.mln_Succ;
         if(n->mt==mt)
         {  Remove((struct Node *)n);
            FREE(n);
            break;
         }
      }
   }
   if(mt->mtobj && MediaTypesBase)
   {  UnregisterMTAnimation(mt->mtobj);
   }
   mt->animating=FALSE;
}

static void Mtimgstartanim(struct Mtimgsource *mt)
{  struct Mtimganimnode *n;
   struct TagItem tags[2];

   if(!mt || !mt->mtobj || !mt->mtimage || !MediaTypesBase) return;
   if(mt->animating) return;
   if(mt->mtimage->mti_FrameCount<2)
   {  if(httpdebug)
      {  AwebLog("img","Mtimg: anim skip %s frames=%lu (need>=2)",
            mt->mime,(unsigned long)mt->mtimage->mti_FrameCount);
      }
      return;
   }

   tags[0].ti_Tag=MTA_PlayMode;
   tags[0].ti_Data=MTPLAY_LOOP;
   tags[1].ti_Tag=TAG_END;
   tags[1].ti_Data=0;
   SetMTAttrsA(mt->mtobj,NULL,NULL,tags);
   RegisterMTAnimation(mt->mtobj);

   Mtimganimensure();
   n=ALLOCTYPE(struct Mtimganimnode,1,MEMF_PUBLIC|MEMF_CLEAR);
   if(n)
   {  n->mt=mt;
      AddTail((struct List *)&mtimganims,(struct Node *)n);
   }
   mt->animating=TRUE;
   mt->anim_gen=mt->mtimage->mti_AnimGeneration;
   if(httpdebug)
   {  AwebLog("img","Mtimg: anim start %s frames=%lu delay=%lu gen=%lu",
         mt->mime,
         (unsigned long)mt->mtimage->mti_FrameCount,
         (unsigned long)mt->mtimage->mti_FrameDelay,
         (unsigned long)mt->anim_gen);
   }
}

/* Remap current MTImage master into the existing friend BitMap. */
static void Mtimgremapframe(struct Mtimgsource *mt)
{  struct Screen *scr;
   struct RastPort rp;
   struct TagItem drawtags[2];
   long maskmem;
   UBYTE *newmask;

   if(!mt || !mt->mtimage || !mt->ims.bitmap) return;
   ObtainSemaphore(&mtimgscreensema);
   scr=mtimgscreen;
   ReleaseSemaphore(&mtimgscreensema);
   if(!scr || !Agetattr(Aweb(),AOAPP_Screenvalid)) return;

   InitRastPort(&rp);
   rp.BitMap=mt->ims.bitmap;
   drawtags[0].ti_Tag=MTIA_Screen;
   drawtags[0].ti_Data=(ULONG)scr;
   drawtags[1].ti_Tag=TAG_END;
   drawtags[1].ti_Data=0;
   if(DrawMTImageA(&rp,mt->mtimage,NULL,NULL,drawtags)!=MTERROR_OK) return;

   /* Refresh CHIP mask if the frame has alpha. */
   if(mt->ims.flags&IMSF_OURMASK)
   {  newmask=Copymaskplane(mt->mtimage,mt->ims.bitmap,&maskmem);
      if(newmask)
      {  if(mt->ims.mask) FREE(mt->ims.mask);
         mt->ims.mask=newmask;
      }
   }
   /* In-place BitMap update: force immediate blit (not deferred layout). */
   Anotifyset(mt->ims.source,AOIMP_Animframe,TRUE,TAG_END);
}

/* IntuiTicks → PulseMTAnimations → remap any advanced multi-frame pictures. */
void Mtimgpulseanimations(void)
{  struct Mtimganimnode *n;
   struct Mtimganimnode *next;
   struct Mtimgsource *mt;
   ULONG advanced;

   if(!MediaTypesBase || !mtimganiminited) return;
   if(!Awebactive()) return;

   mtimgtickms+=100; /* ~one IntuiTick */
   advanced=PulseMTAnimations(mtimgtickms);
   if(advanced==0) return;

   for(n=(struct Mtimganimnode *)mtimganims.mlh_Head;
      n->node.mln_Succ;
      n=next)
   {  next=(struct Mtimganimnode *)n->node.mln_Succ;
      mt=n->mt;
      if(!mt || !mt->mtimage || !mt->animating) continue;
      if(mt->mtimage->mti_PlayMode==MTPLAY_OFF)
      {  Mtimgstopanim(mt);
         continue;
      }
      if(mt->mtimage->mti_AnimGeneration==mt->anim_gen) continue;
      mt->anim_gen=mt->mtimage->mti_AnimGeneration;
      Mtimgremapframe(mt);
   }
}

/* Drop decoded BitMap / MT object; keep ramdata for re-decode. */
static void Disposedecoded(struct Mtimgsource *mt)
{  struct Imgsource *ims=&mt->ims;

   Mtimgstopanim(mt);
   if(mt->mtimage)
   {  ReleaseMTImage(mt->mtimage);
      mt->mtimage=NULL;
   }
   if(mt->mtobj)
   {  DisposeMTObject(mt->mtobj);
      mt->mtobj=NULL;
   }
   if(ims->bitmap)
   {  FreeBitMap(ims->bitmap);
      ims->bitmap=NULL;
   }
   if(ims->mask && (ims->flags&IMSF_OURMASK))
   {  FREE(ims->mask);
   }
   ims->mask=NULL;
   ims->width=0;
   ims->height=0;
   ims->depth=0;
   ims->flags&=~IMSF_OURMASK;
   if(ims->source)
   {  Asetattrs(ims->source,AOSRC_Memory,ims->ramsize,TAG_END);
   }
}

/*
 * Copy MTImage 1-bit mask into a CHIP plane for BltMaskBitMapRastPort.
 * graphics.doc (3.2): the mask is an AllocRaster()-style plane, i.e.
 * RASSIZE(BMA_WIDTH,1) bytes per row — never divided by depth for
 * interleaved BitMaps. imgcopy's BitMapScale path assumes the same stride.
 * Returns NULL if the image has no alpha mask.
 */
static UBYTE *Copymaskplane(struct MTImage *img,struct BitMap *bm,long *addmem)
{  ULONG srcbpr,dstbpr,h,y,copy;
   UBYTE *dst;
   UBYTE *src;

   *addmem=0;
   if(!img || !img->mti_Mask || !bm) return NULL;
   if(!(img->mti_Flags&MTIF_HAS_MASK)) return NULL;

   h=img->mti_Height;
   srcbpr=((img->mti_Width+15)/16)*2;
   dstbpr=(ULONG)RASSIZE(GetBitMapAttr(bm,BMA_WIDTH),1);
   if(dstbpr==0 || h==0) return NULL;

   dst=ALLOCTYPE(UBYTE,dstbpr*h,MEMF_PUBLIC|MEMF_CHIP|MEMF_CLEAR);
   if(!dst) return NULL;

   src=(UBYTE *)img->mti_Mask;
   copy=srcbpr;
   if(copy>dstbpr) copy=dstbpr;
   for(y=0;y<h;y++)
   {  CopyMem(src+y*srcbpr,dst+y*dstbpr,copy);
   }
   *addmem=(long)(dstbpr*h);
   return dst;
}

/*
 * Bridge for existing imgcopy: friend BitMap + DrawMTImageA remap
 * (MTIA_Screen). Mask from PNG alpha is copied for BltMaskBitMapRastPort.
 */
static BOOL Rgbtombitmap(struct Mtimgsource *mt,struct Screen *screen,
   struct MTImage *img,struct BitMap **outbm,UBYTE **outmask,long *outdepth,
   long *outmem)
{  struct BitMap *friendbm;
   struct BitMap *bm;
   struct RastPort rp;
   struct TagItem drawtags[3];
   ULONG w,h,depth,ready;
   long mem,maskmem;
   UBYTE *mask;

   (void)mt;
   *outbm=NULL;
   *outmask=NULL;
   *outdepth=0;
   *outmem=0;

   if(!img || !img->mti_Master || !screen) return FALSE;
   w=img->mti_Width;
   h=img->mti_Height;
   ready=img->mti_ReadyRows;
   if(w==0 || h==0 || ready==0) return FALSE;

   friendbm=screen->RastPort.BitMap;
   depth=GetBitMapAttr(friendbm,BMA_DEPTH);
   if(depth<1) depth=1;
   if(depth>8) depth=8;

   bm=AllocBitMap((long)w,(long)h,(long)depth,
      BMF_MINPLANES|BMF_DISPLAYABLE|BMF_CLEAR,friendbm);
   if(!bm) return FALSE;

   InitRastPort(&rp);
   rp.BitMap=bm;
   drawtags[0].ti_Tag=MTIA_Screen;
   drawtags[0].ti_Data=(ULONG)screen;
   drawtags[1].ti_Tag=TAG_END;
   drawtags[1].ti_Data=0;

   if(DrawMTImageA(&rp,img,NULL,NULL,drawtags)!=MTERROR_OK)
   {  FreeBitMap(bm);
      return FALSE;
   }

   maskmem=0;
   mask=Copymaskplane(img,bm,&maskmem);
   mem=(long)GetBitMapAttr(bm,BMA_HEIGHT)*GetBitMapAttr(bm,BMA_WIDTH)/8*(long)depth;
   mem+=maskmem;
   *outbm=bm;
   *outmask=mask;
   *outdepth=(long)depth;
   *outmem=mem;
   return TRUE;
}

static BOOL Loadlocalfile(struct Imgsource *ims)
{  BPTR fh;
   LONG len,n;
   UBYTE *buf;

   if(!ims->filename) return FALSE;
   fh=Open(ims->filename,MODE_OLDFILE);
   if(!fh) return FALSE;
   Seek(fh,0,OFFSET_END);
   len=Seek(fh,0,OFFSET_CURRENT);
   Seek(fh,0,OFFSET_BEGINNING);
   if(len<=0)
   {  Close(fh);
      return FALSE;
   }
   buf=Allocmem(len,MEMF_PUBLIC);
   if(!buf)
   {  Close(fh);
      return FALSE;
   }
   n=Read(fh,buf,len);
   Close(fh);
   if(n<=0)
   {  Freemem(buf);
      return FALSE;
   }
   Freeramdata(ims);
   ims->ramdata=buf;
   ims->ramsize=n;
   ims->ramalloc=n;
   return TRUE;
}

/*
 * Wait for async COMPLETE/ERROR.  Ignores MTEV_ROWS.  Abort once on
 * Checktaskbreak / Ctrl-C, then keep draining until the job is DONE so
 * FreeMTJob never races a live MTDecode worker.
 */
static BOOL Waitmtjob(struct MTJob *job,struct MsgPort *port)
{  struct MTEvent *ev;
   ULONG mask;
   ULONG got;
   BOOL ok;
   BOOL done;
   BOOL aborted;

   if(!job || !port) return FALSE;

   ok=FALSE;
   done=FALSE;
   aborted=FALSE;
   mask=(1UL<<port->mp_SigBit)|SIGBREAKF_CTRL_C;

   while(!done)
   {  if(!aborted && Checktaskbreak())
      {  AbortMTJob(job);
         aborted=TRUE;
      }

      /*
       * Queued Abort sets MTJF_DONE and posts ERROR before we Wait.
       * Drain first so we never spin or block forever on a finished job.
       */
      while((ev=GetMTEvent(port))!=NULL)
      {  if(ev->mte_Type==MTEV_COMPLETE)
         {  ok=BOOLVAL(job->mtj_Error==MTERROR_OK);
            done=TRUE;
         }
         else if(ev->mte_Type==MTEV_ERROR)
         {  ok=FALSE;
            done=TRUE;
         }
         /* MTEV_HEADER / MTEV_ROWS: ignore — paint after COMPLETE only. */
         ReplyMTEvent(ev);
      }
      if(done) break;

      if(job->mtj_Flags&MTJF_DONE)
      {  ok=BOOLVAL(job->mtj_Error==MTERROR_OK);
         done=TRUE;
         break;
      }

      got=Wait(mask);
      if(!aborted && ((got&SIGBREAKF_CTRL_C) || Checktaskbreak()))
      {  AbortMTJob(job);
         aborted=TRUE;
      }
   }
   return ok;
}

/* Async mediatypes decode + serialized remap. Does not touch ims bitmap
 * fields — those land on the AWeb task via Updatetaskattrs / AOM_UPDATE. */
static BOOL Decodemt(struct Mtimgsource *mt,struct Screen *screen,
   struct BitMap **outbm,UBYTE **outmask,long *outw,long *outh,
   long *outdepth,long *outmem)
{  struct Imgsource *ims=&mt->ims;
   struct TagItem objtags[6];
   struct TagItem jobtags[8];
   struct TagItem imgtags[2];
   struct MTJob *job;
   struct MTImage *img;
   struct MsgPort *port;
   struct SignalSemaphore *procsema;
   struct Screen *scrnow;
   Object *o;
   struct BitMap *bm;
   UBYTE *mask;
   long depth,mem;
   ULONG ts,tm,tdecode,tremap;
   BOOL jobok;
   BOOL remapped;
   int jn;

   *outbm=NULL;
   *outmask=NULL;
   *outw=*outh=*outdepth=*outmem=0;
   job=NULL;
   img=NULL;
   o=NULL;
   bm=NULL;
   mask=NULL;
   port=NULL;
   procsema=NULL;
   scrnow=NULL;
   remapped=FALSE;
   tdecode=tremap=0;
   CurrentTime(&ts,&tm);

   if(!MediaTypesBase) return FALSE;
   if((!ims->ramdata || ims->ramsize<=0) && ims->filename)
   {  if(!Loadlocalfile(ims)) return FALSE;
   }
   if(!ims->ramdata || ims->ramsize<=0) return FALSE;

   Bindmime(mt);
   if(!mt->mime[0] || !Mtimgsourcehandles(mt->mime)) return FALSE;

   objtags[0].ti_Tag=MTA_SourceType;
   objtags[0].ti_Data=MTST_MEMORY;
   objtags[1].ti_Tag=MTA_SourceAddress;
   objtags[1].ti_Data=(ULONG)ims->ramdata;
   objtags[2].ti_Tag=MTA_SourceSize;
   objtags[2].ti_Data=(ULONG)ims->ramsize;
   objtags[3].ti_Tag=MTA_MIMEType;
   objtags[3].ti_Data=(ULONG)mt->mime;
   objtags[4].ti_Tag=TAG_END;
   objtags[4].ti_Data=0;

   o=NewMTObjectA(NULL,objtags);
   if(!o) return FALSE;

   port=CreateMsgPort();
   if(!port)
   {  DisposeMTObject(o);
      return FALSE;
   }

   jn=0;
   jobtags[jn].ti_Tag=MTJA_Object;
   jobtags[jn++].ti_Data=(ULONG)o;
   jobtags[jn].ti_Tag=MTJA_Sync;
   jobtags[jn++].ti_Data=FALSE;
   jobtags[jn].ti_Tag=MTJA_ReplyPort;
   jobtags[jn++].ti_Data=(ULONG)port;
   /* Visible: prefer decode over background extras when the image is wanted. */
   jobtags[jn].ti_Tag=MTJA_Visible;
   jobtags[jn++].ti_Data=TRUE;
   /* Decode at layout size when the host copy knows AOCDV_Width/Height. */
   if(mt->out_w>0 && mt->out_h>0)
   {  jobtags[jn].ti_Tag=MTJA_OutWidth;
      jobtags[jn++].ti_Data=(ULONG)mt->out_w;
      jobtags[jn].ti_Tag=MTJA_OutHeight;
      jobtags[jn++].ti_Data=(ULONG)mt->out_h;
   }
   jobtags[jn].ti_Tag=TAG_END;
   jobtags[jn].ti_Data=0;

   job=SubmitMTJobA(jobtags);
   if(!job)
   {  DeleteMsgPort(port);
      DisposeMTObject(o);
      return FALSE;
   }

   jobok=Waitmtjob(job,port);
   /* Drain any leftover events before freeing the port. */
   {  struct MTEvent *ev;
      while((ev=GetMTEvent(port))!=NULL)
      {  ReplyMTEvent(ev);
      }
   }
   /* FreeMTJob releases the BOOPSI decoder on this task (V51.1+). */
   FreeMTJob(job);
   DeleteMsgPort(port);
   port=NULL;
   job=NULL;

   if(!jobok || Checktaskbreak())
   {  DisposeMTObject(o);
      return FALSE;
   }

   imgtags[0].ti_Tag=TAG_END;
   imgtags[0].ti_Data=0;
   img=ObtainMTImageA(o,imgtags);
   if(!img || !img->mti_Master)
   {  if(img) ReleaseMTImage(img);
      DisposeMTObject(o);
      return FALSE;
   }

   if(httpdebug)
   {  tdecode=Mtimgelapsedms(ts,tm);
      CurrentTime(&ts,&tm);
   }

   /*
    * Serialize friend-BitMap remap with the rest of AWeb (imgsource uses
    * the same AOAPP_Semaphore).  Decode already finished off-thread.
    */
   procsema=(struct SignalSemaphore *)Agetattr(Aweb(),AOAPP_Semaphore);
   if(procsema && !Obtaintasksemaphore(procsema))
   {  ReleaseMTImage(img);
      DisposeMTObject(o);
      return FALSE;
   }
   ObtainSemaphore(&mtimgscreensema);
   scrnow=mtimgscreen;
   ReleaseSemaphore(&mtimgscreensema);
   if(scrnow && scrnow==screen
      && Agetattr(Aweb(),AOAPP_Screenvalid)
      && !Checktaskbreak())
   {  remapped=Rgbtombitmap(mt,screen,img,&bm,&mask,&depth,&mem);
   }
   if(procsema) ReleaseSemaphore(procsema);

   if(!remapped)
   {  ReleaseMTImage(img);
      DisposeMTObject(o);
      return FALSE;
   }
   if(httpdebug)
   {  tremap=Mtimgelapsedms(ts,tm);
      AwebLog("img","Mtimg: %s %lux%lu fmt=%lu frames=%lu delay=%lu mask=%s enc=%ld mt=%lu (chip=%lu fast=%lu) local=%ld decode=%lums remap=%lums",
         mt->mime,(unsigned long)img->mti_Width,(unsigned long)img->mti_Height,
         (unsigned long)img->mti_PixFmt,
         (unsigned long)img->mti_FrameCount,
         (unsigned long)img->mti_FrameDelay,
         mask?"yes":"no",ims->ramsize,
         (unsigned long)img->mti_Memory,
         (unsigned long)img->mti_MemoryChip,
         (unsigned long)img->mti_MemoryFast,
         mem,(unsigned long)tdecode,(unsigned long)tremap);
   }

   /* Held until Disposedecoded on the AWeb task.
    * AOSRC_Memory = encoded + mediatypes derived + AWeb friend BitMap. */
   mt->mtobj=o;
   mt->mtimage=img;
   *outbm=bm;
   *outmask=mask;
   *outw=(long)img->mti_Width;
   *outh=(long)img->mti_Height;
   *outdepth=depth;
   *outmem=ims->ramsize+(long)img->mti_Memory+mem;
   Mtimgstartanim(mt);
   return TRUE;
}

static void Mtimgtask(struct Mtimgsource *mt)
{  struct BitMap *bm;
   UBYTE *mask;
   long width,height,depth,memsize;
   BOOL ourmask;
   struct Screen *scr;

   bm=NULL;
   mask=NULL;
   width=height=depth=memsize=0;
   ourmask=FALSE;
   scr=NULL;

   /*
    * Screen pointer only here.  Codec Wait is outside AOAPP_Semaphore;
    * Decodemt takes that semaphore only for the remap step.
    */
   ObtainSemaphore(&mtimgscreensema);
   scr=mtimgscreen;
   ReleaseSemaphore(&mtimgscreensema);
   if(scr)
   {  if(Decodemt(mt,scr,&bm,&mask,&width,&height,&depth,&memsize))
      {  if(mask) ourmask=TRUE;
      }
   }

   Updatetaskattrs(
      AOMTP_Bitmap,bm,
      AOMTP_Mask,mask,
      AOMTP_Width,width,
      AOMTP_Height,height,
      AOMTP_Depth,depth,
      AOMTP_Memsize,memsize,
      AOMTP_Ourmask,ourmask,
      TAG_END);
}

static void Startprocess(struct Mtimgsource *mt)
{     ObtainSemaphore(&mtimgscreensema);
   if(!mtimgscreen)
   {  mtimgscreen=(struct Screen *)Agetattr(Aweb(),AOAPP_Screen);
   }
   ReleaseSemaphore(&mtimgscreensema);
   Bindmime(mt);
   if(mt->ims.task=Anewobject(AOTP_TASK,
      AOTSK_Entry,Mtimgtask,
      AOTSK_Name,"AWebMTImg",
      AOTSK_Userdata,mt,
      AOBJ_Target,&mt->ims,
      TAG_END))
   {  Asetattrs(mt->ims.task,AOTSK_Start,TRUE,TAG_END);
   }
}

static void Trydecode(struct Mtimgsource *mt)
{  if(!mt) return;
   if(mt->ims.bitmap) return;
   if(mt->ims.task) return;
   if(!(mt->ims.flags&IMSF_EOF)) return;
   if(mt->ims.flags&IMSF_ERROR) return;
   if(!Agetattr(Aweb(),AOAPP_Screenvalid)) return;
   if(!Mtimgsourceavailable()) return;
   Startprocess(mt);
}

/*------------------------------------------------------------------------*/

static long Setmtimg(struct Mtimgsource *mt,struct Amset *ams)
{  long result;
   struct TagItem *tag,*tstate=ams->tags;
   struct Imgsource *ims=&mt->ims;

   result=Amethodas(AOTP_OBJECT,ims,AOM_SET,ams->tags);
   while(tag=NextTagItem(&tstate))
   {  switch(tag->ti_Tag)
      {  case AOSDV_Source:
            ims->source=(void *)tag->ti_Data;
            mt->mime[0]='\0';
            Bindmime(mt);
            break;
         case AOSDV_Savesource:
            if(ims->filename)
            {  Asetattrs((void *)tag->ti_Data,
                  AOFIL_Copyfile,ims->filename,TAG_END);
            }
            else if(ims->ramdata && ims->ramsize>0)
            {  Asetattrs((void *)tag->ti_Data,
                  AOFIL_Data,ims->ramdata,
                  AOFIL_Datalength,ims->ramsize,
                  AOFIL_Eof,TRUE,TAG_END);
            }
            break;
         case AOAPP_Screenvalid:
            if(tag->ti_Data)
            {  if((ims->flags&IMSF_EOF) && !ims->task
               && Agetattr(ims->source,AOSRC_Displayed))
               {  if(ims->flags&IMSF_EAGERDECODE) Startprocess(mt);
               }
               if((ims->flags&IMSF_EOF) && !ims->task && !ims->bitmap
               && !(ims->flags&IMSF_ERROR)
               && ((ims->flags&IMSF_DECODEWAIT)||(ims->flags&IMSF_EAGERDECODE)))
               {  Trydecode(mt);
               }
            }
            else
            {  ObtainSemaphore(&mtimgscreensema);
               mtimgscreen=NULL;
               ReleaseSemaphore(&mtimgscreensema);
               if(ims->task)
               {  /* Async stop — avoid nested StoptaskWait on exit (see imgsource). */
                  Asetattrs(ims->task,AOTSK_Async,TRUE,AOTSK_Stop,TRUE,TAG_END);
                  ims->task=NULL;
               }
               Disposedecoded(mt);
               Anotifyset(ims->source,AOIMP_Srcupdate,TRUE,TAG_END);
            }
            break;
         case AOSDV_Displayed:
            if(tag->ti_Data && (ims->flags&IMSF_EOF) && !ims->task
            && Agetattr(Aweb(),AOAPP_Screenvalid)
            && (ims->flags&IMSF_EAGERDECODE))
            {  Startprocess(mt);
            }
            break;
         case AOIMS_Eagerdecode:
            SETFLAG(ims->flags,IMSF_EAGERDECODE,tag->ti_Data);
            if(tag->ti_Data && (ims->flags&IMSF_EOF) && !ims->task && !ims->bitmap
            && !(ims->flags&IMSF_ERROR) && Agetattr(Aweb(),AOAPP_Screenvalid))
            {  Startprocess(mt);
            }
            break;
         case AOIMS_Requestdecode:
            if(tag->ti_Data)
            {  ims->flags|=IMSF_DECODEWAIT;
               Trydecode(mt);
            }
            break;
         case AOIMS_OutWidth:
            mt->out_w=(long)tag->ti_Data;
            break;
         case AOIMS_OutHeight:
            mt->out_h=(long)tag->ti_Data;
            break;
      }
   }
   return result;
}

static struct Mtimgsource *Newmtimg(struct Amset *ams)
{  struct Mtimgsource *mt;

   mt=Allocobject(AOTP_MTIMGSOURCE,sizeof(struct Mtimgsource),ams);
   if(mt)
   {  mt->mime[0]='\0';
      Aaddchild(Aweb(),&mt->ims,AOREL_APP_USE_SCREEN);
      Setmtimg(mt,ams);
   }
   return mt;
}

static long Getmtimg(struct Mtimgsource *mt,struct Amset *ams)
{  long result;
   struct TagItem *tag,*tstate=ams->tags;
   struct Imgsource *ims=&mt->ims;

   result=AmethodasA(AOTP_OBJECT,ims,ams);
   while(tag=NextTagItem(&tstate))
   {  switch(tag->ti_Tag)
      {  case AOSDV_Source:
            PUTATTR(tag,ims->source);
            break;
         case AOSDV_Saveable:
            PUTATTR(tag,BOOLVAL(ims->filename || (ims->ramdata && ims->ramsize>0)));
            break;
      }
   }
   return result;
}

static long Updatemtimg(struct Mtimgsource *mt,struct Amset *ams)
{  struct TagItem *tag,*tstate=ams->tags;
   struct Imgsource *ims=&mt->ims;

   while(tag=NextTagItem(&tstate))
   {  switch(tag->ti_Tag)
      {  case AOMTP_Bitmap:
            ims->bitmap=(struct BitMap *)tag->ti_Data;
            break;
         case AOMTP_Mask:
            ims->mask=(UBYTE *)tag->ti_Data;
            break;
         case AOMTP_Width:
            ims->width=tag->ti_Data;
            break;
         case AOMTP_Height:
            ims->height=tag->ti_Data;
            break;
         case AOMTP_Depth:
            ims->depth=tag->ti_Data;
            break;
         case AOMTP_Ourmask:
            SETFLAG(ims->flags,IMSF_OURMASK,tag->ti_Data);
            break;
         case AOMTP_Memsize:
            Asetattrs(ims->source,AOSRC_Memory,tag->ti_Data,TAG_END);
            break;
      }
   }
   Anotifyset(ims->source,AOIMP_Srcupdate,TRUE,TAG_END);
   return 0;
}

static long Srcupdatemtimg(struct Mtimgsource *mt,struct Amsrcupdate *ams)
{  struct TagItem *tag,*tstate=ams->tags;
   struct Imgsource *ims=&mt->ims;
   long length=0;
   UBYTE *data=NULL;
   BOOL eof=FALSE;
   BOOL ready;

   while(tag=NextTagItem(&tstate))
   {  switch(tag->ti_Tag)
      {  case AOURL_Data:
            data=(UBYTE *)tag->ti_Data;
            break;
         case AOURL_Datalength:
            length=tag->ti_Data;
            break;
         case AOURL_Reload:
            ims->flags&=~(IMSF_EOF|IMSF_ERROR|IMSF_DECODEWAIT|IMSF_CACHEFILE);
            if(ims->task)
            {  Adisposeobject(ims->task);
               ims->task=NULL;
            }
            Disposedecoded(mt);
            Freeramdata(ims);
            if(ims->file)
            {  Adisposeobject(ims->file);
               ims->file=NULL;
            }
            ims->filename=NULL;
            mt->mime[0]='\0';
            break;
         case AOURL_Eof:
            if(tag->ti_Data) eof=TRUE;
            break;
         case AOURL_Error:
            SETFLAG(ims->flags,IMSF_ERROR,tag->ti_Data);
            break;
      }
   }

   if(data && length>0 && !(ims->flags&IMSF_CACHEFILE))
   {  if(!ims->filename && !ims->ramdata && !ims->file)
      {  Trybindlocalfile(ims,ams);
      }
      if(!(ims->flags&IMSF_CACHEFILE))
      {  if(!Appendramdata(ims,data,length))
         {  ims->flags|=IMSF_ERROR;
         }
      }
   }

   ready=BOOLVAL((ims->ramsize>0) || ims->filename);
   if(eof && ready && !(ims->flags&IMSF_ERROR))
   {  ims->flags|=IMSF_EOF;
      if(ims->flags&IMSF_EAGERDECODE)
      {  if(!ims->task && Agetattr(Aweb(),AOAPP_Screenvalid))
         {  Startprocess(mt);
         }
      }
      else if(ims->flags&IMSF_DECODEWAIT)
      {  Trydecode(mt);
      }
   }
   return 0;
}

static long Addchildmtimg(struct Mtimgsource *mt,struct Amadd *ama)
{  if(ama->relation==AOREL_SRC_COPY)
   {  if(mt->ims.bitmap)
      {  Asetattrs(ama->child,AOIMP_Srcupdate,TRUE,TAG_END);
      }
   }
   return 0;
}

static void Disposemtimg(struct Mtimgsource *mt)
{  struct Imgsource *ims=&mt->ims;

   if(ims->task) Adisposeobject(ims->task);
   Disposedecoded(mt);
   Freeramdata(ims);
   Asetattrs(ims->source,AOSRC_Memory,0,TAG_END);
   if(ims->file) Adisposeobject(ims->file);
   ims->filename=NULL;
   Aremchild(Aweb(),ims,AOREL_APP_USE_SCREEN);
   Amethodas(AOTP_OBJECT,ims,AOM_DISPOSE);
}

static long Dispatch(struct Mtimgsource *mt,struct Amessage *amsg)
{  long result=0;

   switch(amsg->method)
   {  case AOM_NEW:
         result=(long)Newmtimg((struct Amset *)amsg);
         break;
      case AOM_SET:
         result=Setmtimg(mt,(struct Amset *)amsg);
         break;
      case AOM_GET:
         result=Getmtimg(mt,(struct Amset *)amsg);
         break;
      case AOM_UPDATE:
         result=Updatemtimg(mt,(struct Amset *)amsg);
         break;
      case AOM_SRCUPDATE:
         result=Srcupdatemtimg(mt,(struct Amsrcupdate *)amsg);
         break;
      case AOM_ADDCHILD:
         result=Addchildmtimg(mt,(struct Amadd *)amsg);
         break;
      case AOM_DISPOSE:
         Disposemtimg(mt);
         break;
      case AOM_DEINSTALL:
         Closemediatypes();
         break;
      default:
         result=AmethodasA(AOTP_OBJECT,&mt->ims,amsg);
   }
   return result;
}

/*------------------------------------------------------------------------*/

BOOL Installmtimgsource(void)
{  InitSemaphore(&mtimgscreensema);
   /* Probe once; source.c falls back to AOTP_IMGSOURCE if unavailable. */
   Mtimgsourceavailable();
   if(!Amethod(NULL,AOM_INSTALL,AOTP_MTIMGSOURCE,Dispatch)) return FALSE;
   return TRUE;
}
