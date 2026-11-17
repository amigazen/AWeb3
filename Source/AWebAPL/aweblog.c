/**********************************************************************
 *
 * aweblog.c — single global debug log path for AWeb (guarded by httpdebug).
 *
 * Line format: {Mmm dd hh:mm:ss} aweb[0x{task}] {facility}: {message}
 *
 * Acid2 (and any page with large data: URLs) used to deadlock the UI when
 * httpdebug was on: Startdriver logged the full URL with vsprintf into a
 * 2048-byte stack buffer.  A single eyes PNG data: URL is >2.5 KB, so the
 * format smashed the main task stack mid-Relayoutkeepdoc / Waitformsg and
 * left subtasks blocked forever on ReplyPort.  Formatting is now length-
 * capped; long %s arguments are clipped with an ellipsis and byte count.
 *
 **********************************************************************/

#include "aweblog.h"

#include <dos/dos.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/utility.h>
#include <utility/date.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

extern struct Library *UtilityBase;
extern BOOL httpdebug;

struct SignalSemaphore debug_log_sema;
BOOL debug_log_sema_initialized = FALSE;
BOOL aweblog_console = FALSE;

/* Keep each line well under the main task's 16 KB stack budget. */
#define AWEBLOG_MSG_MAX  768
#define AWEBLOG_HEAD_MAX 160

static const char mon_ab[12][4] =
{
   "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"
};

static ULONG DateStampToAmigaSeconds(struct DateStamp *ds)
{
   ULONG days;
   ULONG mins;
   ULONG sec;

   days = (ULONG)ds->ds_Days;
   mins = (ULONG)ds->ds_Minute;
   sec = (ULONG)ds->ds_Tick / (ULONG)TICKS_PER_SECOND;
   return days * (24UL * 60UL * 60UL) + mins * 60UL + sec;
}

static void FormatTimestamp(char *buf, long buflen)
{
   struct DateStamp ds;
   ULONG amigaSecs;
   struct ClockData cd;

   DateStamp(&ds);
   amigaSecs = DateStampToAmigaSeconds(&ds);

   if(UtilityBase && buflen >= 24)
   {
      Amiga2Date(amigaSecs, &cd);
      if(cd.month >= 1 && cd.month <= 12 && cd.mday >= 1 && cd.mday <= 31)
      {
         sprintf(buf, "%s %2lu %02lu:%02lu:%02lu",
            mon_ab[cd.month - 1],
            (unsigned long)cd.mday,
            (unsigned long)cd.hour,
            (unsigned long)cd.min,
            (unsigned long)cd.sec);
      }
      else
      {
         sprintf(buf, "ds=%lu", (unsigned long)ds.ds_Days);
      }
   }
   else
   {
      sprintf(buf, "ds=%lu", (unsigned long)ds.ds_Days);
   }
}

/* Append up to n characters; always NUL-terminates within dstmax. */
static long log_append_n(char *dst, long dstmax, long pos, const char *s, long n)
{
   long i;

   if(pos < 0)
      pos = 0;
   if(dstmax <= 0)
      return 0;
   if(pos >= dstmax - 1)
   {
      dst[dstmax - 1] = '\0';
      return dstmax - 1;
   }
   if(s == NULL)
      s = "(null)";
   if(n < 0)
   {
      n = 0;
      while(s[n] != '\0')
         n++;
   }
   for(i = 0; i < n && pos + 1 < dstmax; i++)
   {
      dst[pos] = s[i];
      pos++;
   }
   dst[pos] = '\0';
   return pos;
}

static long log_append(char *dst, long dstmax, long pos, const char *s)
{
   return log_append_n(dst, dstmax, pos, s, -1);
}

/* Clip a potentially huge string (data: URLs) into dst. */
static long log_append_clip(char *dst, long dstmax, long pos, const char *s)
{
   long len;
   long room;
   long keep;
   char tail[32];

   if(s == NULL)
      return log_append(dst, dstmax, pos, "(null)");
   len = 0;
   while(s[len] != '\0')
      len++;
   room = dstmax - 1 - pos;
   if(room <= 0)
      return pos;
   if(len <= room)
      return log_append_n(dst, dstmax, pos, s, len);
   /* Leave room for "...[N]" so the overflow is obvious in the log. */
   sprintf(tail, "...[%ld]", len);
   keep = room - (long)strlen(tail);
   if(keep < 16)
      keep = 16;
   if(keep > room)
      keep = room;
   pos = log_append_n(dst, dstmax, pos, s, keep);
   return log_append(dst, dstmax, pos, tail);
}

/*
 * Bounded formatter for the printf-like patterns AWebLog callers use.
 * Unsupported conversions are skipped so a bad fmt cannot smash the stack.
 */
