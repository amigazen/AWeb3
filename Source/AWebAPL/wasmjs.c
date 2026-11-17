/**********************************************************************
 *
 * Copyright (C) 2026 amigazen project
 *
 **********************************************************************/

/* wasmjs.c - AWEB4 WebAssembly JS API (optional; no-op without aweblib)
 *
 * Browser-hosted modules cannot travel through JS strings (embedded NULs).
 * Use instantiateUrl(url, callbackName) — fetches via AOTP_FETCH into a
 * binary Buffer, then invokes callbackName(WebAssembly._last).
 */

#include "aweb.h"

#ifdef AWEB4

#include "jslib.h"
#include "wasmlib.h"
#include "wasmjs.h"
#include "frame.h"
#include "fetch.h"
#include "url.h"
#include "task.h"
#include "window.h"
#include "frprivate.h"
#include "application.h"
#include "aweblog.h"
#include <proto/dos.h>
#include <proto/exec.h>
#include <string.h>

#define WASMJS_MAX_ARGS     4
#define WASMJS_MAX_PAGES    64UL
#define WASMJS_BUDGET       8000000UL
#define WASMJS_SCRIPT_MAX   320

struct WasmJsModule
{  struct WasmModule *mod;
   BOOL transferred;           /* instance owns DestroyModule */
};

struct WasmJsInstance
{  struct WasmInstance *inst;
   struct WasmModule *owned_mod; /* DestroyModule after DestroyInstance */
};

/* In-flight binary fetch for instantiateUrl(). */
struct WasmFetch
{  struct Fetch *fetch;
   struct Frame *frame;
   struct Jobject *wasmjo;     /* window.WebAssembly — for _last */
   UBYTE *callback;            /* global function name, or NULL */
   struct Buffer buf;
   BOOL aborted;
};

struct WasmFetchMap
{  NODE(WasmFetchMap);
   void *url;                  /* Url * — stable before fetch exists */
   void *source;               /* fetch object, once known */
   struct WasmFetch *wf;
};

static LIST(WasmFetchMap) wasmfetchmaps;

/* ---- dispose helpers --------------------------------------------------- */

static void DisposeWasmJsModule(void *p)
{  struct WasmJsModule *m=(struct WasmJsModule *)p;
   if(!m) return;
   /* If ownership moved to an instance, only the instance destroys the module. */
   if(m->mod && !m->transferred && AWebWasmBase) Wasm_DestroyModule(m->mod);
   m->mod=NULL;
   FREE(m);
}

static void DisposeWasmJsInstance(void *p)
{  struct WasmJsInstance *i=(struct WasmJsInstance *)p;
   if(!i) return;
   if(i->inst && AWebWasmBase) Wasm_DestroyInstance(i->inst);
   i->inst=NULL;
   if(i->owned_mod && AWebWasmBase) Wasm_DestroyModule(i->owned_mod);
   i->owned_mod=NULL;
   FREE(i);
}

/* kill_fetch: TRUE when aborting early / shutting down.
 * FALSE after AOURL_Terminate — Fetch self-disposes when Asrcupdate returns;
 * disposing here would double-free and corrupt Exec's memory lists. */
static void Disposewasmfetch(struct WasmFetch *wf,BOOL kill_fetch)
{  struct WasmFetchMap *map,*next;
   if(!wf) return;
   for(map=wasmfetchmaps.first;map;map=next)
   {  next=map->next;
      if(map->wf==wf)
      {  REMOVE(map);
         FREE(map);
         break;
      }
   }
   if(wf->fetch)
   {  if(kill_fetch)
      {  Asetattrs((struct Aobject *)wf->fetch,AOFCH_Cancel,TRUE,TAG_END);
         Adisposeobject((struct Aobject *)wf->fetch);
      }
      wf->fetch=NULL;
   }
   if(wf->callback) FREE(wf->callback);
   wf->callback=NULL;
   Freebuffer(&wf->buf);
   FREE(wf);
}

/* JS string as binary: each character's low 8 bits.
 * WARNING: strlen-based — cannot carry Wasm NULs. Prefer instantiateUrl. */
