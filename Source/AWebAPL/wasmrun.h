/* wasmrun.h - AWeb Wasm helper runner.
 * Aweb_WasmRunFile() is a no-op (WASM_OK, no result) when awebwasm.aweblib
 * is missing or prefs.browser.dowasm is off — no Wasm session is assumed. */
#ifndef AWEB_WASMRUN_H
#define AWEB_WASMRUN_H

#include "wasm.h"

struct WasmRunResult
{  LONG err;
   LONG trap;
   struct WasmValue result;
   BOOL has_result;
};

extern LONG Aweb_WasmRunFile(UBYTE *path, UBYTE *export_name,
   struct WasmValue *args, ULONG nargs,
   struct WasmRunResult *out);

#endif
