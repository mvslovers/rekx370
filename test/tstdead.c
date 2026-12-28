/* ------------------------------------------------------------------ */
/*  tstdead.c - environments of tasks that ended without IRXTERM      */
/*                                                                    */
/*  GitHub #341.  An environment whose task ends or abends without    */
/*  IRXTERM keeps its slot in IRXANCHR.  The test keeps one           */
/*  environment alive, so that the table stays, and lets subtasks     */
/*  create environments and end:                                      */
/*    - far more than the 62 the table holds, and every IRXINIT       */
/*      works, after a normal end and after an abend;                 */
/*    - also when the storage of the environment goes with the task,  */
/*      and the next one gets the same ENVBLOCK address;              */
/*    - a new task at the TCB address of an ended one inherits        */
/*      nothing, does not find that environment, and keeps its own    */
/*      LOADs when it terminates it;                                  */
/*    - with a full table only the slots of ended tasks are taken,    */
/*      never one of a live task, and with 62 live environments       */
/*      IRXINIT still ends with RC 20, reason 24;                     */
/*    - under TSO the slot ECTENVBK points to is never taken.         */
/*                                                                    */
/*  IRXINIT and IRXTERM are the load modules; the last case drives    */
/*  the anchor code linked into the test.  Every case starts with a   */
/*  table of its own.  MVS only.                                      */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <mvs/ecb.h>
#include <mvs/thread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "irx.h"
#include "irxanchr.h"
#include "irxholds.h"
#include "irxmod.h"
#include "irxsvc.h"

struct envblock **ectenvbk_slot(void);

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
    DEAD_TASKS = 200,
    SLOTS = 62, /* usable slots of the table */
    MAIN_HELD = 31,
    LIVE_TASKS = 4,
    LIVE_DEPTH = 5,
    DEAD_HELD = SLOTS - MAIN_HELD - LIVE_TASKS * LIVE_DEPTH,
    TSO_DEAD = 3,
    TCB_TRIES = 20,
    OWN_SUBPOOL = 1, /* a subtask does not share it */
    ABEND_CODE = 100,
    STACK = 64 * 1024
};

static struct irxmod mods;

static unsigned current_tcb(void)
{
    return *(unsigned *)0x21C; /* PSATOLD */
}

/* TSOFL=0: none of these environments touches ECTENVBK. */
static void make_pb(struct parmblock *pb, const char *language, int subpool)
{
    memset(pb, 0, sizeof(*pb));
    memcpy(pb->parmblock_id, PARMBLOCK_ID, 8);
    memcpy(pb->parmblock_version, PARMBLOCK_VERSION_0042, 4);
    memcpy(pb->parmblock_language, language, 3);
    pb->tsofl_mask = -1;
    pb->tsofl = 0;
    pb->parmblock_subpool = subpool;
}

static int new_env(struct parmblock *pb, struct envblock **env, int *reason)
{
    *env = NULL;
    return irxmod_init_pb(&mods, "INITENVB", pb, env, reason);
}

static int chek(struct envblock *env)
{
    int reason = 0;

    return irxmod_init_call(&mods, "CHEKENVB", &env, &reason);
}

/* Run func in a subtask and wait for its end.  Returns the completion
 * code of the task: 0, the abend code, or -1 when it did not start. */
static int run_task(int (*func)(void *, void *), void *arg)
{
    CTHDTASK *task = cthread_create_ex((void *)func, arg, NULL, STACK);
    int code;

    if (task == NULL)
    {
        return -1;
    }
    /* cthread_wait() clears the ECB and returns what was in it. */
    code = cthread_wait(&task->termecb) & 0x00FFFFFF;
    cthread_delete(&task);
    return code;
}

/* ---------------------------------------------------------------- */
/*  A task that ends and leaves its environment behind               */
/* ---------------------------------------------------------------- */

struct dead
{
    struct parmblock *pb;
    int abend;
    int rc;
    int reason;
    unsigned tcb;
    struct envblock *env;
    uint32_t token;
};

