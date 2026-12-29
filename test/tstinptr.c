/* ------------------------------------------------------------------ */
/*  tstinptr.c - nothing points into IRXINIT after INITENVB           */
/*                                                                    */
/*  GitHub #256.  IKJEFTRX (the TSO integration) DELETEs IRXINIT as   */
/*  soon as INITENVB has returned, so an address inside IRXINIT that  */
/*  stays behind in the environment is a wild pointer.  The test      */
/*    - takes the storage IRXINIT occupies from its CDE;              */
/*    - lets IRXINIT build an environment and searches every block    */
/*      that belongs to it, and the whole IRXANCHR table, for a word  */
/*      that is an address in that storage;                           */
/*    - DELETEs IRXINIT until it is gone, runs an exec in the         */
/*      environment and terminates it.                                */
/*  In batch the environment is the one of IRXPARMS, under TSO the    */
/*  one of IRXTSPRM, which is what the TMP gets.                      */
/*                                                                    */
/*  IRXINIT, IRXEXEC and IRXTERM are the load modules.  MVS only.     */
/*                                                                    */
/*  (c) 2026 mvslovers - REKX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <ibm/mvs/ihacde.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "irx.h"
#include "irxanchr.h"
#include "irxmod.h"
#include "irxsvc.h"
#include "irxwkblk.h"

struct envblock **ectenvbk_slot(void);
void *anch_walk(void);

static int tests_run = 0;
static int tests_failed = 0;

#define CHECK(cond, msg)                 \
    do                                   \
    {                                    \
        tests_run++;                     \
        if (cond)                        \
        {                                \
            printf("  PASS: %s\n", msg); \
        }                                \
        else                             \
        {                                \
            tests_failed++;              \
            printf("  FAIL: %s\n", msg); \
        }                                \
        fflush(stdout);                  \
    } while (0)

enum
{
    PSATOLD = 0x21C,
    TCBJPQ = 0x2C,   /* last CDE of the job pack queue */
    TCBJSTCB = 0x7C, /* job step TCB */
    ADDR_MASK = 0x00FFFFFF,
    ECT_SIZE = 0x40,
    MAX_DELETES = 100
};

/* The storage of a module. */
struct extent
{
    uint32_t start;
    uint32_t length;
};

static uint32_t word_at(uint32_t address)
{
    return *(const volatile uint32_t *)(unsigned long)address;
}

/* The major CDE of a module in the job pack area, NULL when the module
 * is not there. */
static const CDE *find_cde(const char *name8)
{
    uint32_t tcb = word_at(PSATOLD);
    uint32_t next = word_at((word_at(tcb + TCBJSTCB) & ADDR_MASK) + TCBJPQ);

    while ((next & ADDR_MASK) != 0)
    {
        const CDE *cde = (const CDE *)(unsigned long)(next & ADDR_MASK);

        if (memcmp(cde->CDNAME, name8, sizeof(cde->CDNAME)) == 0 &&
            (cde->CDATTR & CDMIN) == 0)
        {
            return cde;
        }
        next = (uint32_t)(unsigned long)cde->CDCHAIN;
    }
    return NULL;
}

static int in_extent(const struct extent *x, uint32_t word)
{
    uint32_t address = word & ADDR_MASK;

    return address >= x->start && address < x->start + x->length;
}

/* Every fullword of a block that is an address in x, whatever its first
 * byte holds.  Returns their number. */
static int scan(const char *what, const void *block, unsigned size,
                const struct extent *x)
{
    const uint32_t *word = block;
    int hits = 0;

    if (block == NULL)
    {
        return 0;
    }
    for (unsigned i = 0; i < size / sizeof(*word); i++)
    {
        if (in_extent(x, word[i]))
        {
            printf("    %s+%03X -> %08X (IRXINIT+%05X)\n", what,
                   i * (unsigned)sizeof(*word), (unsigned)word[i],
                   (unsigned)((word[i] & ADDR_MASK) - x->start));
            hits++;
        }
    }
    return hits;
}

/* The search itself: it must find an address that is there. */
static void test_scan(const struct extent *x)
{
    uint32_t block[4];

    memset(block, 0, sizeof(block));
    CHECK(scan("control", block, sizeof(block), x) == 0,
          "the search finds nothing in an empty block");
    block[1] = x->start;
    block[2] = (x->start + x->length - 1U) | 0x80000000U;
    block[3] = x->start + x->length;
    CHECK(scan("control", block, sizeof(block), x) == 2,
          "the search finds the first and the last byte, not the one behind");
}

