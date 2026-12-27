/* ------------------------------------------------------------------ */
/*  tstansl.c - IRXANCHR Slot-Management-API tests (WP-I1a.3)         */
/*                                                                    */
/*  Test cases pinning down the slot-allocation behaviour:            */
/*    1. Alloc/find/free round-trip; USED stays at high-watermark      */
/*    2. Unused slots first; freed slots are used again when no unused */
/*       one is left (#340)                                            */
/*    3. Sentinel integrity (Slot 0, Slot 2) across alloc/free cycles  */
/*    4. Token counter is strictly monotonic (free + re-alloc > old)   */
/*    5. Table-full: 62nd alloc succeeds, 63rd returns RC=FULL         */
/*    6. find_by_tcb returns the highest-token entry for a TCB         */
/*    7. get_handle returns RC=BAD_EYE on corrupt eye-catcher (host)   */
/*    8. is_tso flag steers FLAGS field; lookup is flag-agnostic       */
/*    9. After reuse the slot number says nothing about age: lookups   */
/*       go by token                                                   */
/*   10. Every call gives its reference to the table back; an          */
/*       allocated environment keeps one (host)                        */
/*   11. A full table takes over the slots of ended tasks, oldest      */
/*       first, never the one in ECTENVBK or without ENQ (#341, host)  */
/*   12. A new environment at the address of a dead one replaces its   */
/*       entry (host)                                                  */
/*   13. An entry found by TCB address is used only by the task that   */
/*       created it (host)                                             */
/*   14. No slot shows a token before its ENQ is held (host)           */
/*                                                                    */
/*  Cross-compile build:                                              */
/*    gcc -I include -I contrib/lstring370-0.1.0-dev/include \        */
/*        -Wall -Wextra -std=gnu99 \                                  */
/*        -o /tmp/tstansl test/mvs/tstansl.c \                        */
/*        'src/irx#anch.c'                                            */
/*                                                                    */
/*  MVS build: mbt build --target TSTANSL                             */
/*             CALL 'hlq.LOAD(TSTANSL)'                               */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "irxanchr.h"
#include "irxsvc.h"

/* Required by irx#anch.c host simulation (ectenvbk_slot). */
void *_simulated_ectenvbk = NULL;

/* ------------------------------------------------------------------ */
/*  Test infrastructure                                                */
/* ------------------------------------------------------------------ */

static int tests_run = 0;
static int tests_passed = 0;
static int tests_failed = 0;
static int tests_skipped = 0;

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

/* Fake envblock and TCB addresses — small integers cast to pointers.
 * Functions compare these numerically (uint32_t) and never dereference. */
#define ENV(n) ((void *)(unsigned long)(0x1000U * (unsigned)(n)))
#define TCB(n) ((void *)(unsigned long)(0x100U * (unsigned)(n)))

/* Convenience: get slot array from the live IRXANCHR handle. */
static irxanchr_entry_t *get_slots(void)
{
    irxanchr_header_t *hdr;
    if (irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK)
    {
        return NULL;
    }
    irx_anchor_release_handle(); /* main() keeps the table */
    return (irxanchr_entry_t *)((char *)hdr + sizeof(irxanchr_header_t));
}

static uint32_t get_used(void)
{
    irxanchr_header_t *hdr;
    if (irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK)
    {
        return IRXANCHR_SLOT_SENTINEL; /* distinct sentinel for caller */
    }
    irx_anchor_release_handle();
    return hdr->used;
}

/* ------------------------------------------------------------------ */
/*  Test 1: alloc / find / free round-trip                             */
/* ------------------------------------------------------------------ */

