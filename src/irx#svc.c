/* ------------------------------------------------------------------ */
/*  irx#svc.c — LOAD, DELETE, ENQ, DEQ, CS, CDS (#298, #217, #341)   */
/*                                                                    */
/*  Replaces libc370's __load()/__delete().  LOAD uses EPLOC with     */
/*  ERRET, so a missing module returns NULL instead of abending 806,  */
/*  and the search is the system's own (job pack, LPA, task library,  */
/*  link list); libc370 searched with BLDL first, which misses a      */
/*  module that is only in the LPA.                                   */
/*                                                                    */
/*  The labels in the LOAD below are file-scope in the assembler      */
/*  output, so this file holds exactly one LOAD.                      */
/*                                                                    */
/*  The compare and swaps need no label: they branch relative to the  */
/*  location counter.                                                 */
/*                                                                    */
/*  ENQ and DEQ use the execute form on a parameter list in the       */
/*  caller's stack frame.  It only sets the option bits, so the list  */
/*  is built with the end-of-list bit first.  With RET= the SVC       */
/*  returns 0 in R15, or else the list address with the return code   */
/*  of the (one) resource in its fourth byte.                         */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include "irxsvc.h"

/* The major name of the ENQs. */
static const char SVC_QNAME[8] = {'I', 'R', 'X', 'A', 'N', 'C', 'H', 'R'};

#ifdef __MVS__

enum
{
    SVC_NAME_LEN = 8
};

/* CL8, blank padded. */
static void svc_name8(char out[SVC_NAME_LEN], const char *name)
{
    int i = 0;
    for (; i < SVC_NAME_LEN && name[i] != '\0'; i++)
    {
        out[i] = name[i];
    }
    for (; i < SVC_NAME_LEN; i++)
    {
        out[i] = ' ';
    }
}

void *irx_svc_load(const char *name)
{
    char name8[SVC_NAME_LEN];
    void *epa;

    if (name == 0 || name[0] == '\0')
    {
        return 0;
    }
    svc_name8(name8, name);
    __asm__ volatile("LOAD  EPLOC=(%1),ERRET=IRXSVLDE\n\t"
                     "LR\t%0,0\n\t"
                     "B\tIRXSVLDX\n"
                     "IRXSVLDE DS\t0H\n\t"
                     "SLR\t%0,%0\n"
                     "IRXSVLDX DS\t0H"
                     : "=r"(epa)
                     : "r"(name8)
                     : "0", "1", "14", "15", "memory");
    return epa;
}

int irx_svc_delete(const char *name)
{
    char name8[SVC_NAME_LEN];
    int rc;

    if (name == 0 || name[0] == '\0')
    {
        return 4;
    }
    svc_name8(name8, name);
    __asm__ volatile("DELETE EPLOC=(%1)\n\t"
                     "LR\t%0,15"
                     : "=r"(rc)
                     : "r"(name8)
                     : "0", "1", "14", "15", "memory");
    return rc;
}

int irx_svc_cas(uint32_t *mem, uint32_t *expect, uint32_t new_value)
{
    if (mem == 0 || expect == 0)
    {
        return -1;
    }

    uint32_t old = *expect;
    int rc;

    /* CS leaves the value found in its first register when the
     * comparison fails.  BE skips the LA that marks the failure. */
    __asm__ volatile("SLR\t%0,%0\n\t"
                     "CS\t%1,%3,0(%2)\n\t"
                     "BE\t*+8\n\t"
                     "LA\t%0,1"
                     : "=&d"(rc), "+d"(old)
                     : "a"(mem), "d"(new_value)
                     : "cc", "memory");

    if (rc != 0)
    {
        *expect = old;
    }
    return rc;
}

int irx_svc_cds(uint32_t mem[2], const uint32_t expect[2],
                const uint32_t new_value[2])
{
    int rc;

    __asm__ volatile("LM\t2,3,0(%2)\n\t"
                     "LM\t4,5,0(%3)\n\t"
                     "SLR\t%0,%0\n\t"
                     "CDS\t2,4,0(%1)\n\t"
                     "BE\t*+8\n\t"
                     "LA\t%0,1"
                     : "=&d"(rc)
                     : "a"(mem), "a"(expect), "a"(new_value)
                     : "2", "3", "4", "5", "cc", "memory");
    return rc;
}

/* The ENQ/DEQ parameter list for one resource. */
struct svc_enq_list
{
    unsigned char flags; /* X'C0': last element */
    unsigned char rname_len;
    unsigned char options;
    unsigned char rc;
    const char *qname;
    const uint32_t *rname;
};

enum
{
    SVC_ENQ_LAST = 0xC0,
    SVC_RNAME_LEN = 8
};

static void svc_enq_list(struct svc_enq_list *list)
{
    list->flags = SVC_ENQ_LAST;
    list->rname_len = SVC_RNAME_LEN;
    list->options = 0;
    list->rc = 0;
    list->qname = 0;
    list->rname = 0;
}

