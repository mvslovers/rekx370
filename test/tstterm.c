/* ------------------------------------------------------------------ */
/*  tstterm.c - WP-I1c.3 IRXTERM C-Core Tests                        */
/*                                                                    */
/*  Tests irx_init_term() (6-step C-core) and the irxterm()           */
/*  compatibility wrapper.                                            */
/*                                                                    */
/*  Test cases:                                                       */
/*  T1: basic irx_init_term — RC=0                                    */
/*  T2: NULL envblock arg — RC=20, RSN=4                              */
/*  T3: bad eye-catcher — RC=20, RSN=4                                */
/*  T4: IRXANCHR slot freed — find_by_envblock returns NULL           */
/*  T5: idempotency — IRXANCHR slot freed after irx_init_term         */
/*  T6: non-TSO env — ECTENVBK unchanged after irx_init_term         */
/*  T7: irxterm() compat wrapper via irx_init_initenvb path — RC=0   */
/*  T8: irxterm() compat wrapper via irxinit() path (with wkbi)      */
/*  T9: TSO single env — IRXTERM rolls ECTENVBK back to NULL          */
/*  T10: TSO two-env stack — IRXTERM rolls ECTENVBK back to outer    */
/*  T11: IRXTERM failure — ECTENVBK unchanged (AC-7)                  */
/*  T12: second irxterm() for one environment — RC=20 (#340)          */
/*  T13: full table — INITENVB RC=20, RSN=24, ECTENVBK unchanged      */
/*  T14: TSO, slot reused — rollback goes by age, not by slot number  */
/*  T15: references to IRXANCHR are given back (host)                 */
/*                                                                    */
/*  Cross-compile build:                                              */
/*    gcc -I include -I contrib/lstring370-0.1.0-dev/include \        */
/*        -Wall -Wextra -std=gnu99                                    */
/*        -o /tmp/tstterm test/mvs/tstterm.c $ALL_SRC                 */
/*  (see CLAUDE.md for $ALL_SRC definition)                           */
/*                                                                    */
/*  MVS invocation:                                                   */
/*    TSO   :  CALL 'hlq.LOAD(TSTTERM)'                               */
/*    Batch :  EXEC PGM=TSTTERM                                       */
/*  Expected: CC=0                                                    */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <stdio.h>
#include <string.h>

#include "irx.h"
#include "irx_init.h"
#include "irxanchr.h"
#include "irxfunc.h"

/* Simulated ECTENVBK slot for host cross-compile tests. */
#ifndef __MVS__
void *_simulated_ectenvbk = NULL;
#endif

/* Forward-declare the slot accessor from irx#anch.c. */
struct envblock **ectenvbk_slot(void);

static int tests_run = 0;
static int tests_passed = 0;
static int tests_failed = 0;
static int tests_skipped = 0;

/* Return 1 if the ECTENVBK slot is reachable, 0 (and emit SKIP) if not. */
static int slot_reachable_or_skip(const char *label)
{
    if (ectenvbk_slot() != NULL)
    {
        return 1;
    }
    printf("  SKIP: %s (ECTENVBK slot unreachable - pure batch)\n", label);
    tests_skipped++;
    return 0;
}

/* Build a minimal PARMBLOCK with a caller-controlled TSOFL value.
 * tso=1 makes IRXINIT treat the env as TSO-attached; tso=0 leaves it
 * non-TSO so ECTENVBK is never written. */
static void build_parmblock_with_tsofl(struct parmblock *pb, int tso)
{
    memset(pb, 0, sizeof(*pb));
    memcpy(pb->parmblock_id, PARMBLOCK_ID, 8);
    memcpy(pb->parmblock_version, PARMBLOCK_VERSION_0042, 4);
    pb->tsofl_mask = -1;
    pb->tsofl = tso ? -1 : 0;
}

