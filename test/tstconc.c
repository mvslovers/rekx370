/* ------------------------------------------------------------------ */
/*  tstconc.c - several tasks create and terminate environments       */
/*                                                                    */
/*  GitHub #217, #340.  Subtasks of one address space call IRXINIT,   */
/*  FINDENVB, CHEKENVB and IRXTERM of the production modules at the   */
/*  same time.  No two tasks may get the same table slot, and every   */
/*  task finds its own environment again:                             */
/*    - FINDENVB returns the newest environment of the calling task,  */
/*    - CHEKENVB accepts every environment the task still has,        */
/*    - every IRXTERM ends with RC 0.                                 */
/*  Two tasks in one slot would break at least one of these.          */
/*                                                                    */
/*  Round 1 holds most of the table in the main task, so that the     */
/*  subtasks fight for the few slots that are freed.  Round 2 holds   */
/*  nothing: IRXANCHR itself comes and goes under them.               */
/*                                                                    */
/*  Round 3 is the table alone.  An IRXINIT takes far longer than the */
/*  few instructions in which two tasks can claim one slot, so rounds */
/*  1 and 2 would hardly ever see that.  Here the tasks allocate,     */
/*  look up and free slots as fast as they can, with the anchor code  */
/*  linked into the test.                                             */
/*                                                                    */
/*  A real race needs two CPUs; on one the tasks still interleave at  */
/*  interrupts.  PARM: the number of iterations per task in rounds 1  */
/*  and 2; round 3 runs 50 times as many.  MVS only.                  */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <mvs/thread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "irx.h"
#include "irxanchr.h"
#include "irxmod.h"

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
    TASKS = 4,
    DEPTH = 6,        /* environments a task has at once */
    ITERATIONS = 100, /* fits the default job step time */
    TABLE_FACTOR = 50,
    HELD = 62 - TASKS * DEPTH /* what round 1 leaves to the tasks */
};

static struct irxmod mods;

struct worker
{
    int iterations;
    int created;
    int init_failed;
    int find_failed;
    int chek_failed;
    int term_failed;
    double own; /* stands for this task's ENVBLOCK in round 3 */
};

/* env[0..n-1] are alive, env[n-1] is the newest. */
static void verify(struct worker *w, struct envblock **env, int n)
{
    struct envblock *found = NULL;
    int reason = 0;
    int i;

    if (irxmod_init_call(&mods, "FINDENVB", &found, &reason) != 0 ||
        found != env[n - 1])
    {
        w->find_failed++;
    }
    for (i = 0; i < n; i++)
    {
        struct envblock *chek = env[i];

        if (irxmod_init_call(&mods, "CHEKENVB", &chek, &reason) != 0)
        {
            w->chek_failed++;
        }
    }
}

static int churn(void *arg1, void *arg2)
{
    struct worker *w = arg1;
    struct envblock *env[DEPTH];
    int k;

    (void)arg2;
    for (k = 0; k < w->iterations; k++)
    {
        int n = 0;
        int reason = 0;
        int i;

        for (i = 0; i < DEPTH; i++)
        {
            struct envblock *e = NULL;

            if (irxmod_new(&mods, &e, &reason) != 0)
            {
                w->init_failed++;
                continue;
            }
            env[n++] = e;
            w->created++;
        }

        /* Terminate from the newest and from the oldest in turn, so
         * that the free slots are not handed out in one order only. */
        while (n > 0)
        {
            struct envblock *e;

            verify(w, env, n);
            if ((k & 1) != 0)
            {
                e = env[0];
                memmove(env, env + 1, (size_t)(n - 1) * sizeof(env[0]));
            }
            else
            {
                e = env[n - 1];
            }
            n--;
            if (irxmod_term(&mods, e) != 0)
            {
                w->term_failed++;
            }
        }

        if (w->init_failed + w->find_failed + w->chek_failed +
                w->term_failed >
            50)
        {
            break;
        }
    }
    return 0;
}