static void test_1_round_trip(void)
{
    uint32_t tok = 0;
    int rc;
    irxanchr_entry_t *e;

    printf("--- Test 1: alloc/find/free round-trip\n");
    irx_anchor_table_reset();

    rc = irx_anchor_alloc_slot(ENV(1), TCB(1), /*is_tso=*/1, &tok);
    CHECK(rc == IRX_ANCHOR_RC_OK, "T1: alloc slot returns OK");
    CHECK(tok == 1, "T1: first token is 1");
    CHECK(get_used() == 2, "T1: USED = 2 after first alloc");

    e = irx_anchor_find_by_envblock(ENV(1));
    CHECK(e != NULL, "T1: find_by_envblock returns non-NULL");
    CHECK(e != NULL && e->token == 1, "T1: found slot has token 1");
    CHECK(e != NULL &&
              e->tcb_ptr == (uint32_t)(unsigned long)TCB(1),
          "T1: found slot has correct tcb_ptr");
    CHECK(e != NULL && (e->flags & IRXANCHR_FLAG_TSO_ATTACHED),
          "T1: TSO-attached slot has 0x40000000 flag");

    rc = irx_anchor_free_slot(ENV(1));
    CHECK(rc == IRX_ANCHOR_RC_OK, "T1: free_slot returns OK");
    CHECK(get_used() == 2, "T1: USED stays at 2 after free");

    e = irx_anchor_find_by_envblock(ENV(1));
    CHECK(e == NULL, "T1: find_by_envblock returns NULL after free");
}

/* ------------------------------------------------------------------ */
/*  Test 2: unused slots first, then freed slots again                 */
/* ------------------------------------------------------------------ */

static void test_2_unused_first_then_reuse(void)
{
    uint32_t tok = 0;
    uint32_t tok_reused = 0;
    irxanchr_entry_t *slots;
    int i;
    int rc;
    int filled = 0;

    printf("--- Test 2: unused slots first, then reuse\n");
    irx_anchor_table_reset();
    slots = get_slots();

    irx_anchor_alloc_slot(ENV(2), TCB(1), /*is_tso=*/1, &tok);
    CHECK(slots != NULL &&
              slots[1].envblock_ptr == (uint32_t)(unsigned long)ENV(2),
          "T2: env_A lands in slot 1");
    CHECK(get_used() == 2, "T2: USED = 2 after env_A");

    /* Slot 2 is a permanent sentinel — env_B must skip it → slot 3. */
    irx_anchor_alloc_slot(ENV(3), TCB(1), /*is_tso=*/1, &tok);
    CHECK(slots != NULL &&
              slots[3].envblock_ptr == (uint32_t)(unsigned long)ENV(3),
          "T2: env_B lands in slot 3 (slot 2 is sentinel)");

    irx_anchor_alloc_slot(ENV(4), TCB(1), /*is_tso=*/1, &tok);
    irx_anchor_free_slot(ENV(3));
    CHECK(get_used() == 5, "T2: USED stays 5 after freeing env_B");

    /* While unused slots are left, the freed one is passed over. */
    irx_anchor_alloc_slot(ENV(5), TCB(1), /*is_tso=*/1, &tok);
    CHECK(slots != NULL &&
              slots[5].envblock_ptr == (uint32_t)(unsigned long)ENV(5),
          "T2: env_D lands in unused slot 5, not in freed slot 3");

    /* Fill the unused slots 6..63. */
    for (i = 6; i < IRXANCHR_TOTAL_SLOTS; i++)
    {
        if (irx_anchor_alloc_slot(ENV(100 + i), TCB(1), 1, &tok) ==
            IRX_ANCHOR_RC_OK)
        {
            filled++;
        }
    }
    CHECK(filled == IRXANCHR_TOTAL_SLOTS - 6, "T2: unused slots all taken");
    CHECK(get_used() == IRXANCHR_TOTAL_SLOTS, "T2: USED = TOTAL");

    /* Now the freed slot is used again. */
    rc = irx_anchor_alloc_slot(ENV(6), TCB(1), /*is_tso=*/1, &tok_reused);
    CHECK(rc == IRX_ANCHOR_RC_OK, "T2: alloc succeeds with a freed slot");
    CHECK(slots != NULL &&
              slots[3].envblock_ptr == (uint32_t)(unsigned long)ENV(6),
          "T2: freed slot 3 is used again");
    CHECK(tok_reused > tok, "T2: the reused slot gets a newer token");
    CHECK(get_used() == IRXANCHR_TOTAL_SLOTS, "T2: USED unchanged by reuse");

    /* Many more cycles than the table has slots. */
    filled = 0;
    for (i = 0; i < 1000; i++)
    {
        irx_anchor_free_slot(ENV(6));
        if (irx_anchor_alloc_slot(ENV(6), TCB(1), 1, &tok) ==
            IRX_ANCHOR_RC_OK)
        {
            filled++;
        }
        irx_anchor_release_handle(); /* the hold of the freed one */
    }
    CHECK(filled == 1000, "T2: 1000 alloc/free cycles on a full table");
}