static void test_blocks(const struct envblock *env, const struct extent *x)
{
    const struct parmblock *pb = env->envblock_parmblock;
    const struct subcomtb_header *sub =
        pb != NULL ? pb->parmblock_subcomtb : NULL;
    const struct irxexte *exte = env->envblock_irxexte;
    const struct irx_wkblk_int *wk = env->envblock_workblok_ext;
    const void *const *slot = (const void *const *)exte;
    irxanchr_header_t *hdr = NULL;

    CHECK(pb != NULL, "the environment has a PARMBLOCK");
    CHECK(sub != NULL, "the environment has a SUBCOMTB");
    CHECK(exte != NULL, "the environment has an IRXEXTE");
    CHECK(wk != NULL, "the environment has a work block");
    if (pb == NULL || sub == NULL || exte == NULL || wk == NULL)
    {
        return;
    }
    CHECK(pb->parmblock_modnamet != NULL, "PARMBLOCK has a MODNAMET");
    CHECK(sub->subcomtb_first != NULL, "SUBCOMTB has entries");
    if (pb->parmblock_modnamet == NULL || sub->subcomtb_first == NULL)
    {
        return;
    }

    printf("RESULT environment: %s\n",
           pb->tsofl ? "TSO (IRXTSPRM)" : "batch (IRXPARMS)");
    for (int i = 1; i <= exte->irxexte_entry_count; i++)
    {
        if (slot[i] != NULL)
        {
            printf("RESULT IRXEXTE+%02X = %08X\n",
                   i * (unsigned)sizeof(slot[0]),
                   (unsigned)(unsigned long)slot[i]);
        }
    }
    CHECK(exte->irxexte_entry_count == IRXEXTE_ENTRY_COUNT &&
              scan("IRXEXTE", exte, sizeof(*exte), x) == 0,
          "no IRXEXTE slot points into IRXINIT");
    CHECK(scan("ENVBLOCK", env, sizeof(*env), x) == 0,
          "ENVBLOCK does not point into IRXINIT");
    CHECK(scan("PARMBLOCK", pb, sizeof(*pb), x) == 0,
          "PARMBLOCK does not point into IRXINIT");
    CHECK(scan("MODNAMET", pb->parmblock_modnamet, sizeof(struct modnamet),
               x) == 0,
          "MODNAMET does not point into IRXINIT");
    CHECK(scan("SUBCOMTB", sub, sizeof(*sub), x) == 0 &&
              scan("SUBCOMTB entry", sub->subcomtb_first,
                   (unsigned)sub->subcomtb_total *
                       sizeof(struct subcomtb_entry),
                   x) == 0,
          "SUBCOMTB and its entries do not point into IRXINIT");
    CHECK(wk->wkbi_length == (int)sizeof(*wk) &&
              scan("work block", wk, sizeof(*wk), x) == 0,
          "the work block does not point into IRXINIT");

    CHECK(irx_anchor_get_handle(&hdr) == IRX_ANCHOR_RC_OK,
          "IRXANCHR is there");
    if (hdr != NULL)
    {
        CHECK(scan("IRXANCHR", hdr, sizeof(irxanchr_table_t), x) == 0,
              "IRXANCHR does not point into IRXINIT");
        irx_anchor_release_handle();
    }
    if (ectenvbk_slot() != NULL)
    {
        CHECK(scan("ECT", anch_walk(), ECT_SIZE, x) == 0,
              "the ECT does not point into IRXINIT");
    }
}

/* IRXINIT gone: the environment still runs an exec and ends.  The same
 * exec runs before, so a failure afterwards is due to the DELETE. */
static void test_without(struct irxmod *mods, struct envblock *env)
{
    static const char *const lines[] = {
        "/* REXX */",
        "x = 0",
        "do i = 1 to 10; x = x + i; end",
        "say 'RESULT exec ran:' x userid()",
        "exit 0",
        NULL};
    static struct irxmod_exec_source src;
    int n = 0;

    irxmod_source(&src, lines);
    CHECK(irxmod_exec(mods, env, &src.blk) == 0,
          "IRXEXEC runs an exec while IRXINIT is there");

    while (n < MAX_DELETES && irx_svc_delete("IRXINIT") == 0)
    {
        n++;
    }
    mods->init = NULL;
    printf("RESULT %d DELETE(s) of IRXINIT\n", n);
    CHECK(n > 0 && find_cde("IRXINIT ") == NULL,
          "IRXINIT is no longer in the job pack area");

    CHECK(irxmod_exec(mods, env, &src.blk) == 0,
          "IRXEXEC runs an exec without IRXINIT");
    CHECK(irxmod_term(mods, env) == 0,
          "IRXTERM ends the environment without IRXINIT");
}

int main(void)
{
    static struct irxmod mods;
    struct envblock *env = NULL;
    struct extent x = {0, 0};
    const CDE *cde;
    int reason = 0;

    printf("=== TSTINPTR: nothing points into IRXINIT (#256) ===\n");

    CHECK(irxmod_load(&mods), "IRXINIT, IRXEXEC and IRXTERM are LOADed");
    cde = find_cde("IRXINIT ");
    CHECK(cde != NULL, "IRXINIT has a CDE in the job pack area");
    if (cde != NULL && (cde->CDXLMJP & ADDR_MASK) != 0)
    {
        const XTLST *xl =
            (const XTLST *)(unsigned long)(cde->CDXLMJP & ADDR_MASK);

        x.start = xl->xtlmsbaa & ADDR_MASK;
        x.length = xl->xtlmsbla & ADDR_MASK;
        printf("RESULT IRXINIT at %06X, length %05X\n", (unsigned)x.start,
               (unsigned)x.length);
    }
    CHECK(x.length != 0 &&
              in_extent(&x, (uint32_t)(unsigned long)mods.init) &&
              memcmp((const void *)(unsigned long)x.start, "\0\0\0\0", 4) != 0,
          "the extent holds the entry point");
    if (tests_failed == 0)
    {
        test_scan(&x);
        CHECK(irxmod_new(&mods, &env, &reason) == 0 && env != NULL,
              "INITENVB");
    }
    if (env != NULL)
    {
        test_blocks(env, &x);
        test_without(&mods, env);
    }

    printf("=== %d checks, %d failed ===\n", tests_run, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}