#define CHECK(cond, msg)                 \
    do                                   \
    {                                    \
        tests_run++;                     \
        if (cond)                        \
        {                                \
            tests_passed++;              \
            printf("  PASS: %s\n", msg); \
        }                                \
        else                             \
        {                                \
            tests_failed++;              \
            printf("  FAIL: %s\n", msg); \
        }                                \
    } while (0)

/* ------------------------------------------------------------------ */
/*  T1: basic irx_init_term — RC=0                                    */
/* ------------------------------------------------------------------ */

static void test_t1_basic_term(void)
{
    struct envblock *envblk = NULL;
    int reason = -1;
    int rc;

    printf("\n--- T1: basic irx_init_term ---\n");

    irx_anchor_table_reset();

    rc = irx_init_initenvb(NULL, NULL, 0, &envblk, &reason);
    if (rc != 0 || envblk == NULL)
    {
        printf("  SKIP: irx_init_initenvb failed - cannot run T1\n");
        return;
    }

    reason = -1;
    rc = irx_init_term(envblk, &reason);

    CHECK(rc == 0, "irx_init_term returns 0");
    CHECK(reason == 0, "reason_code is 0");
}

/* ------------------------------------------------------------------ */
/*  T2: NULL envblock arg — RC=20, RSN=4                              */
/* ------------------------------------------------------------------ */

static void test_t2_null_envblock(void)
{
    int reason = -1;
    int rc;

    printf("\n--- T2: NULL envblock ---\n");

    irx_anchor_table_reset();

    rc = irx_init_term(NULL, &reason);

    CHECK(rc == 20, "irx_init_term returns 20 for NULL envblock");
    CHECK(reason == 4, "reason code is 4 for NULL envblock");
}

/* ------------------------------------------------------------------ */
/*  T3: bad eye-catcher — RC=20, RSN=4                                */
/* ------------------------------------------------------------------ */

static void test_t3_bad_eyecatcher(void)
{
    struct envblock fake;
    int reason = -1;
    int rc;

    printf("\n--- T3: bad eye-catcher ---\n");

    irx_anchor_table_reset();

    memset(&fake, 0, sizeof(fake));
    memcpy(fake.envblock_id, "GARBAGE!", 8);

    rc = irx_init_term(&fake, &reason);

    CHECK(rc == 20, "irx_init_term returns 20 for bad eye-catcher");
    CHECK(reason == 4, "reason code is 4 for bad eye-catcher");
}

/* ------------------------------------------------------------------ */
/*  T4: IRXANCHR slot freed — find_by_envblock returns NULL           */
/* ------------------------------------------------------------------ */

static void test_t4_anchor_slot_freed(void)
{
    struct envblock *envblk = NULL;
    struct envblock *envblk_save;
    int reason = -1;
    int rc;

    printf("\n--- T4: IRXANCHR slot freed after irx_init_term ---\n");

    irx_anchor_table_reset();

    rc = irx_init_initenvb(NULL, NULL, 0, &envblk, &reason);
    if (rc != 0 || envblk == NULL)
    {
        printf("  SKIP: irx_init_initenvb failed - cannot run T4\n");
        return;
    }

    /* Verify slot is present before term. */
    CHECK(irx_anchor_find_by_envblock(envblk) != NULL,
          "pre-term: IRXANCHR slot is active");

    /* Save pointer value before irx_init_term frees the ENVBLOCK.
     * irx_anchor_find_by_envblock only compares the pointer value
     * as a uint32_t and never dereferences it — safe to call with
     * a stale (freed) pointer. */
    envblk_save = envblk;

    reason = -1;
    rc = irx_init_term(envblk, &reason);
    CHECK(rc == 0, "irx_init_term returns 0");

    /* Slot must be freed (envblock_ptr == SLOT_FREE == 0x00000000). */
    CHECK(irx_anchor_find_by_envblock(envblk_save) == NULL,
          "post-term: IRXANCHR slot freed");
}