/* ------------------------------------------------------------------ */
/*  Test 3: permanent sentinels survive multiple alloc/free cycles     */
/* ------------------------------------------------------------------ */

static void test_3_sentinel_integrity(void)
{
    uint32_t tok;
    irxanchr_entry_t *slots;

    printf("--- Test 3: sentinel integrity\n");
    irx_anchor_table_reset();
    slots = get_slots();

    /* Drive several alloc/free cycles so the scan passes both
     * sentinel positions at least once. */
    irx_anchor_alloc_slot(ENV(10), TCB(1), /*is_tso=*/1, &tok);
    irx_anchor_alloc_slot(ENV(11), TCB(1), /*is_tso=*/1, &tok);
    irx_anchor_free_slot(ENV(10));
    irx_anchor_alloc_slot(ENV(12), TCB(1), /*is_tso=*/1, &tok);

    CHECK(slots != NULL &&
              slots[0].envblock_ptr == IRXANCHR_SLOT_SENTINEL,
          "T3: slot 0 remains sentinel after alloc/free cycles");
    CHECK(slots != NULL &&
              slots[2].envblock_ptr == IRXANCHR_SLOT_SENTINEL,
          "T3: slot 2 remains sentinel after alloc/free cycles");

    /* free_slot with a sentinel-value pointer must return NOT_FOUND
     * and leave both sentinel slots intact. */
    {
        int rc3 = irx_anchor_free_slot((void *)(unsigned long)IRXANCHR_SLOT_SENTINEL);
        CHECK(rc3 == IRX_ANCHOR_RC_NOT_FOUND,
              "T3: free_slot(SENTINEL) returns NOT_FOUND");
        CHECK(slots != NULL &&
                  slots[0].envblock_ptr == IRXANCHR_SLOT_SENTINEL,
              "T3: slot 0 still sentinel after free_slot(SENTINEL)");
        CHECK(slots != NULL &&
                  slots[2].envblock_ptr == IRXANCHR_SLOT_SENTINEL,
              "T3: slot 2 still sentinel after free_slot(SENTINEL)");
    }

    (void)tok;
}

/* ------------------------------------------------------------------ */
/*  Test 4: token counter is strictly monotonic                        */
/* ------------------------------------------------------------------ */

static void test_4_token_monotonic(void)
{
    uint32_t tok1 = 0;
    uint32_t tok2 = 0;

    printf("--- Test 4: token monotonicity\n");
    irx_anchor_table_reset();

    irx_anchor_alloc_slot(ENV(20), TCB(1), /*is_tso=*/1, &tok1);
    irx_anchor_free_slot(ENV(20));
    irx_anchor_alloc_slot(ENV(20), TCB(1), /*is_tso=*/1, &tok2);

    CHECK(tok2 > tok1,
          "T4: re-allocated slot gets strictly higher token");
}

/* ------------------------------------------------------------------ */
/*  Test 5: table-full — 62nd alloc succeeds, 63rd returns RC=FULL    */
/* ------------------------------------------------------------------ */

