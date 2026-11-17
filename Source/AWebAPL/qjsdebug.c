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

/* qjsdebug.c - AWeb JS debugger UI wired to the QuickJS (Go) runtime.
 *
 * Mirrors jdebug.c (Over / Into / Run / Stop / Expression / Dump) but breaks
 * at script / timer entry points — QuickJS has no statement-level debugger
 * ABI.  Classic AWebJS still uses jdebug.c inside awebjs.aweblib.
 */

#include "aweb.h"
#include "application.h"
#include "window.h"
#include "qjsdebug.h"
#include "/Go/goapi.h"
#include "keyfile.h"

#ifndef DEMOVERSION

#include <stdarg.h>
#include <intuition/intuition.h>
#include <dos/dos.h>
#include <libraries/asl.h>
#include <reaction/reaction.h>
#include <reaction/reaction_macros.h>
#include <gadgets/layout.h>
#include <gadgets/button.h>
#include <gadgets/string.h>
#include <images/label.h>
#include <classes/window.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/dos.h>
#include <proto/asl.h>
#include <proto/window.h>
#include <proto/layout.h>
#include <proto/button.h>
#include <proto/label.h>
#include <proto/string.h>

#ifndef REACTION_Underscore
#define REACTION_Underscore 0x80000000
#endif

static struct Screen *screen;
static void *winobj;
static struct Window *window;
static struct Gadget *linenrgad,*linegad,*exprgad,*resultgad;
static ULONG sigmask;
static struct Hook idcmphook;
static short left=0,top=0,width=0;
static UBYTE *screenname;

static struct ClassLibrary *WindowBase,*LayoutBase,*ButtonBase,*LabelBase,*StringBase;

enum GADGET_IDS
{  GID_OVER=1,GID_INTO,GID_TEST,GID_RUN,GID_STOP,GID_EXPR,GID_DUMP,
};

static void Setgadgetattrs(struct Gadget *gad,struct Window *win,struct Requester *req,...)
{  struct TagItem *tags=(struct TagItem *)((ULONG *)&req+1);
   if(SetGadgetAttrsA(gad,win,req,tags)) RefreshGList(gad,win,req,1);
}

static long __saveds __asm Idcmphook(register __a0 struct Hook *hook,
   register __a1 struct IntuiMessage *msg)
{  (void)hook;
   (void)msg;
   return 0;
}

static BOOL Calleractive(void)
{  struct IntuitionBase *ibase=(struct IntuitionBase *)IntuitionBase;
   ULONG lock=LockIBase(0);
   BOOL active=FALSE;
   struct MsgPort *userport;
   if(ibase && ibase->ActiveWindow && (userport=ibase->ActiveWindow->UserPort)
   && userport->mp_SigTask==FindTask(NULL))
   {  active=TRUE;
   }
   UnlockIBase(lock);
   return active;
}

