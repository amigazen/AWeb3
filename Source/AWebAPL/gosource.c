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

/* gosource.c - buffers HTML for the Go document engine */

#include "aweb.h"
#include "source.h"
#include "sourcedriver.h"
#include "url.h"
#include "file.h"
#include "application.h"
#include "gosource.h"
#include <proto/utility.h>

struct Gosource
{  struct Sourcedriver sd;
   void *source;              /* owning AOTP_SOURCE */
   struct Buffer buf;
   long lastnotify;           /* buf.length at last AOGO_Srcupdate */
   long headscan;             /* buf offset the head-end scan reached */
   USHORT flags;
};

#define LSF_EOF       0x0001
#define LSF_INREL     0x0002
#define LSF_HEADDONE  0x0004  /* "</head" or "<body" seen in buf */

/* Go rebuilds the whole document per Srcupdate (no incremental parse yet).
 * Notify at head-ready (first paint, <link>s known) and at EOF only.
 * Mid-body rebuilds — every stride or even a single mid pass — re-parse and
 * re-layout the whole buffer so far; on Aminet that added ~1s+ of freeze
 * before the same ~2.3s EOF layout, which felt worse than head+EOF.
 * gocopy improves the EOF swap (soft paint + one-pass layout when a head
 * paint is already on screen).  A page that never closes its head is
 * notified after GO_HEAD_LIMIT bytes instead. */
#define GO_HEAD_LIMIT 16384

/* Case-insensitive match of the lower-case word w at p (p..end). */
static BOOL Headword(UBYTE *p,UBYTE *end,const char *w)
{  while(*w)
   {  UBYTE c;
      if(p>=end) return FALSE;
      c=*p++;
      if(c>='A' && c<='Z') c=(UBYTE)(c-'A'+'a');
      if(c!=(UBYTE)*w++) return FALSE;
   }
   return TRUE;
}

/* Scan the newly arrived part of buf for the end of the document head. */
static void Scanhead(struct Gosource *ls)
{  UBYTE *p,*end;
   long from;
   if(ls->flags&LSF_HEADDONE) return;
   if(!ls->buf.buffer) return;
   /* Back up so a tag split across two chunks is still found. */
   from=ls->headscan-6;
   if(from<0) from=0;
   p=ls->buf.buffer+from;
   end=ls->buf.buffer+ls->buf.length;
   for(;p<end;p++)
   {  if(*p!='<') continue;
      if(Headword(p+1,end,"body") || Headword(p+1,end,"/head"))
      {  ls->flags|=LSF_HEADDONE;
         break;
      }
   }
   ls->headscan=ls->buf.length;
}

/*------------------------------------------------------------------------*/

static long Setgosource(struct Gosource *ls,struct Amset *ams)
{  struct TagItem *tag,*tstate=ams->tags;
   while(tag=NextTagItem(&tstate))
   {  switch(tag->ti_Tag)
      {  case AOSDV_Source:
            ls->source=(void *)tag->ti_Data;
            break;
         case AOSDV_Savesource:
            if(tag->ti_Data && ls->buf.buffer)
            {  Asetattrs((void *)tag->ti_Data,
                  AOFIL_Data,ls->buf.buffer,
                  AOFIL_Datalength,ls->buf.length,
                  TAG_END);
            }
            break;
         case AOBJ_Application:
            if(!tag->ti_Data) ls->flags&=~LSF_INREL;
            break;
         case AOGO_Reload:
            Anotifyset(ls->source,AOGO_Reload,TRUE,TAG_END);
            Freebuffer(&ls->buf);
            ls->lastnotify=0;
            ls->headscan=0;
            ls->flags&=~(LSF_EOF|LSF_HEADDONE);
            break;
      }
   }
   return 0;
}

static struct Gosource *Newgosource(struct Amset *ams)
{  struct Gosource *ls;
   if(ls=Allocobject(AOTP_GOSOURCE,sizeof(struct Gosource),ams))
   {  Aaddchild(Aweb(),ls,AOREL_APP_USE_BROWSER);
      ls->flags|=LSF_INREL;
      Setgosource(ls,ams);
   }
   return ls;
}