static void test_5_table_full(void)
{
    int i;
    int rc;
    uint32_t tok;
    int filled = 0;

    printf("--- Test 5: table full (63rd alloc returns RC=FULL)\n");
    irx_anchor_table_reset();

    /* Allocatable slots: 1, 3-63 = 62 slots. */
    for (i = 0; i < 62; i++)
    {
        rc = irx_anchor_alloc_slot(ENV(100 + i), TCB(1), /*is_tso=*/1, &tok);
        if (rc == IRX_ANCHOR_RC_OK)
        {
            filled++;
        }
    }
    CHECK(filled == 62, "T5: 62 allocations succeed (all non-sentinel slots)");

    rc = irx_anchor_alloc_slot(ENV(200), TCB(1), /*is_tso=*/1, &tok);
    CHECK(rc == IRX_ANCHOR_RC_FULL,
          "T5: 63rd allocation returns RC=FULL");

    irx_anchor_free_slot(ENV(130));
    rc = irx_anchor_alloc_slot(ENV(200), TCB(1), /*is_tso=*/1, &tok);
    CHECK(rc == IRX_ANCHOR_RC_OK,
          "T5: after one free the allocation succeeds");

    (void)tok;
}

/* ------------------------------------------------------------------ */
/*  Test 6: find_by_tcb returns highest-token entry for a TCB          */
/* ------------------------------------------------------------------ */

static void test_6_find_by_tcb(void)
{
    uint32_t tok1;
    uint32_t tok2;
    uint32_t tok3;
    irxanchr_entry_t *found;

    printf("--- Test 6: find_by_tcb returns highest-token entry\n");
    irx_anchor_table_reset();

    irx_anchor_alloc_slot(ENV(30), TCB(2), /*is_tso=*/1, &tok1);
    irx_anchor_alloc_slot(ENV(31), TCB(2), /*is_tso=*/1, &tok2);
    irx_anchor_alloc_slot(ENV(32), TCB(3), /*is_tso=*/1, &tok3);

    found = irx_anchor_find_by_tcb(TCB(2));
    CHECK(found != NULL, "T6: find_by_tcb(tcb2) returns non-NULL");
    /* env_B was allocated second for tcb2 so it has the higher token. */
    CHECK(found != NULL &&
              found->envblock_ptr == (uint32_t)(unsigned long)ENV(31),
          "T6: find_by_tcb(tcb2) returns highest-token entry (env_B)");

    found = irx_anchor_find_by_tcb(TCB(3));
    CHECK(found != NULL &&
              found->envblock_ptr == (uint32_t)(unsigned long)ENV(32),
          "T6: find_by_tcb(tcb3) returns env_C");

    found = irx_anchor_find_by_tcb(TCB(4));
    CHECK(found == NULL, "T6: find_by_tcb(unknown tcb) returns NULL");

    (void)tok1;
    (void)tok2;
    (void)tok3;
}

/* ------------------------------------------------------------------ */
/*  Test 7: get_handle rejects corrupt eye-catcher (host only)         */
/* ------------------------------------------------------------------ */

static void test_7_eyecatcher(void)
{
    int rc;
    irxanchr_header_t *hdr;

    printf("--- Test 7: eye-catcher validation\n");

#ifndef __MVS__
    {
        uint8_t *buf = (uint8_t *)_irxanchr_host_buf();
        uint8_t saved = buf[0];

        rc = irx_anchor_get_handle(&hdr);
        CHECK(rc == IRX_ANCHOR_RC_OK,
              "T7: get_handle OK on valid eye-catcher");

        buf[0] = 0x00; /* corrupt first byte */
        rc = irx_anchor_get_handle(&hdr);
        CHECK(rc == IRX_ANCHOR_RC_BAD_EYE,
              "T7: get_handle returns BAD_EYE on corrupt eye-catcher");

        buf[0] = saved; /* restore */
        rc = irx_anchor_get_handle(&hdr);
        CHECK(rc == IRX_ANCHOR_RC_OK,
              "T7: get_handle OK after restoring eye-catcher");
    }
#else
    /* On MVS, IRXANCHR lives in Step-TCB JPQ private storage (loaded by
     * IRXTMPW at logon). Corruption would technically succeed but would
     * break the live module for the rest of the TSO session, so we skip
     * the destructive path and test only the success path. */
    rc = irx_anchor_get_handle(&hdr);
    CHECK(rc == IRX_ANCHOR_RC_OK,
          "T7: get_handle returns OK on MVS");
    tests_skipped++;
    printf("  SKIP: T7 eye-catcher corruption requires host build\n");
    (void)hdr;
#endif
}

