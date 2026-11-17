#ifndef CLIB_QUICKJS_PROTOS_H
#define CLIB_QUICKJS_PROTOS_H

/*
 * Consumer prototypes for the installed nea-quickjs VBCC quickjs.library
 * (amiga/libs, $VER 0.239).  LVOs match library/vbcc/quickjs_lib.sfd.
 *
 * JSValue is 16 bytes (payload + int64 tag) — JS_NAN_BOXING=0 ABI.
 * Tag halves are big-endian (tag_hi at lower address) to match long long.
 */

#ifndef EXEC_TYPES_H
#include <exec/types.h>
#endif

typedef struct JSRuntime JSRuntime;
typedef struct JSContext JSContext;
typedef ULONG JSClassID;
typedef ULONG JSAtom;

typedef union JSValueUnion {
    long int32;
    double float64;
    void *ptr;
    long sbi;
} JSValueUnion;

/* 16-byte JSValue: 8-byte payload + 8-byte tag (VBCC long long, big-endian).
 * tag_hi is the high half at the lower address (68k big-endian int64). */
typedef struct JSValue {
    JSValueUnion u;
    ULONG tag_hi;
    ULONG tag_lo;
} JSValue;

#define JSValueConst JSValue

/* Class finalizer / optional hooks — layout matches quickjs.h JSClassDef. */
typedef struct JSClassDef {
    const char *class_name;
    void (*finalizer)(JSRuntime *rt, JSValue val);
    void (*gc_mark)(JSRuntime *rt, JSValueConst val, void *mark_func);
    void *call;
    void *exotic;
} JSClassDef;

/* JSCFunctionEnum values (quickjs-ng). */
#define JS_CFUNC_generic                 0
#define JS_CFUNC_generic_magic           1
#define JS_CFUNC_constructor             2
#define JS_CFUNC_constructor_magic       3
#define JS_CFUNC_constructor_or_func     4
#define JS_CFUNC_constructor_or_func_magic 5
#define JS_CFUNC_f_f                     6
#define JS_CFUNC_f_f_f                   7
#define JS_CFUNC_getter                  8
#define JS_CFUNC_setter                  9
#define JS_CFUNC_getter_magic           10
#define JS_CFUNC_setter_magic           11
#define JS_CFUNC_iterator_next          12

#define JS_PROP_CONFIGURABLE  (1 << 0)
#define JS_PROP_WRITABLE      (1 << 1)
#define JS_PROP_ENUMERABLE    (1 << 2)
#define JS_PROP_C_W_E         (JS_PROP_CONFIGURABLE|JS_PROP_WRITABLE|JS_PROP_ENUMERABLE)

#define JS_DEF_CFUNC          0
#define JS_DEF_CGETSET        1
#define JS_DEF_CGETSET_MAGIC  2

/* VBCC layout of JSCFunctionListEntry (library reads this shape). */
typedef struct JSCFunctionListEntry {
    const char *name;
    unsigned char prop_flags;
    unsigned char def_type;
    short magic;
    union {
        struct {
            unsigned char length;
            unsigned char cproto;
            unsigned short pad;
            void *cfunc;
        } func;
        struct {
            void *get;
            void *set;
        } getset;
        void *raw[2];
    } u;
} JSCFunctionListEntry;

JSRuntime *QJS_NewRuntime(void);
void QJS_FreeRuntime(JSRuntime *rt);
JSContext *QJS_NewContext(JSRuntime *rt);
JSContext *QJS_NewContextRaw(JSRuntime *rt);
void QJS_FreeContext(JSContext *ctx);
const char *QJS_GetVersion(void);
void QJS_SetMemoryLimit(JSRuntime *rt, ULONG limit);
void QJS_SetMaxStackSize(JSRuntime *rt, ULONG stack_size);
void QJS_RunGC(JSRuntime *rt);
void *QJS_GetRuntimeOpaque(JSRuntime *rt);
void QJS_SetRuntimeOpaque(JSRuntime *rt, void *opaque);
void *QJS_GetContextOpaque(JSContext *ctx);
void QJS_SetContextOpaque(JSContext *ctx, void *opaque);
JSRuntime *QJS_GetRuntime(JSContext *ctx);
void QJS_SetClassProto(JSContext *ctx, JSClassID class_id, JSValue *obj_ptr);
void QJS_GetClassProto(JSValue *result, JSContext *ctx, JSClassID class_id);

int QJS_AddBaseObjects(JSContext *ctx);
int QJS_AddEval(JSContext *ctx);
int QJS_AddDate(JSContext *ctx);
int QJS_AddRegExp(JSContext *ctx);
int QJS_AddJSON(JSContext *ctx);
int QJS_AddProxy(JSContext *ctx);
int QJS_AddMapSet(JSContext *ctx);
int QJS_AddTypedArrays(JSContext *ctx);
int QJS_AddPromise(JSContext *ctx);
int QJS_AddBigInt(JSContext *ctx);
int QJS_AddRegExpCompiler(JSContext *ctx);