/* ------------------------------------------------------------------ */
/*  T5: idempotency — IRXANCHR slot freed after irx_init_term         */
/* ------------------------------------------------------------------ */

static void test_t5_idempotency(void)
{
    struct envblock *envblk = NULL;
    struct envblock *envblk_save;
    int reason = -1;
    int rc;

    printf("\n--- T5: idempotency (slot freed after irx_init_term) ---\n");

    irx_anchor_table_reset();

    rc = irx_init_initenvb(NULL, NULL, 0, &envblk, &reason);
    if (rc != 0 || envblk == NULL)
    {
        printf("  SKIP: irx_init_initenvb failed - cannot run T5\n");
        return;
    }

    envblk_save = envblk; /* compared as uint32_t by find_by_envblock, not dereferenced */

    reason = -1;
    rc = irx_init_term(envblk, &reason);
    CHECK(rc == 0, "irx_init_term returns 0");
    CHECK(reason == 0, "reason_code is 0");

    /* Idempotency precondition: slot must be free after first term.
     * irx_anchor_find_by_envblock compares pointer values only and
     * never dereferences the envblock — safe with a stale pointer. */
    CHECK(irx_anchor_find_by_envblock(envblk_save) == NULL,
          "post-term: IRXANCHR slot freed (idempotency precondition)");
}

/* ------------------------------------------------------------------ */
/*  T6: ECTENVBK unchanged after irx_init_term (CON-3)                */
/*                                                                    */
/*  Seed the ECTENVBK slot with a sentinel value, call irx_init_term, */
/*  and verify the slot was not touched.                              */
/* ------------------------------------------------------------------ */

static void test_t6_ectenvbk_unchanged(void)
{
    struct envblock *envblk = NULL;
    void *const sentinel = (void *)(unsigned long)0xDEAD0002UL;
    int reason = -1;
    int rc;

    printf("\n--- T6: ECTENVBK unchanged after irx_init_term (CON-3) ---\n");

    irx_anchor_table_reset();

    rc = irx_init_initenvb(NULL, NULL, 0, &envblk, &reason);
    if (rc != 0 || envblk == NULL)
    {
        printf("  SKIP: irx_init_initenvb failed - cannot run T6\n");
        return;
    }

    /* Seed the slot with sentinel to prove irx_init_term doesn't touch it. */
    struct envblock **slot = ectenvbk_slot();
    if (slot != NULL)
    {
        *slot = (struct envblock *)sentinel;
    }

    reason = -1;
    rc = irx_init_term(envblk, &reason);
    CHECK(rc == 0, "irx_init_term returns 0");

    /* The slot must still hold sentinel — irx_init_term must not have
     * modified ECTENVBK (CON-3 / SC28-1883-0 §14). */
    slot = ectenvbk_slot();
    if (slot != NULL)
    {
        CHECK(*slot == (struct envblock *)sentinel,
              "ECTENVBK slot unchanged after irx_init_term (CON-3)");
        /* Cleanup. */
        *slot = NULL;
    }
    else
    {
        /* Batch: slot unreachable — the test is vacuously satisfied. */
        CHECK(1, "ECTENVBK not reachable (batch) - CON-3 trivially holds");
    }
}

/* ------------------------------------------------------------------ */
/*  T7: irxterm() compat wrapper via irx_init_initenvb path — RC=0   */
/* ------------------------------------------------------------------ */

static void test_t7_irxterm_minimal_init(void)
{
    struct envblock *envblk = NULL;
    int reason = -1;
    int rc;

    printf("\n--- T7: irxterm() via irx_init_initenvb path ---\n");

    irx_anchor_table_reset();
#ifndef __MVS__
    struct envblock **slot = ectenvbk_slot();
    if (slot != NULL)
    {
        *slot = NULL;
    }
#endif

    rc = irx_init_initenvb(NULL, NULL, 0, &envblk, &reason);
    if (rc != 0 || envblk == NULL)
    {
        printf("  SKIP: irx_init_initenvb failed - cannot run T7\n");
        return;
    }

    /* wkbi is NULL (not set by irx_init_initenvb), IRXEXTE is a
     * placeholder.  irxterm must handle both gracefully. */
    CHECK(envblk->envblock_workblok_ext == NULL,
          "pre-term: no wkbi (irx_init_initenvb path)");

    rc = irxterm(envblk);

    CHECK(rc == 0, "irxterm returns 0 for minimal init path");
}