/* ------------------------------------------------------------------ */
/*  Test 8: is_tso parameter steers FLAGS; lookup is flag-agnostic     */
/*                                                                    */
/*  Per IRXPROBE Phase α (CON-14, Case A1 vs A3): the top bit of      */
/*  the FLAGS field is set only for TSO-attached envs (TSOFL=1) and   */
/*  cleared for non-TSO envs (TSOFL=0). Slot occupancy is determined  */
/*  by envblock_ptr alone — find_by_envblock and find_by_tcb must     */
/*  return both flag values.                                          */
/* ------------------------------------------------------------------ */

static void test_8_is_tso_flag(void)
{
    uint32_t tok = 0;
    irxanchr_entry_t *e;

    printf("--- Test 8: is_tso flag steers FLAGS field\n");
    irx_anchor_table_reset();

    /* TSO-attached env → flag set. */
    irx_anchor_alloc_slot(ENV(40), TCB(1), /*is_tso=*/1, &tok);
    e = irx_anchor_find_by_envblock(ENV(40));
    CHECK(e != NULL && e->flags == IRXANCHR_FLAG_TSO_ATTACHED,
          "T8: is_tso=1 -> flags == 0x40000000");

    /* Non-TSO env → flag clear. */
    irx_anchor_alloc_slot(ENV(41), TCB(1), /*is_tso=*/0, &tok);
    e = irx_anchor_find_by_envblock(ENV(41));
    CHECK(e != NULL && e->flags == 0U,
          "T8: is_tso=0 -> flags == 0x00000000");

    /* Both env kinds findable via find_by_envblock. */
    CHECK(irx_anchor_find_by_envblock(ENV(40)) != NULL,
          "T8: find_by_envblock returns TSO-attached slot");
    CHECK(irx_anchor_find_by_envblock(ENV(41)) != NULL,
          "T8: find_by_envblock returns non-TSO slot");

    /* find_by_tcb returns the highest-token entry regardless of flag —
     * here the non-TSO env was allocated second, so it wins. */
    e = irx_anchor_find_by_tcb(TCB(1));
    CHECK(e != NULL && e->envblock_ptr == (uint32_t)(unsigned long)ENV(41),
          "T8: find_by_tcb returns highest-token entry across flag values");
}

/* ------------------------------------------------------------------ */
/*  Test 9: slot number is not age                                     */
/* ------------------------------------------------------------------ */