static UBYTE *BytesFromJsString(struct Jcontext *jc,struct Jvar *jv,ULONG *out_len)
{  UBYTE *s;
   ULONG len,i;
   UBYTE *buf;
   *out_len=0;
   if(!jv) return NULL;
   s=Jtostring(jc,jv);
   if(!s) return NULL;
   len=(ULONG)strlen((char *)s);
   buf=(UBYTE *)Allocmem(len?len:1,MEMF_PUBLIC);
   if(!buf) return NULL;
   for(i=0;i<len;i++) buf[i]=(UBYTE)s[i];
   *out_len=len;
   return buf;
}

/* Minimal base64 decode for instantiateBase64 (NUL-safe path). */
static LONG B64Val(UBYTE c)
{  if(c>='A' && c<='Z') return (LONG)(c-'A');
   if(c>='a' && c<='z') return (LONG)(c-'a'+26);
   if(c>='0' && c<='9') return (LONG)(c-'0'+52);
   if(c=='+') return 62;
   if(c=='/') return 63;
   return -1;
}

static UBYTE *DecodeBase64(UBYTE *in,ULONG inlen,ULONG *out_len)
{  UBYTE *out;
   ULONG ocap,oi,i;
   LONG v;
   UBYTE quad[4];
   int nq;
   if(!in || !out_len) return NULL;
   *out_len=0;
   ocap=(inlen*3)/4+4;
   out=(UBYTE *)Allocmem(ocap?ocap:1,MEMF_PUBLIC);
   if(!out) return NULL;
   oi=0;
   nq=0;
   for(i=0;i<inlen;i++)
   {  UBYTE c=in[i];
      if(c=='=' || c=='\n' || c=='\r' || c==' ' || c=='\t') 
      {  if(c=='=') break;
         continue;
      }
      v=B64Val(c);
      if(v<0) { Freemem(out); return NULL; }
      quad[nq++]=(UBYTE)v;
      if(nq==4)
      {  if(oi+3>ocap) { Freemem(out); return NULL; }
         out[oi++]=(UBYTE)((quad[0]<<2)|(quad[1]>>4));
         out[oi++]=(UBYTE)((quad[1]<<4)|(quad[2]>>2));
         out[oi++]=(UBYTE)((quad[2]<<6)|quad[3]);
         nq=0;
      }
   }
   if(nq==2)
   {  if(oi+1>ocap) { Freemem(out); return NULL; }
      out[oi++]=(UBYTE)((quad[0]<<2)|(quad[1]>>4));
   }
   else if(nq==3)
   {  if(oi+2>ocap) { Freemem(out); return NULL; }
      out[oi++]=(UBYTE)((quad[0]<<2)|(quad[1]>>4));
      out[oi++]=(UBYTE)((quad[1]<<4)|(quad[2]>>2));
   }
   else if(nq!=0 && nq!=4)
   {  Freemem(out); return NULL; }
   *out_len=oi;
   return out;
}

static struct WasmInstance *InstantiateModule(struct WasmModule *mod,LONG *err)
{  struct WasmImport imps[8];
   ULONG nimps;
   nimps=Wasm_DefaultImports(imps,8);
   if(nimps==0)
   {  if(err) *err=WASM_ERR_ARG;
      return NULL;
   }
   Wasm_SetMaxPages(mod,WASMJS_MAX_PAGES);
   return Wasm_Instantiate(mod,imps,nimps,err);
}

/* instance.call(name [, a0 [, a1 [, a2 [, a3]]]]) — up to 4 i32 args */
static void MethodExportsCall(struct Jcontext *jc)
{  struct WasmJsInstance *jsi;
   struct Jvar *jvname,*jvarg;
   UBYTE *name;
   struct WasmValue args[WASMJS_MAX_ARGS],results[1];
   ULONG nargs,i;
   LONG err;

   jsi=(struct WasmJsInstance *)Jointernal(Jthis(jc));
   if(!jsi || !jsi->inst || !AWebWasmBase)
   {  Jasgstring(jc,NULL,(UBYTE *)"");
      return;
   }
   jvname=Jfargument(jc,0);
   name=jvname?Jtostring(jc,jvname):NULL;
   if(!name || !*name)
   {  Jasgstring(jc,NULL,(UBYTE *)"");
      return;
   }
   nargs=0;
   for(i=0;i<WASMJS_MAX_ARGS;i++)
   {  jvarg=Jfargument(jc,(long)(i+1));
      if(!jvarg) break;
      args[nargs].type=WASM_TYPE_I32;
      args[nargs].u.i32=Jtonumber(jc,jvarg);
      nargs++;
   }
   results[0].type=0;
   err=Wasm_Call(jsi->inst,name,args,nargs,results,1);
   if(err!=WASM_OK)
   {  Jasgstring(jc,NULL,(UBYTE *)"");
      return;
   }
   if(results[0].type==WASM_TYPE_I32)
      Jasgnumber(jc,NULL,results[0].u.i32);
   else if(results[0].type==WASM_TYPE_I64)
      Jasgnumber(jc,NULL,(long)results[0].u.i64.lo);
   else
      Jasgboolean(jc,NULL,TRUE);
}