static int dead_task(void *arg1, void *arg2)
{
    struct dead *d = arg1;

    (void)arg2;
    d->tcb = current_tcb();
    d->rc = new_env(d->pb, &d->env, &d->reason);
    if (d->rc == 0)
    {
        irxanchr_entry_t *slot = irx_anchor_find_by_envblock(d->env);

        d->token = slot != NULL ? slot->token : 0;
    }
    if (d->abend)
    {
        __asm__ volatile("ABEND 100");
    }
    return 0;
}

/* One dead environment; returns the completion code of its task. */
static int leave_behind(struct dead *d, struct parmblock *pb, int abend)
{
    memset(d, 0, sizeof(*d));
    d->pb = pb;
    d->abend = abend;
    d->rc = -1;
    return run_task(dead_task, d);
}

/* Leave an environment behind and run func in a new task, until that
 * task has the TCB address of the ended one: MVS does not promise it.
 * func finds the ended task in *d, stores its own TCB address in *tcb
 * and does nothing else when the two differ.  Returns 1 when they
 * matched; otherwise the case cannot run. */
static int follow_dead(struct dead *d, struct parmblock *pb,
                       int (*func)(void *, void *), void *arg,
                       const unsigned *tcb)
{
    int i;

    for (i = 1; i <= TCB_TRIES; i++)
    {
        if (leave_behind(d, pb, 0) != 0 || d->rc != 0 ||
            run_task(func, arg) != 0)
        {
            CHECK(0, "a task leaves its environment, a new one follows it");
            return 0;
        }
        if (*tcb == d->tcb)
        {
            printf("RESULT same TCB address %08X in try %d\n", *tcb, i);
            return 1;
        }
    }
    printf("  SKIP: no new task had the TCB address of an ended one in %d "
           "tries\n",
           TCB_TRIES);
    return 0;
}

/* Occupied slots that hold the same ENVBLOCK address as an earlier
 * one. */
static int duplicates(void)
{
    irxanchr_header_t *hdr;
    irxanchr_entry_t *slots;
    int n = 0;
    uint32_t i;
    uint32_t j;

    if (irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK)
    {
        return -1;
    }
    slots = ((irxanchr_table_t *)(void *)hdr)->slots;
    for (i = 0; i < hdr->used; i++)
    {
        struct envblock *eb = irx_anchor_envblock(&slots[i]);

        for (j = 0; eb != NULL && j < i; j++)
        {
            if (irx_anchor_envblock(&slots[j]) == eb)
            {
                n++;
                break;
            }
        }
    }
    irx_anchor_release_handle();
    return n;
}

/* Occupied slots with this token. */
static int has_token(uint32_t token)
{
    irxanchr_header_t *hdr;
    irxanchr_entry_t *slots;
    int n = 0;
    uint32_t i;

    if (irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK)
    {
        return -1;
    }
    slots = ((irxanchr_table_t *)(void *)hdr)->slots;
    for (i = 0; i < hdr->used; i++)
    {
        if (irx_anchor_envblock(&slots[i]) != NULL && slots[i].token == token)
        {
            n++;
        }
    }
    irx_anchor_release_handle();
    return n;
}

/* The test holds the table and one environment for a whole case; both
 * are given up at its end, so the next case starts with a new table. */
static int case_begin(const char *title, struct envblock **main_env)
{
    static struct parmblock pb;
    irxanchr_header_t *hdr;
    int reason = 0;

    printf("--- %s\n", title);
    make_pb(&pb, "ENU", 0);
    if (irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK ||
        new_env(&pb, main_env, &reason) != 0)
    {
        CHECK(0, "the main task has its environment");
        return 0;
    }
    return 1;
}

static void case_end(struct envblock *main_env)
{
    struct envblock *found = NULL;
    int reason = 0;

    CHECK(chek(main_env) == 0 &&
              irxmod_init_call(&mods, "FINDENVB", &found, &reason) == 0 &&
              found == main_env,
          "the environment of the main task is untouched");
    CHECK(irxmod_term(&mods, main_env) == 0, "and ends with RC 0");
    irx_anchor_release_handle();
}