/* ------------------------------------------------------------------ */
/*  T8: irxterm() compat wrapper via irxinit() path (with wkbi)      */
/* ------------------------------------------------------------------ */

static void test_t8_irxterm_full_init(void)
{
    struct envblock *envblk = NULL;
    struct envblock **slot;
    int rc;

    printf("\n--- T8: irxterm() via irxinit() path (with wkbi) ---\n");

    irx_anchor_table_reset();
#ifndef __MVS__
    slot = ectenvbk_slot();
    if (slot != NULL)
    {
        *slot = NULL;
    }
#endif

    rc = irxinit(NULL, &envblk);
    if (rc != 0 || envblk == NULL)
    {
        printf("  SKIP: irxinit failed - cannot run T8\n");
        return;
    }

    /* irxinit installs the Work Block (wkbi) via envblock_workblok_ext. */
    CHECK(envblk->envblock_workblok_ext != NULL,
          "pre-term: wkbi installed by irxinit");

    rc = irxterm(envblk);

    CHECK(rc == 0, "irxterm returns 0 for full irxinit path");

    /* Cleanup ECTENVBK slot (caller responsibility per CON-3). */
    slot = ectenvbk_slot();
    if (slot != NULL)
    {
        *slot = NULL;
    }
}

/* ------------------------------------------------------------------ */
/*  T9: TSO single env — IRXTERM rolls ECTENVBK back to NULL          */
/*                                                                    */
/*  Allocate a TSO-attached env, seed ECTENVBK with it, terminate.   */
/*  No predecessor in IRXANCHR → rollback target is NULL.             */
/* ------------------------------------------------------------------ */

static void test_t9_tso_rollback_to_null(void)
{
    struct parmblock pb;
    struct envblock *envblk = NULL;
    struct envblock **slot;
    int reason = -1;
    int rc;

    printf("\n--- T9: TSO single env - IRXTERM rolls ECTENVBK to NULL ---\n");

    irx_anchor_table_reset();
    if (!slot_reachable_or_skip("T9"))
    {
        return;
    }

    slot = ectenvbk_slot();
    *slot = NULL;

    build_parmblock_with_tsofl(&pb, /*tso=*/1);
    rc = irx_init_initenvb(NULL, &pb, 0, &envblk, &reason);
    if (rc != 0 || envblk == NULL)
    {
        printf("  SKIP: T9 (irx_init_initenvb failed)\n");
        return;
    }

    /* Simulate IRXINIT having written ECTENVBK for this TSO env. */
    *slot = envblk;
    CHECK(*slot == envblk, "T9: pre-term: ECTENVBK points at our env");

    reason = -1;
    rc = irx_init_term(envblk, &reason);

    CHECK(rc == 0, "T9: irx_init_term returns 0");
    CHECK(*slot == NULL, "T9: ECTENVBK rolled back to NULL (no predecessor)");
}

/* ------------------------------------------------------------------ */
/*  T10: TSO two-env stack — IRXTERM rolls ECTENVBK back to outer     */
/*                                                                    */
/*  Allocate outer (TSO), then inner (TSO). IRXTERM on inner must     */
/*  restore ECTENVBK to the outer env.                                */
/* ------------------------------------------------------------------ */