static void MethodMemSize(struct Jcontext *jc)
{  struct WasmJsInstance *jsi;
   jsi=(struct WasmJsInstance *)Jointernal(Jthis(jc));
   if(!jsi || !jsi->inst || !AWebWasmBase)
   {  Jasgnumber(jc,NULL,0);
      return;
   }
   Jasgnumber(jc,NULL,(long)Wasm_MemSize(jsi->inst));
}

static void MethodMemLoadU8(struct Jcontext *jc)
{  struct WasmJsInstance *jsi;
   ULONG off,sz;
   UBYTE *p;
   jsi=(struct WasmJsInstance *)Jointernal(Jthis(jc));
   if(!jsi || !jsi->inst || !AWebWasmBase)
   {  Jasgnumber(jc,NULL,0); return; }
   off=(ULONG)Jtonumber(jc,Jfargument(jc,0));
   sz=Wasm_MemSize(jsi->inst);
   p=Wasm_MemPtr(jsi->inst);
   if(!p || off>=sz) { Jasgnumber(jc,NULL,0); return; }
   Jasgnumber(jc,NULL,(long)p[off]);
}

static void MethodMemStoreU8(struct Jcontext *jc)
{  struct WasmJsInstance *jsi;
   ULONG off,sz;
   UBYTE *p;
   long val;
   jsi=(struct WasmJsInstance *)Jointernal(Jthis(jc));
   if(!jsi || !jsi->inst || !AWebWasmBase) return;
   off=(ULONG)Jtonumber(jc,Jfargument(jc,0));
   val=Jtonumber(jc,Jfargument(jc,1));
   sz=Wasm_MemSize(jsi->inst);
   p=Wasm_MemPtr(jsi->inst);
   if(!p || off>=sz) return;
   p[off]=(UBYTE)val;
}

static void MethodMemLoadI32(struct Jcontext *jc)
{  struct WasmJsInstance *jsi;
   ULONG off,sz;
   UBYTE *p;
   LONG v;
   jsi=(struct WasmJsInstance *)Jointernal(Jthis(jc));
   if(!jsi || !jsi->inst || !AWebWasmBase)
   {  Jasgnumber(jc,NULL,0); return; }
   off=(ULONG)Jtonumber(jc,Jfargument(jc,0));
   sz=Wasm_MemSize(jsi->inst);
   p=Wasm_MemPtr(jsi->inst);
   if(!p || off+4>sz) { Jasgnumber(jc,NULL,0); return; }
   p+=off;
   v=(LONG)((ULONG)p[0]|((ULONG)p[1]<<8)|((ULONG)p[2]<<16)|((ULONG)p[3]<<24));
   Jasgnumber(jc,NULL,v);
}

static void MethodMemStoreI32(struct Jcontext *jc)
{  struct WasmJsInstance *jsi;
   ULONG off,sz,uv;
   UBYTE *p;
   jsi=(struct WasmJsInstance *)Jointernal(Jthis(jc));
   if(!jsi || !jsi->inst || !AWebWasmBase) return;
   off=(ULONG)Jtonumber(jc,Jfargument(jc,0));
   uv=(ULONG)Jtonumber(jc,Jfargument(jc,1));
   sz=Wasm_MemSize(jsi->inst);
   p=Wasm_MemPtr(jsi->inst);
   if(!p || off+4>sz) return;
   p+=off;
   p[0]=(UBYTE)uv;
   p[1]=(UBYTE)(uv>>8);
   p[2]=(UBYTE)(uv>>16);
   p[3]=(UBYTE)(uv>>24);
}

