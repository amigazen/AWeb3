#ifndef PROTO_QUICKJS_H
#define PROTO_QUICKJS_H

/*
 * Lattice/SAS/C proto for nea-quickjs VBCC quickjs.library.
 * Base pointer is QJSBase (matches ##base _QJSBase in the sfd).
 */

#ifdef _NO_INLINE
#include <clib/quickjs_protos.h>
#else

#ifndef __NOLIBBASE__
extern struct Library *QJSBase;
#endif

#if defined(LATTICE) || defined(__SASC) || defined(_DCC)
#ifndef PRAGMAS_QUICKJS_PRAGMAS_H
#include <pragmas/quickjs_pragmas.h>
#endif
#else
#include <clib/quickjs_protos.h>
#endif

#endif /* _NO_INLINE */

#endif /* PROTO_QUICKJS_H */
