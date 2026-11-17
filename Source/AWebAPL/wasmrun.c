/**********************************************************************
 *
 * Copyright (C) 2026 amigazen project
 *
 **********************************************************************/

/* wasmrun.c - Narrow AWeb helper: load/run Wasm with CPU/memory budgets.
 * If awebwasm.aweblib is missing or dowasm is off, every entry point no-ops
 * and never calls into a NULL library base (no Wasm session). */

#include "aweb.h"
#include "wasmlib.h"
#include "wasmrun.h"
#include <proto/dos.h>
#include <string.h>

#define AWEB_WASM_DEFAULT_BUDGET  2000000UL
#define AWEB_WASM_DEFAULT_PAGES   16UL

static void WasmRunNoop(struct WasmRunResult *out)
{  if(out)
   {  out->err = WASM_OK;
      out->trap = WASM_TRAP_NONE;
      out->has_result = FALSE;
      memset(&out->result, 0, sizeof(out->result));
   }
}

LONG Aweb_WasmRunFile(UBYTE *path, UBYTE *export_name,
   struct WasmValue *args, ULONG nargs,
   struct WasmRunResult *out)
{  BPTR fh;
   LONG size;
   UBYTE *bytes;
   LONG err;
   struct WasmModule *mod;
   struct WasmInstance *inst;
   struct WasmImport imps[4];
   ULONG nimps;
   struct WasmValue results[1];

   /* No library => no session: do not open files or issue libcalls. */
   if(!path)
   {  WasmRunNoop(out);
      if(out) out->err = WASM_ERR_ARG;
      return WASM_ERR_ARG;
   }
   if(!Openwasmlib() || !WasmAvailable() || !AWebWasmBase)
   {  WasmRunNoop(out);
      return WASM_OK;
   }

   fh = Open(path, MODE_OLDFILE);
   if(!fh)
   {  if(out)
      {  out->err = WASM_ERR_NOTFOUND;
         out->trap = WASM_TRAP_NONE;
         out->has_result = FALSE;
      }
      return WASM_ERR_NOTFOUND;
   }
   Seek(fh, 0, OFFSET_END);
   size = Seek(fh, 0, OFFSET_BEGINNING);
   if(size <= 0)
   {  Close(fh);
      if(out)
      {  out->err = WASM_ERR_MALFORMED;
         out->trap = WASM_TRAP_NONE;
         out->has_result = FALSE;
      }
      return WASM_ERR_MALFORMED;
   }
   bytes = (UBYTE *)AllocVec((ULONG)size, MEMF_PUBLIC);
   if(!bytes)
   {  Close(fh);
      if(out)
      {  out->err = WASM_ERR_NOMEM;
         out->trap = WASM_TRAP_NONE;
         out->has_result = FALSE;
      }
      return WASM_ERR_NOMEM;
   }
   if(Read(fh, bytes, size) != size)
   {  FreeVec(bytes);
      Close(fh);
      if(out)
      {  out->err = WASM_ERR_MALFORMED;
         out->trap = WASM_TRAP_NONE;
         out->has_result = FALSE;
      }
      return WASM_ERR_MALFORMED;
   }
   Close(fh);

   /* Re-check before every libcall in case the base was closed underneath us. */
   if(!AWebWasmBase)
   {  FreeVec(bytes);
      WasmRunNoop(out);
      return WASM_OK;
   }

   mod = Wasm_Load(bytes, (ULONG)size, &err);
   FreeVec(bytes);
   if(!mod)
   {  if(out)
      {  out->err = err;
         out->trap = WASM_TRAP_NONE;
         out->has_result = FALSE;
      }
      return err;
   }
   if(!AWebWasmBase)
   {  WasmRunNoop(out);
      return WASM_OK;
   }
   Wasm_SetMaxPages(mod, AWEB_WASM_DEFAULT_PAGES);

   /* Host fn pointers must come from inside the aweblib (not libcall stubs). */
   nimps = Wasm_DefaultImports(imps, 4);
   if(nimps == 0)
   {  if(AWebWasmBase) Wasm_DestroyModule(mod);
      if(out)
      {  out->err = WASM_ERR_ARG;
         out->trap = WASM_TRAP_NONE;
         out->has_result = FALSE;
      }
      return WASM_ERR_ARG;
   }

   if(!AWebWasmBase)
   {  WasmRunNoop(out);
      return WASM_OK;
   }
   inst = Wasm_Instantiate(mod, imps, nimps, &err);
   if(!inst)
   {  if(AWebWasmBase) Wasm_DestroyModule(mod);
      if(out)
      {  out->err = err;
         out->trap = WASM_TRAP_NONE;
         out->has_result = FALSE;
      }
      return err;
   }
   Wasm_SetBudget(inst, AWEB_WASM_DEFAULT_BUDGET);

   if(!export_name) export_name = (UBYTE *)"_start";
   err = Wasm_Call(inst, export_name, args, nargs, results, 1);
   if(err == WASM_ERR_NOTFOUND && strcmp((char *)export_name, "_start") == 0)
      err = Wasm_Call(inst, (UBYTE *)"main", args, nargs, results, 1);

   if(out)
   {  out->err = err;
      out->trap = AWebWasmBase ? Wasm_Trap(inst) : WASM_TRAP_NONE;
      if(err == WASM_OK)
      {  out->result = results[0];
         out->has_result = TRUE;
      }
      else
         out->has_result = FALSE;
   }

   if(AWebWasmBase)
   {  Wasm_DestroyInstance(inst);
      Wasm_DestroyModule(mod);
   }
   return err;
}