static void AttachMemoryMethods(struct Jcontext *jc,struct Jobject *jo)
{  Addjfunction(jc,jo,"memSize",MethodMemSize,NULL);
   Addjfunction(jc,jo,"memLoadU8",MethodMemLoadU8,"offset",NULL);
   Addjfunction(jc,jo,"memStoreU8",MethodMemStoreU8,"offset","value",NULL);
   Addjfunction(jc,jo,"memLoadI32",MethodMemLoadI32,"offset",NULL);
   Addjfunction(jc,jo,"memStoreI32",MethodMemStoreI32,"offset","value",NULL);
}

static struct Jobject *WrapModule(struct Jcontext *jc,struct WasmModule *mod,
   BOOL transferred)
{  struct WasmJsModule *jsm;
   struct Jobject *jo;
   jsm=ALLOCSTRUCT(WasmJsModule,1,MEMF_CLEAR);
   if(!jsm) return NULL;
   jsm->mod=mod;
   jsm->transferred=transferred;
   jo=Newjobject(jc);
   if(!jo)
   {  DisposeWasmJsModule(jsm);
      return NULL;
   }
   Setjobject(jo,NULL,jsm,DisposeWasmJsModule);
   return jo;
}

static struct Jobject *WrapInstance(struct Jcontext *jc,struct WasmJsInstance *jsi)
{  struct Jobject *jo,*ex;
   struct Jvar *jv;
   jo=Newjobject(jc);
   if(!jo) return NULL;
   Setjobject(jo,NULL,jsi,DisposeWasmJsInstance);
   ex=Newjobject(jc);
   if(ex)
   {  /* Same internal, no dispose — instance jobject owns Destroy*. */
      Setjobject(ex,NULL,jsi,NULL);
      Addjfunction(jc,ex,"call",MethodExportsCall,"name","a0","a1","a2","a3",NULL);
      AttachMemoryMethods(jc,ex);
      if((jv=Jproperty(jc,jo,"exports")))
      {  Setjproperty(jv,JPROPHOOK_READONLY,NULL);
         Jasgobject(jc,jv,ex);
      }
   }
   Addjfunction(jc,jo,"call",MethodExportsCall,"name","a0","a1","a2","a3",NULL);
   AttachMemoryMethods(jc,jo);
   return jo;
}

static struct Jobject *MakeResult(struct Jcontext *jc,
   struct Jobject *jmod,struct Jobject *jinst)
{  struct Jobject *jresult;
   struct Jvar *jv;
   jresult=Newjobject(jc);
   if(!jresult) return NULL;
   if((jv=Jproperty(jc,jresult,"module")))
   {  Setjproperty(jv,JPROPHOOK_READONLY,NULL);
      Jasgobject(jc,jv,jmod);
   }
   if((jv=Jproperty(jc,jresult,"instance")))
   {  Setjproperty(jv,JPROPHOOK_READONLY,NULL);
      Jasgobject(jc,jv,jinst);
   }
   return jresult;
}

/* Build module+instance result from raw bytes; owns bytes (freed here). */
static struct Jobject *ResultFromBytes(struct Jcontext *jc,
   UBYTE *bytes,ULONG len)
{  LONG err;
   struct WasmModule *mod;
   struct WasmInstance *inst;
   struct WasmJsInstance *jsi;
   struct Jobject *jmod,*jinst,*jresult;

   if(!bytes || !len || !WasmAvailable()) return NULL;
   mod=Wasm_Load(bytes,len,&err);
   Freemem(bytes);
   if(!mod) return NULL;
   inst=InstantiateModule(mod,&err);
   if(!inst)
   {  Wasm_DestroyModule(mod);
      return NULL;
   }
   Wasm_SetBudget(inst,WASMJS_BUDGET);
   jsi=ALLOCSTRUCT(WasmJsInstance,1,MEMF_CLEAR);
   if(!jsi)
   {  Wasm_DestroyInstance(inst);
      Wasm_DestroyModule(mod);
      return NULL;
   }
   jsi->inst=inst;
   /* Instance owns DestroyModule so GC order (module vs instance) is safe. */
   jsi->owned_mod=mod;
   jmod=WrapModule(jc,mod,TRUE);
   if(!jmod)
   {  DisposeWasmJsInstance(jsi);
      return NULL;
   }
   jinst=WrapInstance(jc,jsi);
   if(!jinst)
   {  struct WasmJsModule *m;
      m=(struct WasmJsModule *)Jointernal(jmod);
      if(m) m->mod=NULL;
      Setjobject(jmod,NULL,NULL,NULL);
      DisposeWasmJsInstance(jsi);
      return NULL;
   }
   jresult=MakeResult(jc,jmod,jinst);
   return jresult;
}