static void test_9_age_by_token(void)
{
    uint32_t tok_old = 0;
    uint32_t tok_last = 0;
    uint32_t tok_new = 0;
    uint32_t tok = 0;
    irxanchr_entry_t *slots;
    irxanchr_entry_t *e;
    struct envblock *eb;
    int i;

    printf("--- Test 9: age is the token, not the slot number\n");
    irx_anchor_table_reset();
    slots = get_slots();

    /* slot 1: non-TSO filler, freed later.  Slots 3..62: non-TSO.
     * Slot 63: a TSO env, the older one. */
    irx_anchor_alloc_slot(ENV(50), TCB(1), /*is_tso=*/0, &tok_old);
    for (i = 3; i < IRXANCHR_TOTAL_SLOTS - 1; i++)
    {
        irx_anchor_alloc_slot(ENV(100 + i), TCB(1), 0, &tok);
    }
    irx_anchor_alloc_slot(ENV(51), TCB(1), /*is_tso=*/1, &tok_last);

    irx_anchor_free_slot(ENV(50));
    irx_anchor_alloc_slot(ENV(52), TCB(1), /*is_tso=*/1, &tok_new);
    CHECK(slots != NULL &&
              slots[1].envblock_ptr == (uint32_t)(unsigned long)ENV(52),
          "T9: the newest env sits in slot 1, below the older one");
    CHECK(tok_new > tok_last, "T9: and has the higher token");

    eb = irx_anchor_find_previous_used(tok_new);
    CHECK(eb == (struct envblock *)ENV(51),
          "T9: predecessor of slot 1 is the older env in slot 63");

    eb = irx_anchor_find_previous_used(tok_last);
    CHECK(eb == NULL, "T9: the oldest TSO env has no predecessor");

    CHECK(slots != NULL &&
              irx_anchor_envblock(&slots[1]) == (struct envblock *)ENV(52),
          "T9: a published slot yields its environment");
    CHECK(slots != NULL && irx_anchor_envblock(&slots[0]) == NULL,
          "T9: a reserved slot yields none");
    irx_anchor_free_slot(ENV(52));
    CHECK(slots != NULL && irx_anchor_envblock(&slots[1]) == NULL,
          "T9: a freed slot yields none");
    irx_anchor_alloc_slot(ENV(52), TCB(1), /*is_tso=*/1, &tok_new);

    e = irx_anchor_find_by_tcb(TCB(1));
    CHECK(e != NULL && e->envblock_ptr == (uint32_t)(unsigned long)ENV(52),
          "T9: find_by_tcb returns the newest, in slot 1");
}

/* ------------------------------------------------------------------ */
/*  Test 10: references to the table are given back (host)             */
/* ------------------------------------------------------------------ */

static void test_10_references(void)
{
#ifndef __MVS__
    uint32_t tok = 0;
    int before;

    printf("--- Test 10: every call gives its reference back\n");
    irx_anchor_table_reset();
    before = _irxanchr_host_refs();

    irx_anchor_alloc_slot(ENV(60), TCB(1), 1, &tok);
    CHECK(_irxanchr_host_refs() == before + 1,
          "T10: an allocated environment keeps one reference");

    irx_anchor_find_by_envblock(ENV(60));
    irx_anchor_find_by_envblock(ENV(61)); /* not there */
    irx_anchor_find_by_tcb(TCB(1));
    irx_anchor_find_previous_used(tok);
    CHECK(_irxanchr_host_refs() == before + 1,
          "T10: the lookups keep none");

    irx_anchor_free_slot(ENV(60));
    irx_anchor_free_slot(ENV(60)); /* not there any more */
    CHECK(_irxanchr_host_refs() == before + 1,
          "T10: free_slot keeps none and drops none");

    irx_anchor_release_handle(); /* the environment's own */
    CHECK(_irxanchr_host_refs() == before, "T10: back to the start");
#endif
}

/* ------------------------------------------------------------------ */
/*  Tests 11-13: entries of ended tasks (#341, host)                   */
/*                                                                     */
/*  The host simulates the ENQ, so a test can say which task calls and */
/*  end a task.  On MVS TSTDEAD does this with real subtasks.          */
/* ------------------------------------------------------------------ */

#ifndef __MVS__
static int listed(int n)
{
    return irx_anchor_find_by_envblock(ENV(n)) != NULL;
}

/* Allocate ENV(n) in the name of task. */
static int alloc_in(uint32_t task, int n)
{
    uint32_t tok = 0;
    int rc;

    _irxsvc_host_set_task(task);
    rc = irx_anchor_alloc_slot(ENV(n), TCB(task), 0, &tok);
    _irxsvc_host_set_task(1);
    return rc;
}

/* An empty table and nobody holding a name: a reset hands out the same
 * tokens, and so the same names, again. */
