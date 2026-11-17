/**********************************************************************
 *
 * aweblogdiag.h — public hang-diagnosis snapshot published by AWeb.
 *
 * FindSemaphore("AWeb.Diag") returns &AwebDiag.sema.  Cast back to
 * struct AwebDiag * and read memory only — never call into AWeb while
 * it may be wedged.  AWebLogDump is the companion CLI.
 *
 **********************************************************************/

#ifndef AWEBLOGDIAG_H
#define AWEBLOGDIAG_H

#include <exec/types.h>
#include <exec/semaphores.h>
#include <exec/tasks.h>
#include <exec/ports.h>

#define AWEBDIAG_SEMA_NAME   "AWeb.Diag"
#define AWEBDIAG_MAGIC       0x41574447UL  /* 'AWDG' */
#define AWEBDIAG_VERSION     1
#define AWEBDIAG_MAX_TASKS   32
#define AWEBDIAG_STACK_PAINT 0xA5

/* http.stage values match amihttp HTPROG_* (libraries/amihttp.h). */
struct AwebDiagHttp
{  volatile ULONG stage;
   volatile ULONG task;     /* FindTask(NULL) of last writer */
   volatile ULONG eclk;     /* ReadEClock lo, 0 if unavailable */
   char note[80];
};

struct AwebDiagTask
{  struct Task *task;
   char name[32];
   ULONG stacksize;
   ULONG state;             /* Atask TSKS_* */
};

struct AwebDiag
{  struct SignalSemaphore sema; /* must be first — FindSemaphore target */
   ULONG magic;
   ULONG version;
   char *ring;              /* [ring_lines][ring_line_max] flat */
   ULONG ring_lines;
   ULONG ring_line_max;
   volatile ULONG *seq;
   volatile ULONG *w;       /* next write index (monotonic) */
   volatile ULONG *count;   /* lines stored, caps at ring_lines */
   struct Task *main_task;
   struct MsgPort *task_port;
   ULONG stack_paint_byte;  /* AWEBDIAG_STACK_PAINT */
   struct AwebDiagHttp http;
   ULONG ntasks;
   struct AwebDiagTask tasks[AWEBDIAG_MAX_TASKS];
};

#endif /* AWEBLOGDIAG_H */