int irx_svc_enq(const uint32_t rname[2])
{
    struct svc_enq_list list;
    int r15;

    svc_enq_list(&list);
    __asm__ volatile("ENQ   ((%1),(%2),E,8,STEP),RET=USE,MF=(E,(%3))\n\t"
                     "LR\t%0,15"
                     : "=r"(r15)
                     : "r"(SVC_QNAME), "r"(rname), "r"(&list)
                     : "0", "1", "14", "15", "memory");
    return r15 == 0 ? IRX_SVC_ENQ_OK : list.rc;
}

int irx_svc_enq_test(const uint32_t rname[2])
{
    struct svc_enq_list list;
    int r15;

    svc_enq_list(&list);
    __asm__ volatile("ENQ   ((%1),(%2),E,8,STEP),RET=TEST,MF=(E,(%3))\n\t"
                     "LR\t%0,15"
                     : "=r"(r15)
                     : "r"(SVC_QNAME), "r"(rname), "r"(&list)
                     : "0", "1", "14", "15", "memory");
    return r15 == 0 ? IRX_SVC_ENQ_OK : list.rc;
}

void irx_svc_deq(const uint32_t rname[2])
{
    struct svc_enq_list list;

    svc_enq_list(&list);
    __asm__ volatile("DEQ   ((%0),(%1),8,STEP),RET=HAVE,MF=(E,(%2))"
                     :
                     : "r"(SVC_QNAME), "r"(rname), "r"(&list)
                     : "0", "1", "14", "15", "memory");
}

#else

#include <string.h>

/* The host has no LOAD.  The compare and swaps are the compiler's, and
 * ENQ and DEQ are a table of who holds which name. */

int irx_svc_cds(uint32_t mem[2], const uint32_t expect[2],
                const uint32_t new_value[2])
{
    uint64_t old;
    uint64_t next;

    memcpy(&old, expect, sizeof(old));
    memcpy(&next, new_value, sizeof(next));
    return __sync_bool_compare_and_swap((uint64_t *)(void *)mem, old, next)
               ? 0
               : 1;
}

enum
{
    HOST_ENQ_MAX = 256
};

static struct
{
    uint32_t rname[2];
    uint32_t task; /* 0 = unused */
} host_enq[HOST_ENQ_MAX];

static uint32_t host_task = 1;
static void (*host_enq_probe)(const uint32_t rname[2]);

void _irxsvc_host_on_enq(void (*probe)(const uint32_t rname[2]))
{
    host_enq_probe = probe;
}

void _irxsvc_host_set_task(uint32_t task)
{
    host_task = task;
}

void _irxsvc_host_end_task(uint32_t task)
{
    for (int i = 0; i < HOST_ENQ_MAX; i++)
    {
        if (host_enq[i].task == task)
        {
            host_enq[i].task = 0;
        }
    }
}

/* The entry of a held name, NULL when nobody holds it. */
static uint32_t *host_holder(const uint32_t rname[2])
{
    for (int i = 0; i < HOST_ENQ_MAX; i++)
    {
        if (host_enq[i].task != 0 && host_enq[i].rname[0] == rname[0] &&
            host_enq[i].rname[1] == rname[1])
        {
            return &host_enq[i].task;
        }
    }
    return 0;
}

int irx_svc_enq_test(const uint32_t rname[2])
{
    const uint32_t *task = host_holder(rname);

    if (task == 0)
    {
        return IRX_SVC_ENQ_OK;
    }
    return *task == host_task ? IRX_SVC_ENQ_MINE : IRX_SVC_ENQ_OTHER;
}

int irx_svc_enq(const uint32_t rname[2])
{
    int rc;

    if (host_enq_probe != 0)
    {
        host_enq_probe(rname);
    }
    rc = irx_svc_enq_test(rname);
    if (rc != IRX_SVC_ENQ_OK)
    {
        return rc;
    }
    for (int i = 0; i < HOST_ENQ_MAX; i++)
    {
        if (host_enq[i].task == 0)
        {
            host_enq[i].rname[0] = rname[0];
            host_enq[i].rname[1] = rname[1];
            host_enq[i].task = host_task;
            return IRX_SVC_ENQ_OK;
        }
    }
    return IRX_SVC_ENQ_OTHER; /* simulation full */
}

void irx_svc_deq(const uint32_t rname[2])
{
    uint32_t *task = host_holder(rname);

    if (task != 0 && *task == host_task)
    {
        *task = 0;
    }
}

int irx_svc_cas(uint32_t *mem, uint32_t *expect, uint32_t new_value)
{
    if (mem == 0 || expect == 0)
    {
        return -1;
    }

    uint32_t old = __sync_val_compare_and_swap(mem, *expect, new_value);
    if (old == *expect)
    {
        return 0;
    }
    *expect = old;
    return 1;
}

#endif
