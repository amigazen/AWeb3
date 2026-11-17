/**********************************************************************
 *
 * AWebLogDump — read AWeb.Diag from another Shell while AWeb is hung.
 *
 * Usage: AWebLogDump [lines]
 *   lines = how many newest ring entries to print (default 80, max 2048)
 *
 * Does not call into AWeb code — FindSemaphore + memory reads only.
 *
 **********************************************************************/

#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/tasks.h>
#include <exec/ports.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aweblogdiag.h"

extern struct ExecBase *SysBase;

/* Must match amihttp HTPROG_* / libraries/amihttp.h */
static const char *StageName(ULONG stage)
{
   switch(stage)
   {
   case 0:  return "IDLE";
   case 1:  return "PERFORM";
   case 2:  return "DNS_ENTER";
   case 3:  return "DNS_LEAVE";
   case 4:  return "CONNECT";
   case 5:  return "CONNECTED";
   case 6:  return "SEND";
   case 7:  return "RECV_HDR";
   case 8:  return "WAITSELECT";
   case 9:  return "RECV_BODY";
   case 10: return "DONE";
   default: return "?";
   }
}

static const char *TaskStateName(UBYTE st)
{
   switch(st)
   {
   case TS_INVALID: return "INVALID";
   case TS_ADDED:   return "ADDED";
   case TS_RUN:     return "RUN";
   case TS_READY:   return "READY";
   case TS_WAIT:    return "WAIT";
   case TS_EXCEPT:  return "EXCEPT";
   case TS_REMOVED: return "REMOVED";
   default:         return "?";
   }
}

static ULONG StackUnused(struct Task *t, UBYTE paint)
{
   UBYTE *p;
   UBYTE *end;
   ULONG n;

   if(!t || !t->tc_SPLower || !t->tc_SPUpper)
      return 0;
   p = (UBYTE *)t->tc_SPLower;
   end = (UBYTE *)t->tc_SPUpper;
   n = 0;
   while(p < end && *p == paint)
   {
      n++;
      p++;
   }
   return n;
}

static void DumpTask(struct Task *t, const char *label, UBYTE paint)
{
   ULONG total;
   ULONG unused;
   ULONG used;

   if(!t)
   {
      printf("  %s: (null)\n", label);
      return;
   }
   total = (ULONG)t->tc_SPUpper - (ULONG)t->tc_SPLower;
   unused = StackUnused(t, paint);
   used = (total > unused) ? (total - unused) : 0;
   printf("  %s: task=%08lx name=\"%s\" state=%s(%u)\n",
      label,
      (unsigned long)t,
      t->tc_Node.ln_Name ? (char *)t->tc_Node.ln_Name : "",
      TaskStateName(t->tc_State),
      (unsigned)t->tc_State);
   printf("         SigWait=%08lx SigRecvd=%08lx SPReg=%08lx\n",
      (unsigned long)t->tc_SigWait,
      (unsigned long)t->tc_SigRecvd,
      (unsigned long)t->tc_SPReg);
   printf("         stack total=%lu unused_paint=%lu used~=%lu\n",
      (unsigned long)total,
      (unsigned long)unused,
      (unsigned long)used);
}

static long PortMsgCount(struct MsgPort *port)
{
   struct Message *m;
   long n;

   if(!port)
      return -1;
   n = 0;
   Forbid();
   for(m = (struct Message *)port->mp_MsgList.lh_Head;
      m->mn_Node.ln_Succ;
      m = (struct Message *)m->mn_Node.ln_Succ)
   {
      n++;
   }
   Permit();
   return n;
}

int main(int argc, char **argv)
{
   struct SignalSemaphore *ss;
   struct AwebDiag *d;
   ULONG want;
   ULONG have;
   ULONG from;
   ULONG i;
   ULONG slot;
   ULONG w;
   ULONG count;
   ULONG seq;
   char line[256];
   long portn;

   want = 80;
   if(argc > 1 && argv[1] && argv[1][0])
      want = (ULONG)atol(argv[1]);
   if(want < 1)
      want = 1;
   if(want > 2048)
      want = 2048;

   Forbid();
   ss = FindSemaphore((STRPTR)AWEBDIAG_SEMA_NAME);
   Permit();
   if(!ss)
   {
      printf("AWebLogDump: semaphore \"%s\" not found — is AWeb running?\n",
         AWEBDIAG_SEMA_NAME);
      return 10;
   }

   d = (struct AwebDiag *)ss;
   if(d->magic != AWEBDIAG_MAGIC)
   {
      printf("AWebLogDump: bad magic %08lx (expected %08lx)\n",
         (unsigned long)d->magic, (unsigned long)AWEBDIAG_MAGIC);
      return 10;
   }

   printf("=== AWeb.Diag v%lu ===\n", (unsigned long)d->version);

   printf("\n-- http progress --\n");
   printf("  stage=%lu (%s) task=%08lx eclk=%lu note=\"%s\"\n",
      (unsigned long)d->http.stage,
      StageName(d->http.stage),
      (unsigned long)d->http.task,
      (unsigned long)d->http.eclk,
      d->http.note);

   printf("\n-- main task --\n");
   DumpTask(d->main_task, "main", (UBYTE)d->stack_paint_byte);

   portn = PortMsgCount(d->task_port);
   printf("  task_port=%08lx msgs=%ld\n",
      (unsigned long)d->task_port, portn);

   printf("\n-- AWeb subtasks (%lu) --\n", (unsigned long)d->ntasks);
   for(i = 0; i < d->ntasks && i < AWEBDIAG_MAX_TASKS; i++)
   {
      printf("  [%lu] atask_state=%lu name=\"%s\" stacksize=%lu\n",
         (unsigned long)i,
         (unsigned long)d->tasks[i].state,
         d->tasks[i].name,
         (unsigned long)d->tasks[i].stacksize);
      DumpTask(d->tasks[i].task, "proc", (UBYTE)d->stack_paint_byte);
   }

   if(!d->ring || !d->w || !d->count || !d->seq)
   {
      printf("\n-- ring: pointers missing --\n");
      return 5;
   }

   Forbid();
   w = *d->w;
   count = *d->count;
   seq = *d->seq;
   Permit();

   have = count;
   if(have > d->ring_lines)
      have = d->ring_lines;
   if(want > have)
      want = have;
   from = w - want;

   printf("\n-- ring last %lu of %lu (seq=%lu w=%lu) --\n",
      (unsigned long)want,
      (unsigned long)have,
      (unsigned long)seq,
      (unsigned long)w);

   for(i = 0; i < want; i++)
   {
      slot = (from + i) % d->ring_lines;
      Forbid();
      memcpy(line, d->ring + slot * d->ring_line_max, d->ring_line_max);
      Permit();
      line[d->ring_line_max - 1] = '\0';
      if(line[0])
         printf("%s\n", line);
   }

   return 0;
}
