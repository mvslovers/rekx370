/* ------------------------------------------------------------------ */
/*  irxmod.h - drive the production IRXINIT / IRXEXEC / IRXTERM       */
/*                                                                    */
/*  For the MVS tests that must run the load modules an application   */
/*  runs, not a copy of the C core linked into the test.  The modules */
/*  are LOADed once from STEPLIB and called through their own         */
/*  register and VLIST interfaces (test/trxcall.asm, trxldc.asm).     */
/*  MVS only.                                                         */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#ifndef IRXMOD_H
#define IRXMOD_H

#include <mvs/link.h>
#include <string.h>

#include "irx.h"

extern int trx_call(void *ep, void *env) asm("TRXCALL");
extern int trx_callv(void *ep, void *vlist) asm("TRXCALLV");

/* Entry points; filled once by irxmod_load(). */
struct irxmod
{
    void *init;
    void *exec;
    void *term;
};

static __attribute__((unused)) int irxmod_load(struct irxmod *m)
{
    unsigned int size = 0;
    char ac = 0;

    m->init = __load(NULL, "IRXINIT", &size, &ac);
    m->exec = __load(NULL, "IRXEXEC", &size, &ac);
    m->term = __load(NULL, "IRXTERM", &size, &ac);
    return m->init != NULL && m->exec != NULL && m->term != NULL;
}

/* IRXINIT with any function code.  *envp is the output (INITENVB,
 * FINDENVB) or the input (CHEKENVB); parmblock may be NULL. */
static __attribute__((unused)) int irxmod_init_pb(const struct irxmod *m, const char *fcode,
                                                  struct parmblock *parmblock,
                                                  struct envblock **envp, int *reason)
{
    void *parmmod = NULL;
    void *userfield = NULL;
    void *reserved = NULL;
    unsigned vlist[7];

    *reason = 0;
    vlist[0] = (unsigned)(unsigned long)fcode;
    vlist[1] = (unsigned)(unsigned long)&parmmod;
    vlist[2] = (unsigned)(unsigned long)&parmblock;
    vlist[3] = (unsigned)(unsigned long)&userfield;
    vlist[4] = (unsigned)(unsigned long)&reserved;
    vlist[5] = (unsigned)(unsigned long)envp;
    vlist[6] = (unsigned)(unsigned long)reason | 0x80000000U;
    return trx_callv(m->init, vlist);
}

static __attribute__((unused)) int irxmod_init_call(const struct irxmod *m, const char *fcode,
                                                    struct envblock **envp, int *reason)
{
    return irxmod_init_pb(m, fcode, NULL, envp, reason);
}

static __attribute__((unused)) int irxmod_new(const struct irxmod *m, struct envblock **envp,
                                              int *reason)
{
    *envp = NULL;
    return irxmod_init_call(m, "INITENVB", envp, reason);
}

static __attribute__((unused)) int irxmod_term(const struct irxmod *m, struct envblock *env)
{
    return trx_call(m->term, env);
}

/* IRXEXEC with an in-storage exec; returns R15. */
static __attribute__((unused)) int irxmod_exec(const struct irxmod *m, struct envblock *env,
                                               struct instblk *ib)
{
    void *execblk = NULL;
    void *argtable = NULL;
    int flags = 0x40000000; /* subroutine */
    void *instblk = ib;
    void *reserved = NULL;
    void *evalblk = NULL;
    void *workarea = NULL;
    void *userfield = NULL;
    void *envblk = env;
    int rexx_rc = 0;
    unsigned vlist[10];

    vlist[0] = (unsigned)(unsigned long)&execblk;
    vlist[1] = (unsigned)(unsigned long)&argtable;
    vlist[2] = (unsigned)(unsigned long)&flags;
    vlist[3] = (unsigned)(unsigned long)&instblk;
    vlist[4] = (unsigned)(unsigned long)&reserved;
    vlist[5] = (unsigned)(unsigned long)&evalblk;
    vlist[6] = (unsigned)(unsigned long)&workarea;
    vlist[7] = (unsigned)(unsigned long)&userfield;
    vlist[8] = (unsigned)(unsigned long)&envblk;
    vlist[9] = (unsigned)(unsigned long)&rexx_rc | 0x80000000U;
    return trx_callv(m->exec, vlist);
}

#define IRXMOD_MAX_LINES 16

struct irxmod_exec_source
{
    struct instblk blk;
    struct instblk_entry line[IRXMOD_MAX_LINES];
};

/* lines ends with NULL and holds at most IRXMOD_MAX_LINES lines. */
static __attribute__((unused)) void irxmod_source(struct irxmod_exec_source *s,
                                                  const char *const *lines)
{
    int n = 0;

    memset(s, 0, sizeof(*s));
    while (lines[n] != NULL && n < IRXMOD_MAX_LINES)
    {
        s->line[n].instblk_stmt_ = (void *)lines[n];
        s->line[n].instblk_stmtlen = (int)strlen(lines[n]);
        n++;
    }
    memcpy(s->blk.instblk_acronym, "IRXINSTB", 8);
    s->blk.instblk_hdrlen = 128;
    s->blk.instblk_address = s->line;
    s->blk.instblk_usedlen = n * (int)sizeof(s->line[0]);
    memset(s->blk.instblk_member, ' ', 8);
    memset(s->blk.instblk_ddname, ' ', 8);
    memset(s->blk.instblk_subcom, ' ', 8);
}

#endif /* IRXMOD_H */