void QJS_Eval(JSValue *result, JSContext *ctx, const char *input,
              ULONG input_len, const char *filename, int eval_flags);
long QJS_EvalBuf(JSContext *ctx, const char *input, ULONG input_len,
                 const char *filename, int eval_flags);

void QJS_FreeValue(JSContext *ctx, JSValue *val);
void QJS_FreeValueRT(JSRuntime *rt, JSValue *val);
void QJS_DupValue(JSValue *result, JSContext *ctx, const JSValue *val);
void QJS_NewStringLen(JSValue *result, JSContext *ctx, const char *str, ULONG len);
const char *QJS_ToCStringLen2(JSContext *ctx, ULONG *plen,
                              const JSValue *val, int cesu8);
void QJS_FreeCString(JSContext *ctx, const char *ptr);
int QJS_ToBool(JSContext *ctx, const JSValue *val);
int QJS_ToInt32(JSContext *ctx, long *pres, const JSValue *val);

void QJS_NewObject(JSValue *result, JSContext *ctx);
void QJS_NewObjectClass(JSValue *result, JSContext *ctx, JSClassID class_id);
void QJS_NewObjectProto(JSValue *result, JSContext *ctx, const JSValue *proto);
void QJS_NewArray(JSValue *result, JSContext *ctx);
int QJS_IsFunction(JSContext *ctx, const JSValue *val);
void QJS_GetGlobalObject(JSValue *result, JSContext *ctx);
void QJS_Throw(JSValue *result, JSContext *ctx, const JSValue *obj);
void QJS_GetException(JSValue *result, JSContext *ctx);
int QJS_HasException(JSContext *ctx);
void QJS_ThrowOutOfMemory(JSValue *result, JSContext *ctx);
void QJS_StdDumpError(JSContext *ctx);

void *QJS_Malloc(JSContext *ctx, ULONG size);
void QJS_Free(JSContext *ctx, void *ptr);
void *QJS_Mallocz(JSContext *ctx, ULONG size);

void QJS_GetPropertyUint32(JSValue *result, JSContext *ctx,
                           const JSValue *this_val, ULONG idx);
void QJS_GetPropertyStr(JSValue *result, JSContext *ctx,
                        const JSValue *this_val, const char *prop);
int QJS_SetPropertyUint32(JSContext *ctx, const JSValue *this_val,
                          ULONG idx, JSValue *val);
int QJS_SetPropertyStr(JSContext *ctx, const JSValue *this_val,
                       const char *prop, JSValue *val);
int QJS_SetPrototype(JSContext *ctx, JSValue *obj, const JSValue *proto);
int QJS_DefinePropertyValueStr(JSContext *ctx, const JSValue *this_val,
                               JSValue *val, const char *prop, int flags);

/* SFD register order for SetOpaque is (obj,opaque)(a1/a0). */
void QJS_SetOpaque(JSValue *obj, void *opaque);
void *QJS_GetOpaque(const JSValue *obj, JSClassID class_id);
void *QJS_GetOpaque2(JSContext *ctx, const JSValue *obj, JSClassID class_id);

JSAtom QJS_NewAtom(JSContext *ctx, const char *str);
void QJS_FreeAtom(JSContext *ctx, JSAtom atom);

void QJS_Call(JSValue *result, JSContext *ctx, const JSValue *func,
              const JSValue *this_val, int argc, JSValue *argv);
void QJS_CallConstructor(JSValue *result, JSContext *ctx, const JSValue *func,
                         JSValue *argv, int argc);

JSClassID QJS_NewClassID(JSRuntime *rt, JSClassID *pclass_id);
/* SFD: (rt, class_def, class_id)(a0/a1/d0) — matches LIBQJS_NewClass regs. */
int QJS_NewClass(JSRuntime *rt, const JSClassDef *class_def, JSClassID class_id);

void QJS_NewCFunction2(JSValue *result, JSContext *ctx, void *func,
                       const char *name, int length, int cproto, int magic);
int QJS_SetConstructor(JSContext *ctx, JSValue *func, JSValue *proto);
int QJS_SetPropertyFunctionList(JSContext *ctx, JSValue *obj,
                                const JSCFunctionListEntry *tab, int len);

/* Return non-zero to abort the current JS evaluation ("interrupted"). */
typedef int JSInterruptHandler(JSRuntime *rt, void *opaque);
void QJS_SetInterruptHandler(JSRuntime *rt, JSInterruptHandler *cb,
                             void *opaque);

#endif /* CLIB_QUICKJS_PROTOS_H */