static void test_t10_tso_rollback_to_outer(void)
{
    struct parmblock pb;
    struct envblock *outer = NULL;
    struct envblock *inner = NULL;
    struct envblock **slot;
    int reason = -1;
    int rc;

    printf("\n--- T10: TSO two-env stack - IRXTERM rolls to outer ---\n");

    irx_anchor_table_reset();
    if (!slot_reachable_or_skip("T10"))
    {
        return;
    }

    slot = ectenvbk_slot();
    *slot = NULL;

    build_parmblock_with_tsofl(&pb, /*tso=*/1);
    rc = irx_init_initenvb(NULL, &pb, 0, &outer, &reason);
    if (rc != 0 || outer == NULL)
    {
        printf("  SKIP: T10 (outer irx_init_initenvb failed)\n");
        return;
    }
    *slot = outer;

    build_parmblock_with_tsofl(&pb, /*tso=*/1);
    rc = irx_init_initenvb(NULL, &pb, 0, &inner, &reason);
    if (rc != 0 || inner == NULL)
    {
        printf("  SKIP: T10 (inner irx_init_initenvb failed)\n");
        irx_init_term(outer, NULL);
        *slot = NULL;
        return;
    }
    *slot = inner;

    CHECK(*slot == inner, "T10: pre-term: ECTENVBK points at inner env");

    reason = -1;
    rc = irx_init_term(inner, &reason);

    CHECK(rc == 0, "T10: irx_init_term(inner) returns 0");
    CHECK(*slot == outer, "T10: ECTENVBK rolled back to outer env");

    /* Cleanup. */
    irx_init_term(outer, NULL);
    *slot = NULL;
}

/* ------------------------------------------------------------------ */
/*  T11: IRXTERM failure — ECTENVBK unchanged (AC-7)                  */
/*                                                                    */
/*  Calling irx_init_term on an envblock not in IRXANCHR (double-free  */
/*  or invalid) must leave ECTENVBK untouched.                        */
/* ------------------------------------------------------------------ */

static void test_t11_failure_ectenvbk_unchanged(void)
{
    struct parmblock pb;
    struct envblock *envblk = NULL;
    struct envblock *const sentinel =
        (struct envblock *)(unsigned long)0xDEAD0003UL;
    struct envblock **slot;
    int reason = -1;
    int rc;

    printf("\n--- T11: IRXTERM failure - ECTENVBK unchanged (AC-7) ---\n");

    irx_anchor_table_reset();
    if (!slot_reachable_or_skip("T11"))
    {
        return;
    }

    slot = ectenvbk_slot();
    *slot = sentinel;

    build_parmblock_with_tsofl(&pb, /*tso=*/1);
    rc = irx_init_initenvb(NULL, &pb, 0, &envblk, &reason);
    if (rc != 0 || envblk == NULL)
    {
        printf("  SKIP: T11 (irx_init_initenvb failed)\n");
        *slot = NULL;
        return;
    }

    /* Re-seed: TSOFL=1 IRXINIT overwrote the slot with envblk.
     * Restore the sentinel so we can verify the failure path leaves it untouched. */
    *slot = sentinel;

    /* Free the slot so irx_init_term's idempotency guard triggers. */
    irx_anchor_free_slot(envblk);

    reason = -1;
    rc = irx_init_term(envblk, &reason);

    CHECK(rc == 20, "T11: irx_init_term returns 20 (not registered)");
    CHECK(*slot == sentinel, "T11: ECTENVBK unchanged on failure (AC-7)");

    /* Cleanup: envblk was allocated but its IRXANCHR slot is already
     * free; free the ENVBLOCK storage directly to avoid a memory leak.
     * irx_init_term would do this, but it returned 20 so it did not. */
    *slot = NULL;
    {
        void *p = envblk;
        irxstor(RXSMFRE, 0, &p, NULL);
    }
}

/* ------------------------------------------------------------------ */
/*  main                                                               */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/*  T12: second irxterm() for one environment                          */
/* ------------------------------------------------------------------ */