static void log_vformat(char *dst, long dstmax, const char *fmt, va_list ap)
{
   long pos;
   const char *p;
   char tmp[64];

   pos = 0;
   if(dstmax <= 0)
      return;
   dst[0] = '\0';
   if(fmt == NULL)
      return;

   for(p = fmt; *p != '\0' && pos < dstmax - 1; p++)
   {
      if(*p != '%')
      {
         tmp[0] = *p;
         tmp[1] = '\0';
         pos = log_append(dst, dstmax, pos, tmp);
         continue;
      }
      p++;
      if(*p == '%')
      {
         pos = log_append(dst, dstmax, pos, "%");
         continue;
      }
      if(*p == 's')
      {
         pos = log_append_clip(dst, dstmax, pos, va_arg(ap, char *));
         continue;
      }
      if(*p == 'c')
      {
         tmp[0] = (char)va_arg(ap, int);
         tmp[1] = '\0';
         pos = log_append(dst, dstmax, pos, tmp);
         continue;
      }
      if(*p == 'p')
      {
         sprintf(tmp, "%08lx", (unsigned long)va_arg(ap, void *));
         pos = log_append(dst, dstmax, pos, tmp);
         continue;
      }
      /* Flags / width / length then conversion (ld, lu, lx, lX, 08lX, d, …). */
      {
         char conv[16];
         int ci;
         const char *start;

         start = p;
         ci = 0;
         conv[ci++] = '%';
         while(*p != '\0' && ci < (int)sizeof(conv) - 2)
         {
            conv[ci++] = *p;
            if(*p == 'd' || *p == 'i' || *p == 'u' || *p == 'x' ||
               *p == 'X' || *p == 'o')
            {
               p++;
               break;
            }
            p++;
         }
         conv[ci] = '\0';
         if(strchr(conv, 'l') != NULL)
         {
            if(strchr(conv, 'u') != NULL || strchr(conv, 'x') != NULL ||
               strchr(conv, 'X') != NULL || strchr(conv, 'o') != NULL)
               sprintf(tmp, conv, va_arg(ap, unsigned long));
            else
               sprintf(tmp, conv, va_arg(ap, long));
         }
         else if(strchr(conv, 'u') != NULL || strchr(conv, 'x') != NULL ||
                 strchr(conv, 'X') != NULL || strchr(conv, 'o') != NULL)
            sprintf(tmp, conv, va_arg(ap, unsigned int));
         else if(strchr(conv, 'd') != NULL || strchr(conv, 'i') != NULL)
            sprintf(tmp, conv, va_arg(ap, int));
         else
         {
            /* Unknown — emit literally and do not consume ap. */
            pos = log_append_n(dst, dstmax, pos, start - 1,
               (long)(p - (start - 1)));
            p--;
            continue;
         }
         pos = log_append(dst, dstmax, pos, tmp);
         p--;
      }
   }
}

void InitAwebLog(void)
{
   if(debug_log_sema_initialized)
      return;
   InitSemaphore(&debug_log_sema);
   debug_log_sema_initialized = TRUE;
}

void FreeAwebLog(void)
{
   /* Hot path has no ring allocations yet; semaphore stays process-local. */
}

void AwebLogFlush(void)
{
   /* No ring to drain — lines already went to Output() under the semaphore. */
}

void AwebDiagSyncTasks(void)
{
}

struct AwebDiag *AwebDiagPtr(void)
{
   return NULL;
}

void AwebDiagSetTaskPort(struct MsgPort *port)
{
   (void)port;
}

void AwebDiagSetTaskSlot(ULONG i, struct Task *task, const char *name,
   ULONG stacksize, ULONG state)
{
   (void)i;
   (void)task;
   (void)name;
   (void)stacksize;
   (void)state;
}

void AwebDiagSetNTasks(ULONG n)
{
   (void)n;
}

void AwebLogV(const char *facility, const char *fmt, va_list ap)
{
   char ts[48];
   char msg[AWEBLOG_MSG_MAX];
   char head[AWEBLOG_HEAD_MAX];
   ULONG tid;
   struct Task *task;
   BPTR out;
   int tries;
   long hl;
   long ml;

   if(!httpdebug)
      return;
   if(!debug_log_sema_initialized)
      return;
   if(!fmt)
      return;

   tries = 0;
   while(!AttemptSemaphore(&debug_log_sema))
   {
      tries++;
      if(tries >= 200)
         return;
      Delay(1);
   }

   FormatTimestamp(ts, (long)sizeof(ts));
   task = FindTask(NULL);
   tid = (ULONG)task;

   log_vformat(msg, (long)sizeof(msg), fmt, ap);
   ml = (long)strlen(msg);

   while(ml > 0 && (msg[ml - 1] == '\n' || msg[ml - 1] == '\r'))
   {
      ml--;
      msg[ml] = '\0';
   }

   sprintf(head, "%s aweb[0x%08lX] %s: ",
      ts, tid, facility ? facility : "aweb");

   out = Output();
   hl = (long)strlen(head);
   Write(out, head, hl);
   Write(out, msg, ml);
   Write(out, "\n", 1);
   Flush(out);

   ReleaseSemaphore(&debug_log_sema);
}

void AwebLog(const char *facility, const char *fmt, ...)
{
   va_list ap;

   va_start(ap, fmt);
   AwebLogV(facility, fmt, ap);
   va_end(ap);
}

void AwebLogRaw(const void *buf, long len)
{
   BPTR out;
   int tries;

   if(!httpdebug)
      return;
   if(!debug_log_sema_initialized)
      return;
   if(!buf || len <= 0)
      return;

   tries = 0;
   while(!AttemptSemaphore(&debug_log_sema))
   {
      tries++;
      if(tries >= 200)
         return;
      Delay(1);
   }

   out = Output();
   Write(out, buf, len);
   Flush(out);
   ReleaseSemaphore(&debug_log_sema);
}