static void SetWasmLast(struct Jcontext *jc,struct Jobject *wasmjo,
   struct Jobject *jresult)
{  struct Jvar *jv;
   if(!jc || !wasmjo) return;
   if((jv=Jproperty(jc,wasmjo,"_last")))
      Jasgobject(jc,jv,jresult);
}

static void InvokeUrlCallback(struct WasmFetch *wf,struct Jobject *jresult)
{  struct Jcontext *jc;
   struct Frame *fr;
   UBYTE script[WASMJS_SCRIPT_MAX];
   ULONG n;

   if(!wf || !wf->frame) return;
   fr=wf->frame;
   jc=(struct Jcontext *)Agetattr(Aweb(),AOAPP_Jcontext);
   if(!jc) return;

   SetWasmLast(jc,wf->wasmjo,jresult);

   if(!wf->callback || !wf->callback[0]) return;

   /* callbackName(WebAssembly._last) — _last is null on failure */
   n=strlen((char *)wf->callback);
   if(n+24>=WASMJS_SCRIPT_MAX) return;
   strcpy((char *)script,(char *)wf->callback);
   strcat((char *)script,"(WebAssembly._last)");
   Runjavascript(fr,script,&fr->jobject);
}

static void FinishWasmFetch(struct WasmFetch *wf,BOOL ok)
{  struct Jcontext *jc;
   struct Jobject *jresult;
   UBYTE *bytes;
   ULONG len;

   if(!wf || wf->aborted)
   {  Disposewasmfetch(wf,TRUE);
      return;
   }

   jresult=NULL;
   jc=(struct Jcontext *)Agetattr(Aweb(),AOAPP_Jcontext);
   if(ok && jc && WasmAvailable() && wf->buf.buffer && wf->buf.length>0)
   {  len=(ULONG)wf->buf.length;
      bytes=(UBYTE *)Allocmem(len,MEMF_PUBLIC);
      if(bytes)
      {  CopyMem(wf->buf.buffer,bytes,len);
         jresult=ResultFromBytes(jc,bytes,len);
         /* ResultFromBytes frees bytes */
      }
   }

   if(httpdebug)
      AwebLog("wasm","FinishWasmFetch ok=%ld bytes=%ld result=%s",
         (long)ok,(long)wf->buf.length,jresult?"ok":"null");

   InvokeUrlCallback(wf,jresult);
   /* Fetch will Adisposeobject itself after Asrcupdate returns — do not kill it. */
   Disposewasmfetch(wf,FALSE);
}

long Wasmsrcupdate(void *urlobj,struct Amsrcupdate *ams)
{  struct TagItem *tag,*tstate;
   UBYTE *data;
   long datalen;
   struct WasmFetch *wf;
   struct WasmFetchMap *map;
   void *fetchobj;
   long count;
   BOOL got_term,got_err;

   if(!ams || !ams->fetch) return 0;
   fetchobj=ams->fetch;
   wf=NULL;
   count=0;
   /* Prefer fetch identity; fall back to Url while Anewobject is still running
    * (OS4 can deliver AOM_SRCUPDATE before MethodInstantiateUrl stores fetch). */
   for(map=wasmfetchmaps.first;map && count<100;map=map->next,count++)
   {  if(map->wf && map->wf->aborted) continue;
      if(map->source==fetchobj
         || (map->wf && map->wf->fetch==fetchobj)
         || (map->url==urlobj && map->wf
             && (map->wf->fetch==NULL || map->wf->fetch==fetchobj)))
      {  wf=map->wf;
         if(wf && wf->fetch==NULL) wf->fetch=(struct Fetch *)fetchobj;
         if(map->source==NULL) map->source=fetchobj;
         break;
      }
   }
   if(!wf || wf->aborted) return 0;

   data=NULL;
   datalen=0;
   got_term=FALSE;
   got_err=FALSE;
   tstate=ams->tags;
   while((tag=NextTagItem(&tstate)))
   {  switch(tag->ti_Tag)
      {  case AOURL_Data:
            data=(UBYTE *)tag->ti_Data;
            break;
         case AOURL_Datalength:
            datalen=tag->ti_Data;
            break;
         case AOURL_Terminate:
            got_term=TRUE;
            break;
         case AOURL_Error:
            got_err=TRUE;
            break;
      }
   }
   if(data && datalen>0)
      Addtobuffer(&wf->buf,data,datalen);
   if(got_err)
   {  FinishWasmFetch(wf,FALSE);
      return 1;
   }
   if(got_term)
   {  FinishWasmFetch(wf,TRUE);
      return 1;
   }
   return 1;
}

