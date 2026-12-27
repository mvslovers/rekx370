/* ------------------------------------------------------------------ */
/*  irxsvc.h — MVS system services without libc370 (#298)             */
/*                                                                    */
/*  LOAD and DELETE by inline assembler.  libc370's __load() reports  */
/*  with wtof()/wtodumpf() and searches with BLDL first; both pull    */
/*  code into every module that loads, and BLDL does not see modules  */
/*  that are only in the LPA.                                         */
/*                                                                    */
/*  name: NUL-terminated, 1-8 characters, already upper case (all     */
/*  callers pass literals or MODNAMET slots).  MVS only.              */
/*                                                                    */
/*  irx_svc_cas() is the S/370 compare and swap (#217), on MVS and    */
/*  on the host; irx_svc_cds() is its doubleword form.                */
/*                                                                    */
/*  irx_svc_enq(), irx_svc_enq_test() and irx_svc_deq() hold, ask     */
/*  about and give up an exclusive ENQ with SCOPE=STEP, the sign of   */
/*  life of an environment's task (#341): the system takes it away    */
/*  when the task ends, normally or not.  None of them waits.  On     */
/*  the host they are simulated.                                      */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#ifndef IRXSVC_H
#define IRXSVC_H

#include <stdint.h>

/* Compare and swap: store new_value in *mem only if *mem still holds
 * *expect, in one instruction (CS).  Semantics of libc370's __cas(),
 * which IRXINIT and IRXTERM do not link (#298).
 * Returns 0 = swapped, 1 = not swapped and *expect now holds the value
 * found in *mem, -1 = mem or expect is NULL. */
int irx_svc_cas(uint32_t *mem, uint32_t *expect,
                uint32_t new_value) asm("IRXSVCS");

/* Compare double and swap: store new_value in the two words at mem only
 * if they still hold expect (CDS).  mem is on a doubleword boundary.
 * Returns 0 = swapped, 1 = not swapped. */
int irx_svc_cds(uint32_t mem[2], const uint32_t expect[2],
                const uint32_t new_value[2]) asm("IRXSVCD");

/* The names are QNAME 'IRXANCHR' and the 8 bytes of rname. */
enum
{
    IRX_SVC_ENQ_OK = 0,    /* test: nobody holds it; enq: now held  */
    IRX_SVC_ENQ_OTHER = 4, /* another task holds it                 */
    IRX_SVC_ENQ_MINE = 8   /* this task holds it                    */
};

/* ENQ RET=USE: hold rname if nobody else does. */
int irx_svc_enq(const uint32_t rname[2]) asm("IRXSVEQ");

/* ENQ RET=TEST: who holds rname. */
int irx_svc_enq_test(const uint32_t rname[2]) asm("IRXSVET");

/* DEQ RET=HAVE: no effect unless this task holds rname. */
void irx_svc_deq(const uint32_t rname[2]) asm("IRXSVDQ");

#ifndef __MVS__
/* Host simulation: which task is calling (default 1), and the end of a
 * task, which releases what it holds. */
void _irxsvc_host_set_task(uint32_t task);
void _irxsvc_host_end_task(uint32_t task);
/* Call probe before every irx_svc_enq(), NULL to stop: what another
 * task would see at that moment. */
void _irxsvc_host_on_enq(void (*probe)(const uint32_t rname[2]));
#endif

#ifdef __MVS__
/* LOAD EP=name: entry point address, or NULL if the module cannot be
 * loaded (no abend: ERRET). */
void *irx_svc_load(const char *name) asm("IRXSVLD");

/* DELETE EP=name: MVS return code (0 = deleted). */
int irx_svc_delete(const char *name) asm("IRXSVDL");
#endif

#endif /* IRXSVC_H */