static void fresh_table(void)
{
    uint32_t task;

    for (task = 1; task <= 3; task++)
    {
        _irxsvc_host_end_task(task);
    }
    irx_anchor_table_reset();
}

/* Two entries of task 2, one of task 3, the rest of task 1. */
static int fill_table(void)
{
    int filled = 0;
    int i;

    fresh_table();
    filled += alloc_in(2, 60) == IRX_ANCHOR_RC_OK;
    filled += alloc_in(2, 61) == IRX_ANCHOR_RC_OK;
    filled += alloc_in(3, 62) == IRX_ANCHOR_RC_OK;
    for (i = 3; i < 62; i++)
    {
        filled += alloc_in(1, 100 + i) == IRX_ANCHOR_RC_OK;
    }
    return filled;
}
#endif

static void test_11_reclaim(void)
{
#ifndef __MVS__
    irxanchr_entry_t *slot;

    printf("--- Test 11: a full table takes over ended tasks' slots\n");
    CHECK(fill_table() == 62, "T11: table full");
    CHECK(alloc_in(1, 200) == IRX_ANCHOR_RC_FULL,
          "T11: all tasks living: RC=FULL");
    CHECK(listed(60) && listed(61) && listed(62),
          "T11: nothing was removed");

    _irxsvc_host_end_task(2);
    CHECK(listed(60) && listed(61),
          "T11: an ended task's entries stay while there is room to wait");
    CHECK(alloc_in(1, 200) == IRX_ANCHOR_RC_OK && !listed(60) && listed(61),
          "T11: the oldest one goes first");
    CHECK(alloc_in(1, 201) == IRX_ANCHOR_RC_OK && !listed(61) && listed(62),
          "T11: then the next; the living task keeps its slot");
    CHECK(alloc_in(1, 202) == IRX_ANCHOR_RC_FULL,
          "T11: no dead one left: RC=FULL");

    _irxsvc_host_end_task(3);
    _simulated_ectenvbk = ENV(62);
    CHECK(alloc_in(1, 202) == IRX_ANCHOR_RC_FULL && listed(62),
          "T11: the entry ECTENVBK points to is never taken");
    _simulated_ectenvbk = NULL;
    CHECK(alloc_in(1, 202) == IRX_ANCHOR_RC_OK && !listed(62),
          "T11: without that it is taken");

    /* An entry whose ENQ was never held says nothing about its task. */
    CHECK(fill_table() == 62, "T11: table full again");
    _irxsvc_host_end_task(3);
    slot = irx_anchor_find_by_envblock(ENV(62));
    if (slot != NULL)
    {
        slot->rsvd2 = 0;
    }
    CHECK(alloc_in(1, 200) == IRX_ANCHOR_RC_FULL && listed(62),
          "T11: an entry without ENQ is never taken");
    _irxsvc_host_end_task(2);
#endif
}

static void test_12_same_address(void)
{
#ifndef __MVS__
    irxanchr_entry_t *e;
    irxanchr_entry_t *slots;
    int entries = 0;
    int i;

    printf("--- Test 12: a new environment at the address of a dead one\n");
    fresh_table();
    alloc_in(2, 70);
    _irxsvc_host_end_task(2);
    CHECK(alloc_in(1, 70) == IRX_ANCHOR_RC_OK, "T12: alloc returns OK");

    slots = get_slots();
    for (i = 0; slots != NULL && i < IRXANCHR_TOTAL_SLOTS; i++)
    {
        entries += slots[i].envblock_ptr == (uint32_t)(unsigned long)ENV(70);
    }
    CHECK(entries == 1, "T12: the address is in the table once");
    e = irx_anchor_find_by_envblock(ENV(70));
    CHECK(e != NULL && e->token == 2, "T12: and it is the new entry");
    irx_anchor_free_slot(ENV(70));
    CHECK(!listed(70), "T12: freeing it leaves none behind");
#endif
}