/* Round 3: two tasks in one slot leave one of them without an entry. */
static int table_churn(void *arg1, void *arg2)
{
    struct worker *w = arg1;
    void *tcb = *(void **)0x21C; /* PSATOLD */
    int k;

    (void)arg2;
    for (k = 0; k < w->iterations; k++)
    {
        uint32_t token = 0;
        irxanchr_entry_t *slot;

        if (irx_anchor_alloc_slot(&w->own, tcb, 0, &token) !=
            IRX_ANCHOR_RC_OK)
        {
            w->init_failed++;
            continue;
        }
        w->created++;
        slot = irx_anchor_find_by_envblock(&w->own);
        if (slot == NULL || slot->token != token ||
            slot->tcb_ptr != (uint32_t)tcb)
        {
            w->find_failed++;
        }
        if (irx_anchor_free_slot(&w->own) != IRX_ANCHOR_RC_OK)
        {
            w->term_failed++;
        }
        irx_anchor_release_handle(); /* the hold alloc_slot kept */
    }
    return 0;
}

static void round_of_tasks(const char *name, int (*work)(void *, void *),
                           int iterations, int per_iteration)
{
    static struct worker worker[TASKS];
    CTHDTASK *task[TASKS];
    struct worker sum;
    int started = 0;
    char msg[80];
    int i;

    memset(worker, 0, sizeof(worker));
    memset(&sum, 0, sizeof(sum));

    for (i = 0; i < TASKS; i++)
    {
        worker[i].iterations = iterations;
        task[i] = cthread_create_ex((void *)work, &worker[i], NULL, 32 * 1024);
        if (task[i] != NULL)
        {
            started++;
        }
    }
    for (i = 0; i < TASKS; i++)
    {
        if (task[i] == NULL)
        {
            continue;
        }
        cthread_wait(&task[i]->termecb);
        if (task[i]->rc != 0)
        {
            worker[i].term_failed++;
        }
        cthread_delete(&task[i]);

        sum.created += worker[i].created;
        sum.init_failed += worker[i].init_failed;
        sum.find_failed += worker[i].find_failed;
        sum.chek_failed += worker[i].chek_failed;
        sum.term_failed += worker[i].term_failed;
    }

    printf("RESULT %-7s tasks=%d environments=%d init=%d find=%d chek=%d "
           "term=%d (failures)\n",
           name, started, sum.created, sum.init_failed, sum.find_failed,
           sum.chek_failed, sum.term_failed);

    sprintf(msg, "%s: %d tasks ran", name, TASKS);
    CHECK(started == TASKS, msg);
    sprintf(msg, "%s: every IRXINIT works", name);
    CHECK(sum.init_failed == 0 &&
              sum.created == TASKS * per_iteration * iterations,
          msg);
    sprintf(msg, "%s: every task finds its own environments", name);
    CHECK(sum.find_failed == 0 && sum.chek_failed == 0, msg);
    sprintf(msg, "%s: every IRXTERM ends with RC 0", name);
    CHECK(sum.term_failed == 0, msg);
}

int main(int argc, char **argv)
{
    static struct envblock *held[HELD];
    int iterations = argc > 1 ? atoi(argv[1]) : 0;
    int reason = 0;
    int n = 0;
    int i;
    int term_failed = 0;

    /* The test runner passes 0 (batch) or 1 (TSO). */
    if (iterations < 2)
    {
        iterations = ITERATIONS;
    }

    printf("=== TSTCONC: environments from several tasks (#217) ===\n");

    if (!irxmod_load(&mods))
    {
        printf("  FAIL: IRXINIT, IRXEXEC or IRXTERM cannot be loaded\n");
        return 1;
    }

    for (i = 0; i < HELD; i++)
    {
        if (irxmod_new(&mods, &held[n], &reason) == 0)
        {
            n++;
        }
    }
    CHECK(n == HELD, "the main task holds its share of the table");
    round_of_tasks("held", churn, iterations, DEPTH);
    for (i = 0; i < n; i++)
    {
        if (irxmod_term(&mods, held[i]) != 0)
        {
            term_failed++;
        }
    }
    CHECK(term_failed == 0, "the held environments end with RC 0");

    round_of_tasks("unheld", churn, iterations, DEPTH);

    /* Keep the table in place: the round is about the slots. */
    irxanchr_header_t *hdr;
    CHECK(irx_anchor_get_handle(&hdr) == IRX_ANCHOR_RC_OK, "table held");
    round_of_tasks("table", table_churn, iterations * TABLE_FACTOR, 1);
    irx_anchor_release_handle();

    printf("=== %d checks, %d failed ===\n", tests_run, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