/* ---------------------------------------------------------------- */
/*  Cases 1 to 3: more dead environments than the table holds        */
/* ---------------------------------------------------------------- */

static void many_dead(const char *title, int subpool, int abend)
{
    struct envblock *main_env = NULL;
    struct envblock *previous = NULL;
    struct parmblock pb;
    struct dead d;
    int failed = 0;
    int first_failed = 0;
    int first_reason = 0;
    int wrong_end = 0;
    int first_code = 0;
    int same_address = 0;
    int i;

    if (!case_begin(title, &main_env))
    {
        return;
    }
    make_pb(&pb, "ENU", subpool);
    for (i = 1; i <= DEAD_TASKS; i++)
    {
        int code = leave_behind(&d, &pb, abend);

        if (code != (abend ? ABEND_CODE : 0) && wrong_end++ == 0)
        {
            first_code = code;
        }
        if (d.rc != 0)
        {
            if (failed++ == 0)
            {
                first_failed = i;
                first_reason = d.reason;
            }
            continue;
        }
        if (d.env == previous)
        {
            same_address++;
        }
        previous = d.env;
    }
    printf("RESULT tasks=%d init failed=%d (first: task %d, reason %d)\n",
           DEAD_TASKS, failed, first_failed, first_reason);
    printf("RESULT other end than expected=%d (first code %06X), "
           "same ENVBLOCK address=%d, duplicate entries=%d\n",
           wrong_end, first_code, same_address, duplicates());
    CHECK(failed == 0, "every IRXINIT works");
    CHECK(wrong_end == 0, abend ? "every subtask abended with U100"
                                : "every subtask ended normally");
    if (subpool != 0)
    {
        CHECK(same_address > 0, "ENVBLOCK addresses were handed out again");
    }
    CHECK(duplicates() == 0, "no ENVBLOCK address is in the table twice");
    case_end(main_env);
}

/* ---------------------------------------------------------------- */
/*  Case 4: a new task at the TCB address of an ended one            */
/* ---------------------------------------------------------------- */

struct heir
{
    const struct dead *ended;
    unsigned tcb;
    int found_old;
    int rc;
    char language[4];
    int term_rc;
};

static int heir_task(void *arg1, void *arg2)
{
    struct heir *h = arg1;
    struct envblock *found = NULL;
    struct envblock *env = NULL;
    int reason = 0;

    (void)arg2;
    h->tcb = current_tcb();
    if (h->tcb != h->ended->tcb)
    {
        return 0;
    }
    h->found_old =
        irxmod_init_call(&mods, "FINDENVB", &found, &reason) == 0 &&
        found == h->ended->env;
    h->rc = new_env(NULL, &env, &reason);
    if (h->rc == 0)
    {
        const struct parmblock *pb = env->envblock_parmblock;

        memcpy(h->language, pb->parmblock_language, 3);
        h->term_rc = irxmod_term(&mods, env);
    }
    return 0;
}

static void inherit_nothing(void)
{
    static struct heir h;
    struct envblock *main_env = NULL;
    struct parmblock pb;
    struct dead d;

    if (!case_begin("a new task at the TCB address of an ended one", &main_env))
    {
        return;
    }
    make_pb(&pb, "XYZ", 0);
    memset(&h, 0, sizeof(h));
    h.ended = &d;
    h.rc = -1;
    if (follow_dead(&d, &pb, heir_task, &h, &h.tcb))
    {
        CHECK(!h.found_old, "FINDENVB does not return the old environment");
        CHECK(h.rc == 0 && h.term_rc == 0, "IRXINIT and IRXTERM work in it");
        printf("RESULT language of the new environment '%s'\n", h.language);
        CHECK(h.rc == 0 && memcmp(h.language, "XYZ", 3) != 0,
              "the new environment inherits nothing");
    }
    case_end(main_env);
}

/* ---------------------------------------------------------------- */
/*  Case 5: the new task terminates the environment of the dead one  */
/* ---------------------------------------------------------------- */