static void test_13_own_entry(void)
{
#ifndef __MVS__
    irxanchr_header_t *hdr = NULL;
    irxanchr_entry_t *e;

    printf("--- Test 13: a TCB address is not a task\n");
    fresh_table();
    irx_anchor_get_handle(&hdr);
    irx_anchor_release_handle(); /* main() keeps the table */
    alloc_in(2, 80);

    _irxsvc_host_set_task(2);
    e = irx_anchor_find_by_tcb(TCB(2));
    CHECK(e != NULL, "T13: a task finds its own environment");
    _irxsvc_host_set_task(1);
    CHECK(irx_anchor_find_by_tcb(TCB(2)) == NULL,
          "T13: another task at that TCB address does not");
    _irxsvc_host_end_task(2);
    _irxsvc_host_set_task(2);
    CHECK(irx_anchor_find_by_tcb(TCB(2)) == NULL,
          "T13: not even with the same task number again");
    _irxsvc_host_set_task(1);
    e = irx_anchor_find_by_envblock(ENV(80));
    CHECK(e != NULL && !irx_anchor_is_own(hdr, e,
                                          (uint32_t)(unsigned long)TCB(2)),
          "T13: the entry itself is still there, and not ours");
#endif
}

#ifndef __MVS__
static const irxanchr_entry_t *probe_slots;
static int probe_calls;
static int probe_early;

/* What a task sees that looks at the table while another one is about to
 * take the ENQ of a new entry. */
static void probe_token(const uint32_t rname[2])
{
    int i;

    probe_calls++;
    for (i = 0; i < IRXANCHR_TOTAL_SLOTS; i++)
    {
        probe_early += probe_slots[i].token == rname[1];
    }
}
#endif

static void test_14_token_after_enq(void)
{
#ifndef __MVS__
    irxanchr_entry_t *e;

    printf("--- Test 14: the token appears only with its ENQ held\n");
    fresh_table();
    probe_slots = get_slots();
    if (probe_slots == NULL)
    {
        CHECK(0, "T14: no table");
        return;
    }
    probe_calls = 0;
    probe_early = 0;
    _irxsvc_host_on_enq(probe_token);
    CHECK(alloc_in(1, 90) == IRX_ANCHOR_RC_OK, "T14: alloc returns OK");
    _irxsvc_host_on_enq(NULL);

    CHECK(probe_calls == 1, "T14: one ENQ for the entry");
    CHECK(probe_early == 0, "T14: no slot carried the token before it");
    e = irx_anchor_find_by_envblock(ENV(90));
    CHECK(e != NULL && e->token == 1 && e->rsvd2 == IRXANCHR_ENQ_HELD,
          "T14: then the entry has token and ENQ mark");
#endif
}

/* ------------------------------------------------------------------ */
/*  Main                                                               */
/* ------------------------------------------------------------------ */

int main(void)
{
    printf("=== IRXANCHR Slot-Management-API tests (WP-I1a.3) ===\n");

    /* The tests keep pointers into the table: hold it for the run. */
    irxanchr_header_t *held;
    if (irx_anchor_get_handle(&held) != IRX_ANCHOR_RC_OK)
    {
        printf("  FAIL: IRXANCHR cannot be loaded\n");
        return 1;
    }

    test_1_round_trip();
    test_2_unused_first_then_reuse();
    test_3_sentinel_integrity();
    test_4_token_monotonic();
    test_5_table_full();
    test_6_find_by_tcb();
    test_7_eyecatcher();
    test_8_is_tso_flag();
    test_9_age_by_token();
    test_10_references();
    test_11_reclaim();
    test_12_same_address();
    test_13_own_entry();
    test_14_token_after_enq();

    irx_anchor_table_reset();
    irx_anchor_release_handle();

    printf("\n=== Results: passed=%d run=%d skipped=%d",
           tests_passed, tests_run, tests_skipped);
    if (tests_failed > 0)
    {
        printf(" FAILED=%d", tests_failed);
    }
    printf(" ===\n");

    return tests_failed > 0 ? 1 : 0;
}