static void MethodValidate(struct Jcontext *jc)
{  UBYTE *bytes;
   ULONG len;
   LONG err;
   struct WasmModule *mod;
   if(!WasmAvailable())
   {  Jasgboolean(jc,NULL,FALSE);
      return;
   }
   bytes=BytesFromJsString(jc,Jfargument(jc,0),&len);
   if(!bytes)
   {  Jasgboolean(jc,NULL,FALSE);
      return;
   }
   mod=Wasm_Load(bytes,len,&err);
   Freemem(bytes);
   if(mod)
   {  Wasm_DestroyModule(mod);
      Jasgboolean(jc,NULL,TRUE);
   }
   else
      Jasgboolean(jc,NULL,FALSE);
}

static void MethodCompile(struct Jcontext *jc)
{  UBYTE *bytes;
   ULONG len;
   LONG err;
   struct WasmModule *mod;
   struct Jobject *jo;
   if(!WasmAvailable())
   {  Jasgobject(jc,NULL,NULL);
      return;
   }
   bytes=BytesFromJsString(jc,Jfargument(jc,0),&len);
   if(!bytes)
   {  Jasgobject(jc,NULL,NULL);
      return;
   }
   mod=Wasm_Load(bytes,len,&err);
   Freemem(bytes);
   if(!mod)
   {  Jasgobject(jc,NULL,NULL);
      return;
   }
   jo=WrapModule(jc,mod,FALSE);
   Jasgobject(jc,NULL,jo);
}

static void MethodInstantiate(struct Jcontext *jc)
{  struct Jvar *jv0;
   struct Jobject *jobj;
   struct WasmJsModule *jsm;
   struct WasmModule *mod;
   struct WasmInstance *inst;
   struct WasmJsInstance *jsi;
   struct Jobject *jinst,*jmod,*jresult;
   UBYTE *bytes;
   ULONG len;
   LONG err;
   BOOL own_mod;

   if(!WasmAvailable())
   {  Jasgobject(jc,NULL,NULL);
      return;
   }
   jv0=Jfargument(jc,0);
   own_mod=FALSE;
   mod=NULL;
   jobj=jv0?Jtoobject(jc,jv0):NULL;
   jsm=(jobj?(struct WasmJsModule *)Jointernal(jobj):NULL);
   if(jsm && jsm->mod)
      mod=jsm->mod;
   else
   {  bytes=BytesFromJsString(jc,jv0,&len);
      if(!bytes)
      {  Jasgobject(jc,NULL,NULL);
         return;
      }
      mod=Wasm_Load(bytes,len,&err);
      Freemem(bytes);
      if(!mod)
      {  Jasgobject(jc,NULL,NULL);
         return;
      }
      own_mod=TRUE;
   }
   inst=InstantiateModule(mod,&err);
   if(!inst)
   {  if(own_mod) Wasm_DestroyModule(mod);
      Jasgobject(jc,NULL,NULL);
      return;
   }
   Wasm_SetBudget(inst,WASMJS_BUDGET);
   jsi=ALLOCSTRUCT(WasmJsInstance,1,MEMF_CLEAR);
   if(!jsi)
   {  Wasm_DestroyInstance(inst);
      if(own_mod) Wasm_DestroyModule(mod);
      Jasgobject(jc,NULL,NULL);
      return;
   }
   jsi->inst=inst;
   jsi->owned_mod=NULL;
   if(own_mod)
   {  jsi->owned_mod=mod;
      jmod=WrapModule(jc,mod,TRUE);
   }
   else jmod=jobj;
   jinst=WrapInstance(jc,jsi);
   jresult=MakeResult(jc,jmod,jinst);
   Jasgobject(jc,NULL,jresult);
}