struct undertaker
{
    const struct dead *ended;
    unsigned tcb;
    char name[IRXHOLDS_MODULES][9];
    int names;
    int before[IRXHOLDS_MODULES]; /* with its own environment alive */
    int after[IRXHOLDS_MODULES];  /* after it terminated the old one */
    int left[IRXHOLDS_MODULES];   /* after it terminated its own */
    int new_rc;
    int term_old_rc;
    int term_own_rc;
};

static int undertaker_task(void *arg1, void *arg2)
{
    struct undertaker *u = arg1;
    struct envblock *env = NULL;
    struct parmblock pb;
    int reason = 0;
    int i;

    (void)arg2;
    u->tcb = current_tcb();
    if (u->tcb != u->ended->tcb)
    {
        return 0;
    }
    make_pb(&pb, "ENU", 0);
    u->new_rc = new_env(&pb, &env, &reason);
    if (u->new_rc != 0)
    {
        return 0;
    }
    for (i = 0; i < u->names; i++)
    {
        u->before[i] = irxholds(u->name[i]);
    }
    u->term_old_rc = irxmod_term(&mods, u->ended->env);
    for (i = 0; i < u->names; i++)
    {
        u->after[i] = irxholds(u->name[i]);
    }
    u->term_own_rc = irxmod_term(&mods, env);
    for (i = 0; i < u->names; i++)
    {
        u->left[i] = irxholds(u->name[i]);
    }
    return 0;
}

static void foreign_term(void)
{
    static struct undertaker u;
    struct envblock *main_env = NULL;
    const struct parmblock *old_pb;
    struct parmblock pb;
    struct dead d;
    int kept = 1;
    int given_back = 1;
    int held = 0;
    int i;

    if (!case_begin("IRXTERM of an ended task's environment", &main_env))
    {
        return;
    }
    old_pb = main_env->envblock_parmblock;
    if (old_pb->parmblock_subpool != 0)
    {
        /* Under TSO the storage went with the task: nothing to
         * terminate. */
        printf("  SKIP: the environment was in subpool %d\n",
               old_pb->parmblock_subpool);
        case_end(main_env);
        return;
    }

    make_pb(&pb, "ENU", 0);
    memset(&u, 0, sizeof(u));
    u.ended = &d;
    u.new_rc = -1;
    u.names = irxholds_names(u.name, main_env);
    for (i = 0; i < u.names; i++)
    {
        (void)irx_svc_load(u.name[i]); /* keeps the module in place */
    }
    if (follow_dead(&d, &pb, undertaker_task, &u, &u.tcb))
    {
        CHECK(u.new_rc == 0, "it has an environment of its own");
        CHECK(u.term_old_rc == 0, "IRXTERM of the old one ends with RC 0");
        for (i = 0; i < u.names; i++)
        {
            printf("RESULT %-8s holds of the new task: %d, after the old %d, "
                   "after its own %d\n",
                   u.name[i], u.before[i], u.after[i], u.left[i]);
            held += u.before[i] > 0;
            kept &= u.after[i] == u.before[i];
            given_back &= u.left[i] == 0;
        }
        CHECK(u.names > 1 && held == u.names,
              "its own environment holds IRXANCHR and the routines");
        CHECK(kept, "IRXTERM of the old one takes none of them away");
        CHECK(u.term_own_rc == 0 && given_back, "its own gives them back");
    }
    for (i = 0; i < u.names; i++)
    {
        (void)irx_svc_delete(u.name[i]);
    }
    case_end(main_env);
}

/* ---------------------------------------------------------------- */
/*  Case 6: a full table with live and ended tasks                   */
/* ---------------------------------------------------------------- */

struct live
{
    ECB ready;
    ECB go;
    struct envblock *env[LIVE_DEPTH];
    int created;
    int chek_failed;
    int term_failed;
};

static int live_task(void *arg1, void *arg2)
{
    struct live *l = arg1;
    struct parmblock pb;
    int reason = 0;
    int i;

    (void)arg2;
    make_pb(&pb, "ENU", 0);
    for (i = 0; i < LIVE_DEPTH; i++)
    {
        if (new_env(&pb, &l->env[l->created], &reason) == 0)
        {
            l->created++;
        }
    }
    cthread_post(&l->ready, 0);
    cthread_wait(&l->go);
    for (i = 0; i < l->created; i++)
    {
        l->chek_failed += chek(l->env[i]) != 0;
        l->term_failed += irxmod_term(&mods, l->env[i]) != 0;
    }
    return 0;
}

