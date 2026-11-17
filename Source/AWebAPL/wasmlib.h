/**********************************************************************
 *
 * Copyright (C) 2026 amigazen project
 *
 **********************************************************************/

/* wasmlib.h - AWeb host interface to awebwasm.aweblib
 *
 * Never call Wasm_* libcalls unless WasmAvailable() is TRUE (AWebWasmBase
 * non-NULL). Missing aweblib => Openwasmlib() returns NULL and loaders no-op.
 *
 * Do not take the address of Wasm_Host* — use Wasm_DefaultImports() so host
 * callbacks are in-lib C pointers (correct ABI for WasmHostFn).
 *
 * Libcall masks must match L_Wasm_* register lists in wasmlib.c exactly;
 * a wrong arity is SAS/C Warning 409 and a broken call at runtime.
 */

#ifndef AWEB_WASMLIB_H
#define AWEB_WASMLIB_H

#include "wasm.h"

extern struct Library *AWebWasmBase;

/* Opens awebwasm.aweblib when prefs.browser.dowasm is set. Returns NULL if
 * disabled or the library is missing; failure is sticky for the session. */
struct Library *Openwasmlib(void);

/* TRUE only when AWebWasmBase is open — there is a real Wasm session. */
BOOL WasmAvailable(void);

#ifdef __SASC
/* Libcalls require a live AWebWasmBase. Guard with WasmAvailable() first.
 * Mask = reverse(reg digits for each arg) || argcount (SAS/C pragma libcall). */
#pragma libcall AWebWasmBase Wasm_Load 1e 90803
#pragma libcall AWebWasmBase Wasm_DestroyModule 24 801
#pragma libcall AWebWasmBase Wasm_Instantiate 2a A09804
#pragma libcall AWebWasmBase Wasm_DestroyInstance 30 801
#pragma libcall AWebWasmBase Wasm_Call 36 1B0A9806
#pragma libcall AWebWasmBase Wasm_Trap 3c 801
#pragma libcall AWebWasmBase Wasm_MemSize 42 801
#pragma libcall AWebWasmBase Wasm_MemPtr 48 801
#pragma libcall AWebWasmBase Wasm_SetBudget 4e 0802
#pragma libcall AWebWasmBase Wasm_SetFeedback 54 A9803
#pragma libcall AWebWasmBase Wasm_HostConsoleLog 5a B1A09806
#pragma libcall AWebWasmBase Wasm_HostWasiFdWrite 60 B1A09806
#pragma libcall AWebWasmBase Wasm_SetMaxPages 66 0802
#pragma libcall AWebWasmBase Wasm_DefaultImports 6c 0802
#endif

#endif /* AWEB_WASMLIB_H */
