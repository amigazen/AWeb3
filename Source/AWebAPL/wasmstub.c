/**********************************************************************
 *
 * Copyright (C) 2026 amigazen project
 *
 **********************************************************************/

/* wasmstub.c - Classic AWeb stubs for Wasm symbols (aweb.lnk only).
 * AWeb4 links wasmjs.o / wasmrun.o instead. */

#include "aweb.h"
#include "wasmjs.h"
#include "wasmlib.h"

struct Library *AWebWasmBase;

struct Library *Openwasmlib(void)
{  return NULL;
}

BOOL WasmAvailable(void)
{  return FALSE;
}

void Closewasmlib(void)
{  AWebWasmBase=NULL;
}

void Initwasmjs(void)
{
}

void Exitwasmjs(void)
{
}

void Addwasmjs(struct Jcontext *jc,struct Jobject *parent)
{  (void)jc;
   (void)parent;
}

long Wasmsrcupdate(void *urlobj,struct Amsrcupdate *ams)
{  (void)urlobj;
   (void)ams;
   return 0;
}