static void full_table(void)
{
    static struct live live[LIVE_TASKS];
    static struct envblock *held[SLOTS];
    static uint32_t dead_token[DEAD_HELD];
    CTHDTASK *task[LIVE_TASKS];
    struct envblock *main_env = NULL;
    struct envblock *extra = NULL;
    struct parmblock pb;
    struct dead d;
    int n = 0;
    int live_created = 0;
    int dead_created = 0;
    int reused = 0;
    int chek_failed = 0;
    int term_failed = 0;
    int still_there = 0;
    int reason = 0;
    int rc;
    int i;

    if (!case_begin("a full table with live and ended tasks", &main_env))
    {
        return;
    }
    make_pb(&pb, "ENU", 0);

    /* The live environments are the older ones, so that the search for
     * a dead one has to pass over them. */
    for (i = 1; i < MAIN_HELD; i++)
    {
        if (new_env(&pb, &held[n], &reason) == 0)
        {
            n++;
        }
    }
    memset(live, 0, sizeof(live));
    for (i = 0; i < LIVE_TASKS; i++)
    {
        task[i] = cthread_create_ex((void *)live_task, &live[i], NULL, STACK);
        if (task[i] != NULL)
        {
            cthread_wait(&live[i].ready);
            live_created += live[i].created;
        }
    }
    for (i = 0; i < DEAD_HELD; i++)
    {
        (void)leave_behind(&d, &pb, i & 1);
        if (d.rc == 0)
        {
            dead_token[dead_created++] = d.token;
        }
    }
    CHECK(n == MAIN_HELD - 1 && live_created == LIVE_TASKS * LIVE_DEPTH &&
              dead_created == DEAD_HELD,
          "the table is full");

    for (i = 0; i < DEAD_HELD; i++)
    {
        if (new_env(&pb, &held[n], &reason) == 0)
        {
            n++;
            reused++;
        }
    }
    printf("RESULT %d more environments with %d slots of ended tasks\n",
           reused, DEAD_HELD);
    CHECK(reused == DEAD_HELD, "every slot of an ended task is used again");
    for (i = 0; i < dead_created; i++)
    {
        still_there += has_token(dead_token[i]) != 0;
    }
    CHECK(still_there == 0, "none of their entries is left");

    rc = new_env(&pb, &extra, &reason);
    printf("RESULT with 62 live environments: RC %d, reason %d\n", rc, reason);
    CHECK(rc == 20 && reason == 24,
          "with 62 live environments IRXINIT ends with RC 20, reason 24");

    chek_failed += chek(main_env) != 0;
    for (i = 0; i < n; i++)
    {
        chek_failed += chek(held[i]) != 0;
    }
    for (i = 0; i < LIVE_TASKS; i++)
    {
        int k;

        for (k = 0; k < live[i].created; k++)
        {
            chek_failed += chek(live[i].env[k]) != 0;
        }
    }
    CHECK(chek_failed == 0, "CHEKENVB accepts every live environment");

    for (i = 0; i < LIVE_TASKS; i++)
    {
        if (task[i] == NULL)
        {
            continue;
        }
        cthread_post(&live[i].go, 0);
        cthread_wait(&task[i]->termecb);
        cthread_delete(&task[i]);
        term_failed += live[i].chek_failed + live[i].term_failed;
    }
    for (i = 0; i < n; i++)
    {
        term_failed += irxmod_term(&mods, held[i]) != 0;
    }
    CHECK(term_failed == 0, "every live environment ends with RC 0");
    case_end(main_env);
}

/* ---------------------------------------------------------------- */
/*  Case 7: ECTENVBK (TSO)                                           */
/* ---------------------------------------------------------------- */

/* Stand for ENVBLOCKs: the anchor code never reads them. */
static double fake[SLOTS];

