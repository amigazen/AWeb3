/**********************************************************************
 *
 * Unified debug logging (HTTPDEBUG / httpdebug).
 *
 * Messages are length-capped (see aweblog.c).  Long %s values such as
 * Acid2 data:image/...;base64 URLs are clipped — unbounded vsprintf into
 * a stack buffer previously smashed the main task and looked like a
 * Waitformsg deadlock.
 *
 * Drain/diag helpers are stubs until the ring-buffer path lands.
 *
 **********************************************************************/

#ifndef AWEBLOG_H
#define AWEBLOG_H

#include <exec/types.h>
#include <exec/ports.h>
#include <exec/tasks.h>
#include <stdarg.h>

#include "aweblogdiag.h"

void InitAwebLog(void);
void FreeAwebLog(void);
void AwebLog(const char *facility, const char *fmt, ...);
void AwebLogV(const char *facility, const char *fmt, va_list ap);
void AwebLogRaw(const void *buf, long len);

/* Dump ring to Output() — exit / intentional only; can block on DOS. */
void AwebLogFlush(void);

/* Refresh published task list (call after start/stop). */
void AwebDiagSyncTasks(void);

/* Pointer to the live diag block (NULL before InitAwebLog). */
struct AwebDiag *AwebDiagPtr(void);

/* Used by task.c to publish port / Atask slots into AwebDiag. */
void AwebDiagSetTaskPort(struct MsgPort *port);
void AwebDiagSetTaskSlot(ULONG i,struct Task *task,const char *name,
   ULONG stacksize,ULONG state);
void AwebDiagSetNTasks(ULONG n);

/* Legacy tooltype — ignored on the hot path (was DOS-per-line). */
extern BOOL aweblog_console;

#endif