static void MethodInstantiateBase64(struct Jcontext *jc)
{  UBYTE *b64,*bytes;
   ULONG len;
   struct Jobject *jresult;

   if(!WasmAvailable())
   {  Jasgobject(jc,NULL,NULL);
      return;
   }
   b64=Jtostring(jc,Jfargument(jc,0));
   if(!b64 || !*b64)
   {  Jasgobject(jc,NULL,NULL);
      return;
   }
   bytes=DecodeBase64(b64,(ULONG)strlen((char *)b64),&len);
   if(!bytes)
   {  Jasgobject(jc,NULL,NULL);
      return;
   }
   jresult=ResultFromBytes(jc,bytes,len);
   Jasgobject(jc,NULL,jresult);
}

static void MethodInstantiateFile(struct Jcontext *jc)
{  UBYTE *path;
   BPTR fh;
   LONG size;
   UBYTE *bytes;
   struct Jobject *jresult;

   if(!WasmAvailable())
   {  Jasgobject(jc,NULL,NULL);
      return;
   }
   path=Jtostring(jc,Jfargument(jc,0));
   if(!path || !*path)
   {  Jasgobject(jc,NULL,NULL);
      return;
   }
   fh=Open(path,MODE_OLDFILE);
   if(!fh)
   {  Jasgobject(jc,NULL,NULL);
      return;
   }
   Seek(fh,0,OFFSET_END);
   size=Seek(fh,0,OFFSET_BEGINNING);
   if(size<=0)
   {  Close(fh);
      Jasgobject(jc,NULL,NULL);
      return;
   }
   bytes=(UBYTE *)Allocmem((ULONG)size,MEMF_PUBLIC);
   if(!bytes)
   {  Close(fh);
      Jasgobject(jc,NULL,NULL);
      return;
   }
   if(Read(fh,bytes,size)!=size)
   {  Freemem(bytes);
      Close(fh);
      Jasgobject(jc,NULL,NULL);
      return;
   }
   Close(fh);
   jresult=ResultFromBytes(jc,bytes,(ULONG)size);
   Jasgobject(jc,NULL,jresult);
}

/* instantiateUrl(url, callbackName)
 * Fetches url (relative to the document) as raw bytes, instantiates, then
 * runs:  callbackName(WebAssembly._last)
 * _last is the {module,instance} result, or null on failure.
 * Returns true if the fetch was started. */
static void MethodInstantiateUrl(struct Jcontext *jc)
{  UBYTE *urlstr,*cbname;
   struct Frame *fr;
   void *urlobj;
   UBYTE *referer;
   struct WasmFetch *wf;
   struct WasmFetchMap *map,*m;
   struct Jobject *wasmjo;
   ULONG windowkey;
   void *fetch;
   BOOL still;

   Jasgboolean(jc,NULL,FALSE);
   if(!WasmAvailable()) return;

   urlstr=Jtostring(jc,Jfargument(jc,0));
   cbname=Jtostring(jc,Jfargument(jc,1));
   if(!urlstr || !*urlstr) return;

   fr=Getjsframe(jc);
   if(!fr || !fr->jobject) return;

   {  struct Jvar *jvwa;
      jvwa=Jproperty(jc,fr->jobject,"WebAssembly");
      wasmjo=jvwa?Jtoobject(jc,jvwa):NULL;
   }
   if(!wasmjo) return;

   urlobj=Findurl(Getjscurrenturlname(jc),urlstr,0);
   if(!urlobj) return;

   referer=(UBYTE *)Agetattr((void *)Agetattr(fr,AOFRM_Url),AOURL_Url);
   windowkey=0;
   if(fr->win) windowkey=Agetattr(fr->win,AOWIN_Key);

   wf=ALLOCSTRUCT(WasmFetch,1,MEMF_CLEAR);
   if(!wf) return;
   wf->frame=fr;
   wf->wasmjo=wasmjo;
   if(cbname && *cbname) wf->callback=Dupstr(cbname,-1);

   /* Register before Anewobject — Newfetch starts the driver immediately and
    * on OS4 the local reader can finish before Anewobject returns. */
   map=ALLOCSTRUCT(WasmFetchMap,1,MEMF_CLEAR);
   if(!map)
   {  if(wf->callback) FREE(wf->callback);
      FREE(wf);
      return;
   }
   map->url=urlobj;
   map->wf=wf;
   if(!wasmfetchmaps.first && !wasmfetchmaps.last)
      NEWLIST(&wasmfetchmaps);
   ADDTAIL(&wasmfetchmaps,map);

   fetch=Anewobject(AOTP_FETCH,
      AOFCH_Url,urlobj,
      AOFCH_Name,urlstr,
      AOFCH_Referer,referer,
      AOFCH_Nocache,TRUE,
      AOFCH_Jframe,fr,
      AOFCH_Windowkey,windowkey,
      TAG_END);

   /* FinishWasmFetch may have freed map/wf during Anewobject. */
   still=FALSE;
   for(m=wasmfetchmaps.first;m;m=m->next)
   {  if(m==map) { still=TRUE; break; } }
   if(!still)
   {  /* Completed synchronously; callback already ran. */
      Jasgboolean(jc,NULL,TRUE);
      return;
   }
   if(!fetch)
   {  Disposewasmfetch(map->wf,FALSE);
      return;
   }
   map->wf->fetch=(struct Fetch *)fetch;
   map->source=fetch;
   Jasgboolean(jc,NULL,TRUE);
}