static void Opendebug(void)
{  if(!(screen=LockPubScreen(screenname)))
   {  screen=LockPubScreen(NULL);
   }
   if(screen
   && (WindowBase=(struct ClassLibrary *)OpenLibrary("window.class",OSNEED(0,44)))
   && (LayoutBase=(struct ClassLibrary *)OpenLibrary("gadgets/layout.gadget",OSNEED(0,44)))
   && (ButtonBase=(struct ClassLibrary *)OpenLibrary("gadgets/button.gadget",OSNEED(0,44)))
   && (StringBase=(struct ClassLibrary *)OpenLibrary("gadgets/string.gadget",OSNEED(0,44)))
   && (LabelBase=(struct ClassLibrary *)OpenLibrary("images/label.image",OSNEED(0,44))))
   {  if(!width)
      {  width=screen->Width/2;
      }
      idcmphook.h_Entry=(HOOKFUNC)Idcmphook;
      idcmphook.h_Data=NULL;
      winobj=WindowObject,
         WA_Title,"AWebGo QuickJS debugger",
         WA_DepthGadget,TRUE,
         WA_DragBar,TRUE,
         WA_SizeGadget,TRUE,
         WA_CloseGadget,TRUE,
         WA_Activate,Calleractive(),
         WA_AutoAdjust,TRUE,
         WA_SimpleRefresh,TRUE,
         WA_PubScreen,screen,
         WA_Left,left,
         WA_Top,top,
         WA_InnerWidth,width,
         WA_IDCMP,IDCMP_RAWKEY,
         WINDOW_LockHeight,TRUE,
         WINDOW_IDCMPHook,&idcmphook,
         WINDOW_IDCMPHookBits,IDCMP_CHANGEWINDOW,
         WINDOW_Layout,VLayoutObject,
            LAYOUT_SpaceOuter,TRUE,
            StartMember,HLayoutObject,
               LAYOUT_SpaceInner,FALSE,
               StartMember,linenrgad=ButtonObject,
                  GA_ReadOnly,TRUE,
                  GA_Text," ",
                  BUTTON_Justification,BCJ_RIGHT,
               EndMember,
               CHILD_WeightedWidth,10,
               StartMember,linegad=ButtonObject,
                  GA_ReadOnly,TRUE,
                  GA_Text," ",
                  BUTTON_Justification,BCJ_LEFT,
                  REACTION_Underscore,0,
               EndMember,
               CHILD_WeightedWidth,90,
            EndMember,
            MemberLabel("Line"),
            StartMember,HLayoutObject,
               StartMember,ButtonObject,
                  GA_ID,GID_OVER,
                  GA_RelVerify,TRUE,
                  GA_Text,"_Over",
               EndMember,
               StartMember,ButtonObject,
                  GA_ID,GID_INTO,
                  GA_RelVerify,TRUE,
                  GA_Text,"_Into",
               EndMember,
               StartMember,ButtonObject,
                  GA_ID,GID_TEST,
                  GA_RelVerify,TRUE,
                  GA_Text,"_Test",
               EndMember,
               StartMember,ButtonObject,
                  GA_ID,GID_DUMP,
                  GA_RelVerify,TRUE,
                  GA_Text,"_Dump",
               EndMember,
               StartMember,ButtonObject,
                  GA_ID,GID_RUN,
                  GA_RelVerify,TRUE,
                  GA_Text,"_Run",
               EndMember,
               StartMember,ButtonObject,
                  GA_ID,GID_STOP,
                  GA_RelVerify,TRUE,
                  GA_Text,"_Stop",
               EndMember,
            EndMember,
            StartMember,exprgad=StringObject,
               GA_ID,GID_EXPR,
               GA_RelVerify,TRUE,
               STRINGA_TextVal,"",
               STRINGA_MaxChars,127,
            EndMember,
            MemberLabel("_Expression"),
            StartMember,resultgad=ButtonObject,
               GA_ReadOnly,TRUE,
               GA_Text," ",
               BUTTON_Justification,BCJ_LEFT,
               REACTION_Underscore,0,
            EndMember,
            MemberLabel("Result"),
         End,
      EndWindow;
      if(winobj)
      {  if((window=RA_OpenWindow(winobj)))
         {  GetAttr(WINDOW_SigMask,winobj,&sigmask);
         }
         else
         {  DisposeObject(winobj);
            winobj=NULL;
         }
      }
   }
}

static void Closedebug(void)
{  if(window)
   {  left=window->LeftEdge;
      top=window->TopEdge;
      width=window->Width-window->BorderLeft-window->BorderRight;
   }
   window=NULL;
   if(winobj) DisposeObject(winobj);winobj=NULL;
   if(LabelBase) CloseLibrary((struct Library *)LabelBase);LabelBase=NULL;
   if(StringBase) CloseLibrary((struct Library *)StringBase);StringBase=NULL;
   if(ButtonBase) CloseLibrary((struct Library *)ButtonBase);ButtonBase=NULL;
   if(LayoutBase) CloseLibrary((struct Library *)LayoutBase);LayoutBase=NULL;
   if(WindowBase) CloseLibrary((struct Library *)WindowBase);WindowBase=NULL;
   if(screen) UnlockPubScreen(NULL,screen);screen=NULL;
}

static void Testexpression(GoDoc *doc,UBYTE *expr)
{  char *result;
   LONG rc;
   if(!doc || !expr) return;
   result=NULL;
   rc=GoEvalJs(doc,expr,&result);
   if(rc==0 && result)
      Setgadgetattrs(resultgad,window,NULL,GA_Text,result,TAG_END);
   else if(result)
      Setgadgetattrs(resultgad,window,NULL,GA_Text,result,TAG_END);
   else
      Setgadgetattrs(resultgad,window,NULL,GA_Text,"(error)",TAG_END);
   if(result) GoFree(result);
}

