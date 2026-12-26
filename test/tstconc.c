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
/*  Last, one task terminates an environment another task created.    */
/*  A LOAD belongs to the task that issued it, so this IRXTERM must   */
/*  not DELETE anything: it would take away the LOADs of the          */
/*  terminating task's own environment, of IRXANCHR and of the        */
/*  replaceable routines.                                             */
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
#include "irxsvc.h"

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
            slot->tcb_ptr != (uint32_t)(unsigned long)tcb)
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

/* ---------------------------------------------------------------- */
/*  IRXTERM from another task                                        */
/* ---------------------------------------------------------------- */

/* IRXANCHR and the replaceable routines an IRXINIT LOADs. */
enum
{
    MODULES = 5,
    MAX_HOLDS = 100
};

struct foreign
{
    struct envblock *x; /* created by the main task */
    char name[MODULES][9];
    int names;
    int before[MODULES]; /* LOADs of the subtask, with y alive */
    int after[MODULES];  /* after it terminated x */
    int left[MODULES];   /* after it terminated y */
    int new_rc;
    int term_x_rc;
    int found_y;
    int say_rc;
    int term_y_rc;
};

/* The LOADs of name this task holds: DELETE until it is refused, then
 * take them again.  The main task holds the module all along, so it
 * stays where it is. */
static int holds(const char *name)
{
    int n = 0;
    int i;

    while (n < MAX_HOLDS && irx_svc_delete(name) == 0)
    {
        n++;
    }
    for (i = 0; i < n; i++)
    {
        (void)irx_svc_load(name);
    }
    return n;
}

static void add_name(struct foreign *f, const unsigned char slot[8])
{
    int n = 8;

    while (n > 0 && slot[n - 1] == ' ')
    {
        n--;
    }
    if (n > 0)
    {
        memcpy(f->name[f->names], slot, (size_t)n);
        f->name[f->names][n] = '\0';
        f->names++;
    }
}

/* What IRXINIT LOADed for env, from its own MODNAMET. */
static void module_names(struct foreign *f, const struct envblock *env)
{
    const struct parmblock *pb = env->envblock_parmblock;
    const struct modnamet *mnt = pb->parmblock_modnamet;

    strcpy(f->name[0], "IRXANCHR");
    f->names = 1;
    add_name(f, mnt->modnamet_iorout);
    add_name(f, mnt->modnamet_exrout);
    add_name(f, mnt->modnamet_idrout);
    add_name(f, mnt->modnamet_msgidrt);
}

static int foreign_task(void *arg1, void *arg2)
{
    static const char *const s_say[] = {"say 'TSTCONC: exec in Y'", NULL};
    static struct irxmod_exec_source source;
    struct foreign *f = arg1;
    struct envblock *y = NULL;
    struct envblock *found = NULL;
    int reason = 0;
    int i;

    (void)arg2;
    f->new_rc = irxmod_new(&mods, &y, &reason);
    if (f->new_rc != 0)
    {
        return 0;
    }
    for (i = 0; i < f->names; i++)
    {
        f->before[i] = holds(f->name[i]);
    }
    f->term_x_rc = irxmod_term(&mods, f->x);
    for (i = 0; i < f->names; i++)
    {
        f->after[i] = holds(f->name[i]);
    }

    f->found_y = irxmod_init_call(&mods, "FINDENVB", &found, &reason) == 0 &&
                 found == y;
    irxmod_source(&source, s_say);
    f->say_rc = irxmod_exec(&mods, y, &source.blk);
    f->term_y_rc = irxmod_term(&mods, y);
    for (i = 0; i < f->names; i++)
    {
        f->left[i] = holds(f->name[i]);
    }
    return 0;
}

static void foreign_term(void)
{
    static struct foreign f;
    struct envblock *z = NULL;
    struct envblock *found = NULL;
    CTHDTASK *task;
    int reason = 0;
    int held = 0;
    int kept = 1;
    int given_back = 1;
    int i;

    printf("--- IRXTERM from another task\n");
    if (irxmod_new(&mods, &f.x, &reason) != 0)
    {
        CHECK(0, "foreign: environment X in the main task");
        return;
    }
    module_names(&f, f.x);
    for (i = 0; i < f.names; i++)
    {
        (void)irx_svc_load(f.name[i]);
    }

    task = cthread_create_ex((void *)foreign_task, &f, NULL, 64 * 1024);
    CHECK(task != NULL, "foreign: the subtask runs");
    if (task == NULL)
    {
        return;
    }
    cthread_wait(&task->termecb);
    CHECK(task->rc == 0, "foreign: and ends normally");
    cthread_delete(&task);

    CHECK(f.new_rc == 0, "foreign: environment Y in the subtask");
    CHECK(f.term_x_rc == 0, "foreign: IRXTERM of X in the subtask ends with RC 0");
    for (i = 0; i < f.names; i++)
    {
        printf("RESULT foreign %-8s holds of the subtask: %d, after X %d, "
               "after Y %d\n",
               f.name[i], f.before[i], f.after[i], f.left[i]);
        held += f.before[i] > 0;
        kept &= f.after[i] == f.before[i];
        given_back &= f.left[i] == 0;
    }
    CHECK(f.names > 1 && held == f.names,
          "foreign: Y holds IRXANCHR and its routines");
    CHECK(kept, "foreign: IRXTERM of X takes none of them away");
    CHECK(f.found_y, "foreign: FINDENVB still returns Y");
    CHECK(f.say_rc == 0, "foreign: an exec with SAY runs in Y");
    CHECK(f.term_y_rc == 0, "foreign: IRXTERM of Y ends with RC 0");
    CHECK(given_back, "foreign: and gives the LOADs of Y back");

    CHECK(irxmod_new(&mods, &z, &reason) == 0 &&
              irxmod_init_call(&mods, "FINDENVB", &found, &reason) == 0 &&
              found == z,
          "foreign: a new environment works in the main task");
    if (z != NULL)
    {
        CHECK(irxmod_term(&mods, z) == 0, "foreign: and ends with RC 0");
    }
    for (i = 0; i < f.names; i++)
    {
        (void)irx_svc_delete(f.name[i]);
    }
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

    snprintf(msg, sizeof(msg), "%s: %d tasks ran", name, TASKS);
    CHECK(started == TASKS, msg);
    snprintf(msg, sizeof(msg), "%s: every IRXINIT works", name);
    CHECK(sum.init_failed == 0 &&
              sum.created == TASKS * per_iteration * iterations,
          msg);
    snprintf(msg, sizeof(msg), "%s: every task finds its own environments", name);
    CHECK(sum.find_failed == 0 && sum.chek_failed == 0, msg);
    snprintf(msg, sizeof(msg), "%s: every IRXTERM ends with RC 0", name);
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

    /* Last: X's LOAD of IRXANCHR stays with the main task. */
    foreign_term();

    printf("=== %d checks, %d failed ===\n", tests_run, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