static void MethodAvailable(struct Jcontext *jc)
{  Jasgboolean(jc,NULL,(WasmAvailable()?TRUE:FALSE));
}

void Initwasmjs(void)
{  NEWLIST(&wasmfetchmaps);
}

void Exitwasmjs(void)
{  struct WasmFetchMap *map;
   struct WasmFetch *wf;
   while(!ISEMPTY(&wasmfetchmaps))
   {  map=(struct WasmFetchMap *)REMHEAD(&wasmfetchmaps);
      if(!map) break;
      wf=map->wf;
      FREE(map);
      if(wf)
      {  /* Detach map entry already removed; cancel any still-live fetch. */
         wf->aborted=TRUE;
         if(wf->fetch)
         {  Asetattrs((struct Aobject *)wf->fetch,AOFCH_Cancel,TRUE,TAG_END);
            Adisposeobject((struct Aobject *)wf->fetch);
            wf->fetch=NULL;
         }
         if(wf->callback) FREE(wf->callback);
         wf->callback=NULL;
         Freebuffer(&wf->buf);
         FREE(wf);
      }
   }
   NEWLIST(&wasmfetchmaps);
}

void Addwasmjs(struct Jcontext *jc,struct Jobject *parent)
{  struct Jobject *jo;
   struct Jvar *jv;

   /* Always publish window.WebAssembly under AWeb4 so pages can probe
    * available() instead of seeing typeof === "undefined". Methods no-op
    * when awebwasm.aweblib is missing or DOWA is off. */
   if(!jc || !parent) return;
   Openwasmlib(); /* best-effort; may leave AWebWasmBase NULL */

   jo=Newjobject(jc);
   if(!jo) return;
   Addjfunction(jc,jo,"validate",MethodValidate,"bytes",NULL);
   Addjfunction(jc,jo,"compile",MethodCompile,"bytes",NULL);
   Addjfunction(jc,jo,"instantiate",MethodInstantiate,"bytesOrModule","importObject",NULL);
   Addjfunction(jc,jo,"instantiateFile",MethodInstantiateFile,"path",NULL);
   Addjfunction(jc,jo,"instantiateBase64",MethodInstantiateBase64,"b64",NULL);
   Addjfunction(jc,jo,"instantiateUrl",MethodInstantiateUrl,"url","callback",NULL);
   Addjfunction(jc,jo,"available",MethodAvailable,NULL);
   if((jv=Jproperty(jc,parent,"WebAssembly")))
   {  Setjproperty(jv,JPROPHOOK_READONLY,NULL);
      Jasgobject(jc,jv,jo);
   }
}

#else /* !AWEB4 */

#include "wasmjs.h"

void Addwasmjs(struct Jcontext *jc,struct Jobject *parent)
{  (void)jc;
   (void)parent;
}

#endif /* AWEB4 */