static void Debugdump(GoDoc *doc)
{  long fh;
   struct FileRequester *fr;
   static UBYTE filename[256]="T:QJSDump";
   BOOL ok=FALSE;
   char *result;
   LONG rc;
   /* Dump enumerable globals via a quiet eval — no AST object graph. */
   static const char dumpsrc[]=
      "(function(){var g=(typeof globalThis!='undefined')?globalThis:this;"
      "var a=[],k,n=0;for(k in g){if(n++>300){a.push('...');break;}"
      "try{a.push(k+'='+String(g[k]).substring(0,80));}"
      "catch(e){a.push(k+'=?');}}return a.sort().join('\\n');})()";

   if(!doc) return;
   if((fr=AllocAslRequestTags(ASL_FileRequest,
      ASLFR_Screen,screen,
      ASLFR_TitleText,"Select dump filename",
      ASLFR_InitialFile,filename,
      ASLFR_PositiveText,"Dump",
      ASLFR_RejectIcons,TRUE,
      ASLFR_DoSaveMode,TRUE,
      TAG_END)))
   {  if(AslRequest(fr,NULL))
      {  strncpy(filename,fr->fr_Drawer,255);
         filename[255]='\0';
         if(AddPart(filename,fr->fr_File,255))
            ok=TRUE;
      }
      FreeAslRequest(fr);
   }
   if(!ok) return;

   result=NULL;
   rc=GoEvalJs(doc,dumpsrc,&result);
   if((fh=Open(filename,MODE_NEWFILE)))
   {  FPrintf(fh,"--- QuickJS global dump ---\n");
      if(rc==0 && result)
         FPrintf(fh,"%s\n",result);
      else if(result)
         FPrintf(fh,"(eval error)\n%s\n",result);
      else
         FPrintf(fh,"(no result)\n");
      Close(fh);
   }
   if(result) GoFree(result);
}

static void Qjsdebug_break_hook(void *userdata,QjsDebugBreak *brk)
{  GoDoc *doc=(GoDoc *)userdata;
   ULONG result;
   UBYTE *expr;
   UBYTE buf[16];
   BOOL go=FALSE;
   UBYTE linebuf[200];
   const char *show;

   if(!brk) return;
   brk->action=QJSDBG_INTO;

   if(!winobj)
      Opendebug();
   if(!window) 
   {  brk->action=QJSDBG_RUN;
      return;
   }

   sprintf(buf,"%d",brk->linenr>0?brk->linenr:1);
   Setgadgetattrs(linenrgad,window,NULL,GA_Text,buf,TAG_END);
   show=brk->line?brk->line:"";
   /* Prefix filename so script vs timer vs onload is obvious. */
   if(brk->filename && brk->filename[0])
   {  sprintf(linebuf,"%.40s: %.150s",brk->filename,show);
      Setgadgetattrs(linegad,window,NULL,GA_Text,linebuf,TAG_END);
   }
   else
      Setgadgetattrs(linegad,window,NULL,GA_Text,show,TAG_END);

   while((result=RA_HandleInput(winobj,NULL))!=WMHI_LASTMSG);
   ActivateWindow(window);
   while(!go)
   {  Wait(sigmask);
      while((result=RA_HandleInput(winobj,NULL))!=WMHI_LASTMSG)
      {  switch(result&WMHI_CLASSMASK)
         {  case WMHI_CLOSEWINDOW:
               brk->action=QJSDBG_STOP;
               go=TRUE;
               break;
            case WMHI_GADGETUP:
               switch(result&WMHI_GADGETMASK)
               {  case GID_OVER:
                     brk->action=QJSDBG_OVER;
                     go=TRUE;
                     break;
                  case GID_INTO:
                     brk->action=QJSDBG_INTO;
                     go=TRUE;
                     break;
                  case GID_TEST:
                     if(brk->line)
                        Testexpression(doc,(UBYTE *)brk->line);
                     break;
                  case GID_RUN:
                     brk->action=QJSDBG_RUN;
                     go=TRUE;
                     break;
                  case GID_STOP:
                     brk->action=QJSDBG_STOP;
                     go=TRUE;
                     break;
                  case GID_EXPR:
                     expr=NULL;
                     GetAttr(STRINGA_TextVal,exprgad,(ULONG *)&expr);
                     if(expr) Testexpression(doc,expr);
                     break;
                  case GID_DUMP:
                     Debugdump(doc);
                     break;
               }
               break;
            case WMHI_RAWKEY:
               switch(result&WMHI_GADGETMASK)
               {  case 0x43:  /* num enter */
                  case 0x44:  /* enter */
                     brk->action=QJSDBG_OVER;
                     go=TRUE;
                     break;
                  case 0x45:  /* esc */
                     brk->action=QJSDBG_STOP;
                     go=TRUE;
                     break;
               }
               break;
         }
      }
   }
   if(brk->action==QJSDBG_RUN || brk->action==QJSDBG_STOP)
      Closedebug();
}

#endif /* !DEMOVERSION */

void Qjsdebug_sync(struct Awindow *win)
{
#ifndef DEMOVERSION
   BOOL on;
   UBYTE *sn;

   on=FALSE;
   if(win)
      on=BOOLVAL(Agetattr(win,AOWIN_Jsdebug));
   sn=(UBYTE *)Agetattr(Aweb(),AOAPP_Screenname);
   if(sn) screenname=sn;
   GoConfigureJsDebug(on,on?Qjsdebug_break_hook:NULL,NULL);
#else
   (void)win;
   GoConfigureJsDebug(FALSE,NULL,NULL);
#endif
}