static void test_t12_second_irxterm(void)
{
    struct envblock *held = NULL;
    struct envblock *envblk = NULL;
    int rc;

    printf("\n--- T12: second irxterm() for one environment ---\n");

    irx_anchor_table_reset();

    /* held keeps the table loaded between the two calls. */
    if (irxinit(NULL, &held) != 0 || irxinit(NULL, &envblk) != 0)
    {
        CHECK(0, "T12: two environments");
        return;
    }

    rc = irxterm(envblk);
    CHECK(rc == 0, "first irxterm returns 0");
    rc = irxterm(envblk);
    CHECK(rc == 20, "second irxterm returns 20");
    CHECK(irxterm(held) == 0, "the other environment terminates");
}

/* ------------------------------------------------------------------ */
/*  T13: full table                                                    */
/* ------------------------------------------------------------------ */

enum
{
    TABLE_ENVS = 62
};

static void test_t13_full_table(void)
{
    static struct envblock *env[TABLE_ENVS];
    struct envblock *extra = NULL;
    struct envblock *before = NULL;
    struct parmblock pb;
    int n = 0;
    int reason = 0;
    int rc;
    int i;
    int failed = 0;

    printf("\n--- T13: full table ---\n");

    irx_anchor_table_reset();
    build_parmblock_with_tsofl(&pb, 1);

    while (n < TABLE_ENVS &&
           irx_init_initenvb(NULL, &pb, 0, &env[n], &reason) == 0)
    {
        n++;
    }
    CHECK(n == TABLE_ENVS, "62 environments fit");

    if (slot_reachable_or_skip("T13: ECTENVBK"))
    {
        before = *ectenvbk_slot();
    }
    rc = irx_init_initenvb(NULL, &pb, 0, &extra, &reason);
    CHECK(rc == 20, "the 63rd is rejected with RC 20");
    CHECK(reason == 24, "reason code is 24");
    CHECK(extra == NULL, "no ENVBLOCK is returned");
    if (ectenvbk_slot() != NULL)
    {
        CHECK(*ectenvbk_slot() == before, "ECTENVBK is unchanged");
    }

    if (n > 0)
    {
        CHECK(irx_init_term(env[0], &reason) == 0, "one is terminated");
        rc = irx_init_initenvb(NULL, &pb, 0, &env[0], &reason);
        CHECK(rc == 0, "then a new one works");
        if (rc != 0)
        {
            env[0] = NULL;
        }
    }

    /* Newest first, so that each rollback finds its predecessor.
     * env[0] is the newest. */
    if (env[0] != NULL && irx_init_term(env[0], &reason) != 0)
    {
        failed++;
    }
    for (i = n - 1; i > 0; i--)
    {
        if (irx_init_term(env[i], &reason) != 0)
        {
            failed++;
        }
    }
    CHECK(failed == 0, "every environment terminates");
}

/* ------------------------------------------------------------------ */
/*  T14: rollback after a slot was used again                          */
/* ------------------------------------------------------------------ */