struct claim
{
    void *env;
    int rc;
};

static int claim_task(void *arg1, void *arg2)
{
    struct claim *c = arg1;
    uint32_t token = 0;

    (void)arg2;
    c->rc = irx_anchor_alloc_slot(c->env, (void *)(unsigned long)current_tcb(),
                                  1, &token);
    return 0;
}

static int listed(void *env)
{
    return irx_anchor_find_by_envblock(env) != NULL;
}

/* The entries the main task claimed: it holds the table once for each,
 * and only for them. */
static int mine[SLOTS];

static int claim(int i)
{
    uint32_t token = 0;
    int rc = irx_anchor_alloc_slot(&fake[i],
                                   (void *)(unsigned long)current_tcb(), 0,
                                   &token);

    mine[i] |= rc == IRX_ANCHOR_RC_OK;
    return rc;
}

static void unclaim(int i)
{
    (void)irx_anchor_free_slot(&fake[i]);
    if (mine[i])
    {
        irx_anchor_release_handle();
        mine[i] = 0;
    }
}

static void ectenvbk_stays(void)
{
    struct envblock **ect = ectenvbk_slot();
    struct envblock *main_env = NULL;
    struct envblock *saved;
    struct claim c;
    int claimed = 0;
    int live = TSO_DEAD;
    int i;

    if (ect == NULL)
    {
        printf("--- ECTENVBK: no ECT, skipped (batch)\n");
        return;
    }
    if (!case_begin("ECTENVBK points to the oldest ended TSO environment",
                    &main_env))
    {
        return;
    }
    saved = *ect;
    for (i = 0; i < TSO_DEAD; i++)
    {
        c.env = &fake[i];
        c.rc = -1;
        (void)run_task(claim_task, &c);
        claimed += c.rc == IRX_ANCHOR_RC_OK;
    }
    CHECK(claimed == TSO_DEAD, "three ended TSO environments");
    *ect = (struct envblock *)(void *)&fake[0];

    /* The main environment holds one slot, so SLOTS - 1 - TSO_DEAD
     * more fill the table. */
    while (live < SLOTS - 1 && claim(live) == IRX_ANCHOR_RC_OK)
    {
        live++;
    }
    CHECK(live == SLOTS - 1, "the table is full");

    CHECK(claim(SLOTS - 1) == IRX_ANCHOR_RC_OK && listed(&fake[0]) &&
              !listed(&fake[1]) && listed(&fake[2]),
          "the oldest one not in ECTENVBK goes first");

    /* The slot just freed goes to the first of two more, so the second
     * needs another dead one. */
    unclaim(SLOTS - 1);
    claimed = 0;
    claimed += claim(SLOTS - 1) == IRX_ANCHOR_RC_OK;
    claimed += claim(1) == IRX_ANCHOR_RC_OK;
    CHECK(claimed == 2 && listed(&fake[0]) && !listed(&fake[2]),
          "then the next one");
    CHECK(claim(2) == IRX_ANCHOR_RC_FULL && listed(&fake[0]),
          "the one in ECTENVBK is never taken");

    *ect = saved;
    for (i = 0; i < SLOTS; i++)
    {
        unclaim(i);
    }
    case_end(main_env);
}

int main(void)
{
    struct envblock **ect = ectenvbk_slot();
    struct envblock *saved = ect != NULL ? *ect : NULL;

    printf("=== TSTDEAD: tasks that end without IRXTERM (#341) ===\n");

    if (!irxmod_load(&mods))
    {
        printf("  FAIL: IRXINIT, IRXEXEC or IRXTERM cannot be loaded\n");
        return 1;
    }

    many_dead("200 subtasks end without IRXTERM", 0, 0);
    many_dead("200 subtasks abend without IRXTERM", 0, 1);
    many_dead("200 subtasks, the storage goes with them", OWN_SUBPOOL, 0);
    inherit_nothing();
    foreign_term();
    full_table();
    ectenvbk_stays();

    if (ect != NULL)
    {
        *ect = saved;
    }
    printf("=== %d checks, %d failed ===\n", tests_run, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