static long Getgosource(struct Gosource *ls,struct Amset *ams)
{  struct TagItem *tag,*tstate=ams->tags;
   while(tag=NextTagItem(&tstate))
   {  switch(tag->ti_Tag)
      {  case AOSDV_Source:
            PUTATTR(tag,ls->source);
            break;
         case AOSDV_Saveable:
         case AOSDV_Viewable:
         case AOSDV_Getable:
            PUTATTR(tag,TRUE);
            break;
         case AOSDV_Getsource:
            PUTATTR(tag,ls->buf.buffer);
            break;
      }
   }
   return 0;
}

static long Srcupdategosource(struct Gosource *ls,struct Amsrcupdate *ams)
{  struct TagItem *tag,*tstate=ams->tags;
   long length=0;
   UBYTE *data=NULL;
   BOOL eof=FALSE;
   while(tag=NextTagItem(&tstate))
   {  switch(tag->ti_Tag)
      {  case AOURL_Contentlength:
            Expandbuffer(&ls->buf,tag->ti_Data-ls->buf.length);
            break;
         case AOURL_Data:
            data=(UBYTE *)tag->ti_Data;
            break;
         case AOURL_Datalength:
            length=tag->ti_Data;
            break;
         case AOURL_Reload:
            Anotifyset(ls->source,AOGO_Reload,TRUE,TAG_END);
            Freebuffer(&ls->buf);
            ls->lastnotify=0;
            ls->headscan=0;
            ls->flags&=~(LSF_EOF|LSF_HEADDONE);
            break;
         case AOURL_Eof:
            if(tag->ti_Data) ls->flags|=LSF_EOF;
            eof=TRUE;
            break;
      }
   }
   if(data)
   {  Addtobuffer(&ls->buf,data,length);
      Asetattrs(ls->source,AOSRC_Memory,ls->buf.size,TAG_END);
      Scanhead(ls);
   }
   if(eof || (ls->buf.length>0 && ls->lastnotify==0
      && ((ls->flags&LSF_HEADDONE) || ls->buf.length>=GO_HEAD_LIMIT)))
   {  ls->lastnotify=ls->buf.length;
      Anotifyset(ls->source,AOGO_Srcupdate,TRUE,TAG_END);
   }
   return 0;
}

static long Addchildgosource(struct Gosource *ls,struct Amadd *ama)
{  if(ls->buf.length || (ls->flags&LSF_EOF))
   {  Asetattrs(ama->child,AOGO_Srcupdate,TRUE,TAG_END);
   }
   return 0;
}

static void Disposegosource(struct Gosource *ls)
{  if(ls->flags&LSF_INREL) Aremchild(Aweb(),ls,AOREL_APP_USE_BROWSER);
   Freebuffer(&ls->buf);
   Asetattrs(ls->source,AOSRC_Memory,0,TAG_END);
   Amethodas(AOTP_OBJECT,ls,AOM_DISPOSE);
}

static long Dispatch(struct Gosource *ls,struct Amessage *amsg)
{  long result=0;
   switch(amsg->method)
   {  case AOM_NEW:
         result=(long)Newgosource((struct Amset *)amsg);
         break;
      case AOM_SET:
         result=Setgosource(ls,(struct Amset *)amsg);
         break;
      case AOM_GET:
         result=Getgosource(ls,(struct Amset *)amsg);
         break;
      case AOM_SRCUPDATE:
         result=Srcupdategosource(ls,(struct Amsrcupdate *)amsg);
         break;
      case AOM_ADDCHILD:
         result=Addchildgosource(ls,(struct Amadd *)amsg);
         break;
      case AOM_DISPOSE:
         Disposegosource(ls);
         break;
      case AOM_DEINSTALL:
         break;
   }
   return result;
}

BOOL Installgosource(void)
{  if(!Amethod(NULL,AOM_INSTALL,AOTP_GOSOURCE,Dispatch)) return FALSE;
   return TRUE;
}

/* Expose the source buffer to the copy driver without a private header. */
UBYTE *Gosourcebuffer(void *driver,long *length)
{  struct Gosource *ls=(struct Gosource *)driver;
   if(!ls || ((struct Aobject *)ls)->objecttype!=AOTP_GOSOURCE)
   {  if(length) *length=0;
      return NULL;
   }
   if(length) *length=ls->buf.length;
   return ls->buf.buffer;
}

BOOL Gosourceeof(void *driver)
{  struct Gosource *ls=(struct Gosource *)driver;
   if(!ls || ((struct Aobject *)ls)->objecttype!=AOTP_GOSOURCE)
      return FALSE;
   return (BOOL)((ls->flags&LSF_EOF)!=0);
}