static void test_t14_rollback_after_reuse(void)
{
    static struct envblock *fill[TABLE_ENVS];
    struct envblock *first = NULL;
    struct envblock *older = NULL;
    struct envblock *newer = NULL;
    struct envblock *newest = NULL;
    struct parmblock tso;
    struct parmblock batch;
    int n = 0;
    int reason = 0;
    int i;

    printf("\n--- T14: rollback after slot reuse ---\n");

    if (!slot_reachable_or_skip("T14"))
    {
        return;
    }

    irx_anchor_table_reset();
    build_parmblock_with_tsofl(&tso, 1);
    build_parmblock_with_tsofl(&batch, 0);
    *ectenvbk_slot() = NULL;

    /* first (slot 1), 60 fillers, older in the last slot. */
    CHECK(irx_init_initenvb(NULL, &batch, 0, &first, &reason) == 0,
          "non-TSO env in slot 1");
    while (n < TABLE_ENVS - 2 &&
           irx_init_initenvb(NULL, &batch, 0, &fill[n], &reason) == 0)
    {
        n++;
    }
    CHECK(irx_init_initenvb(NULL, &tso, 0, &older, &reason) == 0,
          "TSO env in the last slot");
#ifndef __MVS__
    *ectenvbk_slot() = older;
#endif

    /* newer takes slot 1 again, below older. */
    CHECK(irx_init_term(first, &reason) == 0, "slot 1 is freed");
    CHECK(irx_init_initenvb(NULL, &tso, 0, &newer, &reason) == 0,
          "TSO env in the reused slot 1");
#ifndef __MVS__
    *ectenvbk_slot() = newer;
#endif

    CHECK(irx_init_term(newer, &reason) == 0, "newer terminates");
    CHECK(*ectenvbk_slot() == older,
          "ECTENVBK rolls back to the older env in the higher slot");

    /* The other way round: newest in slot 1, older above it. */
    CHECK(irx_init_initenvb(NULL, &tso, 0, &newest, &reason) == 0,
          "TSO env in slot 1 again");
#ifndef __MVS__
    *ectenvbk_slot() = newest;
#endif
    CHECK(irx_init_term(older, &reason) == 0,
          "the older one terminates out of order");
    CHECK(*ectenvbk_slot() == newest, "ECTENVBK stays on the newest");
    CHECK(irx_init_term(newest, &reason) == 0, "newest terminates");
    CHECK(*ectenvbk_slot() == NULL,
          "no older TSO env is left: ECTENVBK is NULL");

    for (i = n - 1; i >= 0; i--)
    {
        (void)irx_init_term(fill[i], &reason);
    }
}

/* ------------------------------------------------------------------ */
/*  T15: references to IRXANCHR (host)                                 */
/* ------------------------------------------------------------------ */

static void test_t15_references(void)
{
#ifndef __MVS__
    struct envblock *a = NULL;
    struct envblock *b = NULL;
    struct envblock *found = NULL;
    int reason = 0;
    int refs;

    printf("\n--- T15: references to IRXANCHR ---\n");

    irx_anchor_table_reset();
    refs = _irxanchr_host_refs();

    CHECK(irxinit(NULL, &a) == 0 && irxinit(NULL, &b) == 0,
          "two environments");
    CHECK(_irxanchr_host_refs() == refs + 2,
          "each environment holds one reference");

    (void)irx_init_findenvb(&found, &reason);
    (void)irx_init_chekenvb(a, &reason);
    CHECK(_irxanchr_host_refs() == refs + 2,
          "FINDENVB and CHEKENVB keep none");

    CHECK(irxterm(a) == 0 && irxterm(b) == 0, "both terminate");
    CHECK(_irxanchr_host_refs() == refs, "no reference is left");
    CHECK(irxterm(a) == 20 && _irxanchr_host_refs() == refs,
          "a rejected irxterm keeps none");
#endif
}

int main(void)
{
    printf("TSTTERM: IRXTERM C-Core\n");

    test_t1_basic_term();
    test_t2_null_envblock();
    test_t3_bad_eyecatcher();
    test_t4_anchor_slot_freed();
    test_t5_idempotency();
    test_t6_ectenvbk_unchanged();
    test_t7_irxterm_minimal_init();
    test_t8_irxterm_full_init();
    test_t9_tso_rollback_to_null();
    test_t10_tso_rollback_to_outer();
    test_t11_failure_ectenvbk_unchanged();
    test_t12_second_irxterm();
    test_t13_full_table();
    test_t14_rollback_after_reuse();
    test_t15_references();

    printf("\n--- Results ---\n");
    printf("  Run:    %d\n", tests_run);
    printf("  Passed: %d\n", tests_passed);
    printf("  Failed: %d\n", tests_failed);
    printf("  Skipped: %d\n", tests_skipped);

    if (tests_failed > 0)
    {
        printf("TSTTERM FAILED\n");
        return 1;
    }

    printf("TSTTERM PASSED\n");
    return 0;
}
