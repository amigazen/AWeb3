#ifndef PRAGMAS_QUICKJS_PRAGMAS_H
#define PRAGMAS_QUICKJS_PRAGMAS_H

/*
 * SAS/C pragmas for nea-quickjs VBCC quickjs.library (QJSBase / sfd 0.239).
 * Offsets match library/vbcc/quickjs_lib.sfd — not the older SAS/C 0.49 FD.
 * Mask: register nibbles right-to-left, then two-digit arg count.
 */

#ifndef CLIB_QUICKJS_PROTOS_H
#include <clib/quickjs_protos.h>
#endif

#pragma libcall QJSBase QJS_NewRuntime                   1e 0
#pragma libcall QJSBase QJS_FreeRuntime                  24 801
#pragma libcall QJSBase QJS_NewContext                   2a 801
#pragma libcall QJSBase QJS_NewContextRaw                30 801
#pragma libcall QJSBase QJS_FreeContext                  36 801
#pragma libcall QJSBase QJS_GetVersion                   3c 0
#pragma libcall QJSBase QJS_SetMemoryLimit               42 0802
#pragma libcall QJSBase QJS_SetMaxStackSize              48 0802
#pragma libcall QJSBase QJS_RunGC                        4e 801
#pragma libcall QJSBase QJS_AddBaseObjects               54 801
#pragma libcall QJSBase QJS_AddEval                      5a 801
#pragma libcall QJSBase QJS_AddDate                      60 801
#pragma libcall QJSBase QJS_AddRegExp                    66 801
#pragma libcall QJSBase QJS_AddJSON                      6c 801
#pragma libcall QJSBase QJS_AddProxy                     72 801
#pragma libcall QJSBase QJS_AddMapSet                    78 801
#pragma libcall QJSBase QJS_AddTypedArrays               7e 801
#pragma libcall QJSBase QJS_AddPromise                   84 801
#pragma libcall QJSBase QJS_AddBigInt                    108 801
#pragma libcall QJSBase QJS_AddRegExpCompiler            10e 801
#pragma libcall QJSBase QJS_Eval                         a2 1B0A9806
#pragma libcall QJSBase QJS_GetRuntimeOpaque             ae 801
#pragma libcall QJSBase QJS_SetRuntimeOpaque             b4 9802
#pragma libcall QJSBase QJS_GetContextOpaque             e4 801
#pragma libcall QJSBase QJS_SetContextOpaque             ea 9802
#pragma libcall QJSBase QJS_GetRuntime                   f0 801
#pragma libcall QJSBase QJS_SetClassProto                f6 A0803
#pragma libcall QJSBase QJS_GetClassProto                fc 09803
#pragma libcall QJSBase QJS_FreeValue                    138 9802
#pragma libcall QJSBase QJS_FreeValueRT                  13e 9802
#pragma libcall QJSBase QJS_DupValue                     144 A9803
#pragma libcall QJSBase QJS_NewStringLen                 162 0A9804
#pragma libcall QJSBase QJS_ToCStringLen2                17a 09A804
#pragma libcall QJSBase QJS_FreeCString                  180 9802
#pragma libcall QJSBase QJS_ToBool                       186 9802
#pragma libcall QJSBase QJS_ToInt32                      18c 9A803
#pragma libcall QJSBase QJS_NewObject                    1a4 9802
#pragma libcall QJSBase QJS_NewObjectClass               1aa 09803
#pragma libcall QJSBase QJS_NewObjectProto               1b0 A9803
#pragma libcall QJSBase QJS_NewArray                     1b6 9802
#pragma libcall QJSBase QJS_IsFunction                   1c2 9802
#pragma libcall QJSBase QJS_GetGlobalObject              1ce 9802
#pragma libcall QJSBase QJS_Throw                        1da A9803
#pragma libcall QJSBase QJS_GetException                 1e0 9802
#pragma libcall QJSBase QJS_HasException                 1e6 801
#pragma libcall QJSBase QJS_ThrowOutOfMemory             1f8 9802
#pragma libcall QJSBase QJS_Malloc                       204 0802
#pragma libcall QJSBase QJS_Free                         20a 9802
#pragma libcall QJSBase QJS_Mallocz                      21c 0802
#pragma libcall QJSBase QJS_GetPropertyUint32            22e 0A9804
#pragma libcall QJSBase QJS_GetPropertyStr               234 BA9804
#pragma libcall QJSBase QJS_SetPropertyUint32            246 A09804
#pragma libcall QJSBase QJS_SetPropertyStr               24c BA9804
#pragma libcall QJSBase QJS_SetPrototype                 25e A9803
#pragma libcall QJSBase QJS_DefinePropertyValueStr       29a 0BA9805
#pragma libcall QJSBase QJS_SetOpaque                    2a0 8902
#pragma libcall QJSBase QJS_GetOpaque                    2a6 0802
#pragma libcall QJSBase QJS_GetOpaque2                   2ac 09803
#pragma libcall QJSBase QJS_NewAtom                      2ca 9802
#pragma libcall QJSBase QJS_FreeAtom                     2dc 0802
#pragma libcall QJSBase QJS_Call                         300 10BA9806
#pragma libcall QJSBase QJS_CallConstructor              30c 0BA9805
#pragma libcall QJSBase QJS_NewClassID                   32a 9802
#pragma libcall QJSBase QJS_NewClass                     330 09803
#pragma libcall QJSBase QJS_NewCFunction2                378 210BA9807
#pragma libcall QJSBase QJS_SetConstructor               37e A9803
#pragma libcall QJSBase QJS_SetPropertyFunctionList      384 0A9804
#pragma libcall QJSBase QJS_EvalBuf                      432 1A09805
#pragma libcall QJSBase QJS_StdDumpError                 468 801
/* LVO -942: wall-clock / Ctrl-C watchdog. */
#pragma libcall QJSBase QJS_SetInterruptHandler          3ae A9803

#endif /* PRAGMAS_QUICKJS_PRAGMAS_H */
