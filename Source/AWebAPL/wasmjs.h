/**********************************************************************
 *
 * Copyright (C) 2026 amigazen project
 *
 **********************************************************************/

/* wasmjs.h - AWEB4 optional WebAssembly JS façade */

#ifndef AWEB_WASMJS_H
#define AWEB_WASMJS_H

struct Jcontext;
struct Jobject;
struct Amsrcupdate;

/* Register window.WebAssembly when AWEB4 + awebwasm.aweblib available.
 * No-op if the library is missing or Wasm is disabled. */
extern void Addwasmjs(struct Jcontext *jc,struct Jobject *parent);

#ifdef AWEB4
extern void Initwasmjs(void);
extern void Exitwasmjs(void);
/* Binary-safe URL fetch sink; called from url.c Srcupdatefetch. */
extern long Wasmsrcupdate(void *urlobj,struct Amsrcupdate *ams);
#endif

#endif
