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

/* wasm.h - Public Amiga Wasm MVP integer interpreter API */

#ifndef AWEB_WASM_H
#define AWEB_WASM_H

#ifndef WASM_HOST_TEST
#ifndef EXEC_TYPES_H
#include <exec/types.h>
#endif
#endif

/* ---- Result / trap codes ------------------------------------------------ */

#define WASM_OK                 0
#define WASM_ERR_MALFORMED      1
#define WASM_ERR_INVALID        2
#define WASM_ERR_LINK           3
#define WASM_ERR_TRAP           4
#define WASM_ERR_NOMEM          5
#define WASM_ERR_UNSUPPORTED    6
#define WASM_ERR_NOTFOUND       7
#define WASM_ERR_ARG            8

#define WASM_TRAP_NONE          0
#define WASM_TRAP_UNREACHABLE   1
#define WASM_TRAP_MEM_OOB       2
#define WASM_TRAP_DIV0          3
#define WASM_TRAP_OVERFLOW      4
#define WASM_TRAP_INDIRECT      5
#define WASM_TRAP_TABLE_OOB     6
#define WASM_TRAP_UNIMPLEMENTED 7
#define WASM_TRAP_BUDGET        8
#define WASM_TRAP_STACK         9
#define WASM_TRAP_HOST          10

/* ---- Value types (Wasm encoding) ---------------------------------------- */

#define WASM_TYPE_I32           0x7F
#define WASM_TYPE_I64           0x7E
#define WASM_TYPE_F32           0x7D
#define WASM_TYPE_F64           0x7C
#define WASM_TYPE_FUNCREF       0x70
#define WASM_TYPE_EXTERNREF     0x6F

#define WASM_EXT_FUNC           0x00
#define WASM_EXT_TABLE          0x01
#define WASM_EXT_MEM            0x02
#define WASM_EXT_GLOBAL         0x03

#define WASM_PAGE_SIZE          65536UL
#define WASM_DEFAULT_MAX_PAGES  256UL    /* 16 MiB hard cap default */
#define WASM_DEFAULT_MAX_FRAMES 256UL
#define WASM_DEFAULT_BUDGET     0UL      /* 0 = unlimited */

/* ---- Value cell --------------------------------------------------------- */

struct WasmI64
{  ULONG lo;
   ULONG hi;
};

struct WasmValue
{  UBYTE type;                 /* WASM_TYPE_I32 / I64 (F* reserved) */
   union
   {  LONG i32;
      struct WasmI64 i64;
      ULONG bits32;
      struct WasmI64 bits64;
   } u;
};

/* ---- Opaque handles ----------------------------------------------------- */

struct WasmModule;
struct WasmInstance;

/* Host import: return WASM_TRAP_* (NONE = success). */
typedef LONG (*WasmHostFn)(struct WasmInstance *inst,
   struct WasmValue *args, ULONG nargs,
   struct WasmValue *results, ULONG nresults,
   APTR userdata);

/* Feedback during long runs: return TRUE to continue, FALSE to stop (budget trap). */
typedef BOOL (*WasmFeedback)(struct WasmInstance *inst, APTR userdata);

struct WasmImport
{  UBYTE *module_name;         /* e.g. "console" */
   UBYTE *field_name;          /* e.g. "log" */
   UBYTE kind;                 /* WASM_EXT_* */
   union
   {  struct
      {  WasmHostFn fn;
         APTR userdata;
         UBYTE *param_types;   /* array of WASM_TYPE_*; may be NULL if nparams==0 */
         ULONG nparams;
         UBYTE *result_types;
         ULONG nresults;
      } func;
      struct
      {  ULONG initial_pages;
         ULONG max_pages;      /* 0 = no declared max beyond engine cap */
      } memory;
      struct
      {  ULONG initial;
         ULONG maximum;        /* 0 = unbounded within engine */
         UBYTE elem_type;      /* WASM_TYPE_FUNCREF */
      } table;
      struct
      {  UBYTE valtype;
         BOOL mutable;
         struct WasmValue init;
      } global;
   } u;
};

/* ---- Public API --------------------------------------------------------- */

/* Load and validate a Wasm binary. On failure *err is set and NULL returned. */
struct WasmModule *Wasm_Load(UBYTE *bytes, ULONG len, LONG *err);

/* Destroy a loaded module (safe if NULL). */
void Wasm_DestroyModule(struct WasmModule *m);

/* Instantiate with host imports. Unresolved imports fail with WASM_ERR_LINK. */
struct WasmInstance *Wasm_Instantiate(struct WasmModule *m,
   struct WasmImport *imports, ULONG nimports, LONG *err);

void Wasm_DestroyInstance(struct WasmInstance *inst);

/* Call a named exported function. Returns WASM_OK or error; trap via Wasm_Trap(). */
LONG Wasm_Call(struct WasmInstance *inst, UBYTE *export_name,
   struct WasmValue *args, ULONG nargs,
   struct WasmValue *results, ULONG nresults);

/* Last trap code for instance (WASM_TRAP_*). */
LONG Wasm_Trap(struct WasmInstance *inst);

/* Linear memory helpers (bounds-checked). */
ULONG Wasm_MemSize(struct WasmInstance *inst);          /* bytes */
UBYTE *Wasm_MemPtr(struct WasmInstance *inst);          /* may be NULL if no mem */
BOOL Wasm_MemCheck(struct WasmInstance *inst, ULONG offset, ULONG len);

/* Engine limits (call before Instantiate; also settable on instance). */
void Wasm_SetMaxPages(struct WasmModule *m, ULONG pages);
void Wasm_SetMaxFrames(struct WasmInstance *inst, ULONG frames);
void Wasm_SetBudget(struct WasmInstance *inst, ULONG instructions); /* 0=unlimited */
void Wasm_SetFeedback(struct WasmInstance *inst, WasmFeedback fb, APTR userdata);

/* Fill imps[] with console.log / env.abort / wasi fd_write using host
 * function pointers that live inside awebwasm.aweblib. Returns count
 * written (0 if maximps < 3). Do not take addresses of Wasm_Host*. */
ULONG Wasm_DefaultImports(struct WasmImport *imps, ULONG maximps);

/* Built-in host helpers — in-lib only; not usable as address-taken libcalls. */
LONG Wasm_HostConsoleLog(struct WasmInstance *inst,
   struct WasmValue *args, ULONG nargs,
   struct WasmValue *results, ULONG nresults, APTR userdata);

LONG Wasm_HostWasiFdWrite(struct WasmInstance *inst,
   struct WasmValue *args, ULONG nargs,
   struct WasmValue *results, ULONG nresults, APTR userdata);

LONG Wasm_HostAbort(struct WasmInstance *inst,
   struct WasmValue *args, ULONG nargs,
   struct WasmValue *results, ULONG nresults, APTR userdata);

/* Dump module summary to DOS output (CLI). */
void Wasm_DumpModule(struct WasmModule *m);

/* Error string for WASM_ERR_* codes. */
UBYTE *Wasm_ErrStr(LONG err);
UBYTE *Wasm_TrapStr(LONG trap);

#endif /* AWEB_WASM_H */
