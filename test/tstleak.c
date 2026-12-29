/* ------------------------------------------------------------------ */
/*  tstleak.c - storage and table behaviour of the production modules */
/*                                                                    */
/*  GitHub #340.  A program that runs many execs in one address space */
/*  calls IRXINIT, IRXEXEC and IRXTERM for each one.  This test does */
/*  the same with the load modules and checks that                    */
/*    - free storage is unchanged afterwards, for far more than the   */
/*      62 environments the table holds at a time, and every IRXTERM  */
/*      ends with RC 0;                                               */
/*    - more than 16384 environments can follow one another (the      */
/*      32768th LOAD without DELETE of a module abends S906);         */
/*    - FINDENVB and CHEKENVB can be called without limit;            */
/*    - with a full table IRXINIT ends with RC 20, reason 24, and     */
/*      leaves nothing behind;                                        */
/*    - a second IRXTERM for one environment ends with RC 20.         */
/*                                                                    */
/*  Every measurement runs twice where it matters: without and with   */
/*  one environment that stays alive.  Without it the last IRXTERM    */
/*  drops IRXANCHR and the next IRXINIT starts with a new table, so   */
/*  only the run with it uses freed slots again.                      */
/*                                                                    */
/*  Free storage is taken with 8 byte resolution by holding every     */
/*  free area of subpool 0 at once.                                   */
/*                                                                    */
/*  PARM: BASE (the parts LEAK, SAY, FULL, TWICE), one part, or MANY  */
/*  with the counts for the run with and without a held environment;   */
/*  anything else runs all parts.  project.toml declares the program   */
/*  three times (TSTLEAK, TSTLOOKP, TSTMANY): all parts together need   */
/*  more CPU time than a job step gets by default.  MVS only.          */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "irx.h"
#include "irxmod.h"
#include "irxwkblk.h"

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

/* ---------------------------------------------------------------- */
/*  Free storage of subpool 0                                        */
/* ---------------------------------------------------------------- */

#define MAX_AREAS 6000

struct area
{
    unsigned addr;
    unsigned len;
};

static struct area areas[MAX_AREAS];

static void *stg_getmain(unsigned lv)
{
    int rc = 0;
    void *r1 = NULL;

    __asm__ volatile("GETMAIN RC,LV=(%2),SP=(%3)\n\t"
                     "LR\t%0,15\n\t"
                     "LR\t%1,1"
                     : "=r"(rc), "=r"(r1)
                     : "r"(lv), "r"(0)
                     : "0", "1", "14", "15");
    return rc ? NULL : r1;
}

static void stg_freemain(void *addr, unsigned lv)
{
    __asm__ volatile("FREEMAIN RC,A=(%0),LV=(%1),SP=(%2)"
                     :
                     : "r"(addr), "r"(lv), "r"(0)
                     : "0", "1", "14", "15", "memory");
}

static unsigned stg_largest(unsigned hi)
{
    unsigned lo = 0;

    while (hi - lo > 8)
    {
        unsigned mid = (lo + (hi - lo) / 2) & ~7u;
        void *p;

        if (mid <= lo)
        {
            break;
        }
        p = stg_getmain(mid);
        if (p != NULL)
        {
            stg_freemain(p, mid);
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

static unsigned free_storage(void)
{
    unsigned hi = 0x01000000u;
    unsigned total = 0;
    int n = 0;
    int i;

    while (n < MAX_AREAS)
    {
        unsigned size = stg_largest(hi);
        void *p;

        if (size < 8 || (p = stg_getmain(size)) == NULL)
        {
            break;
        }
        areas[n].addr = (unsigned)(unsigned long)p;
        areas[n].len = size;
        total += size;
        hi = size + 8;
        n++;
    }
    for (i = n - 1; i >= 0; i--)
    {
        stg_freemain((void *)areas[i].addr, areas[i].len);
    }
    return total;
}

/* ---------------------------------------------------------------- */
/*  One environment                                                  */
/* ---------------------------------------------------------------- */

static struct irxmod mods;
static struct irxmod_exec_source source;

static int errors;

/* The first few failures are shown with their codes. */
static void fail(const char *what, int rc, int reason)
{
    if (errors++ < 3)
    {
        printf("    %s rc=%d reason=%d\n", what, rc, reason);
    }
}

static int quiet_io(int function, void *data, struct envblock *env)
{
    (void)env;
    if ((function == RXFREAD || function == RXFREADP) && data != NULL)
    {
        ((size_t *)data)[1] = 0; /* lstr_t length */
    }
    return 0;
}

static struct envblock *new_env(void)
{
    struct envblock *env = NULL;
    int reason = 0;
    int rc = irxmod_new(&mods, &env, &reason);

    if (rc != 0 || env == NULL)
    {
        fail("IRXINIT", rc, reason);
        return NULL;
    }
    return env;
}

static void end_env(struct envblock *env)
{
    int rc = irxmod_term(&mods, env);

    if (rc != 0)
    {
        fail("IRXTERM", rc, 0);
    }
}

static int exec_rc_expected;

/* IRXINIT, the exec when there is one, IRXTERM. */
static void one_cycle(int run_exec, int own_io)
{
    struct envblock *env = new_env();

    if (env == NULL)
    {
        return;
    }
    if (!own_io)
    {
        ((struct irxexte *)env->envblock_irxexte)->io_routine =
            (void *)quiet_io;
    }
    if (run_exec)
    {
        int rc = irxmod_exec(&mods, env, &source.blk);

        if ((rc == 0) != (exec_rc_expected == 0))
        {
            fail("IRXEXEC", rc, 0);
        }
    }
    end_env(env);
}

/* Warm up, measure, run n cycles, measure again. */
static void measure(const char *name, int run_exec, int own_io, int hold,
                    int n)
{
    struct envblock *held = NULL;
    unsigned before;
    unsigned after;
    char msg[96];
    int i;

    errors = 0;
    if (hold)
    {
        held = new_env();
    }
    for (i = 0; i < 5; i++)
    {
        one_cycle(run_exec, own_io);
    }

    before = free_storage();
    for (i = 0; i < n; i++)
    {
        one_cycle(run_exec, own_io);
        if (errors > 20)
        {
            break;
        }
    }
    after = free_storage();

    printf("RESULT %-8s hold=%d n=%-5d lost=%d errors=%d\n", name, hold, n,
           (int)(before - after), errors);

    if (held != NULL)
    {
        end_env(held);
    }

    snprintf(msg, sizeof(msg),
             "%s, hold=%d: no storage lost over %d environments", name, hold, n);
    CHECK(before == after, msg);
    snprintf(msg, sizeof(msg), "%s, hold=%d: every call ends as expected", name,
             hold);
    CHECK(errors == 0, msg);
}

/* ---------------------------------------------------------------- */
/*  Parts                                                            */
/* ---------------------------------------------------------------- */

static const char *const s_nop[] = {"nop", NULL};
static const char *const s_proc50[] = {"do i = 1 to 50", "  call sub", "end",
                                       "exit", "sub: procedure", "  return",
                                       NULL};
static const char *const s_rec200[] = {"x = down(200)", "exit",
                                       "down: procedure", "  parse arg k",
                                       "  if k <= 0 then return 0",
                                       "  return down(k - 1) + 1", NULL};
static const char *const s_error[] = {"x = 1/0", NULL};
/* The run ends inside a PROCEDURE; INTERPRET (#263) sends the exec to the
 * token walk, which has to give back the routine's variables then (#342). */
static const char *const s_procexit[] = {"interpret 'nop'", "call sub 'a'",
                                         "exit", "sub: procedure",
                                         "  x = 1", "  exit",
                                         NULL};
static const char *const s_say[] = {"say 'TSTLEAK default I/O'", NULL};

enum
{
    LEAK_RUNS = 70, /* more than the table holds */
    MANY_RUNS = 16500,
    MANY_NO_HOLD = 300,
    FIND_RUNS = 33000,
    TABLE_SLOTS = 62,
    FULL_LIMIT = 70,
    FULL_RETRIES = 20
};

static void part_leak(void)
{
    static const struct
    {
        const char *name;
        const char *const *lines;
        int exec_rc;
    } scripts[] = {
        {"nop", s_nop, 0},
        {"proc50", s_proc50, 0},
        {"rec200", s_rec200, 0},
        {"error", s_error, 1},
        {"procexit", s_procexit, 0},
    };

    int i;
    int hold;

    printf("--- storage per environment\n");
    for (i = 0; i < (int)(sizeof(scripts) / sizeof(scripts[0])); i++)
    {
        irxmod_source(&source, scripts[i].lines);
        exec_rc_expected = scripts[i].exec_rc;
        for (hold = 0; hold <= 1; hold++)
        {
            measure(scripts[i].name, 1, 0, hold, LEAK_RUNS);
        }
    }
}

/* The default I/O routine keeps a DCB and a buffer per environment. */
static void part_say(void)
{
    printf("--- storage with the default I/O routine\n");
    irxmod_source(&source, s_say);
    exec_rc_expected = 0;
    measure("say", 1, 1, 0, LEAK_RUNS);
    measure("say", 1, 1, 1, LEAK_RUNS);
}

static void part_many(int runs, int runs_no_hold)
{
    printf("--- many environments one after the other\n");
    measure("many", 0, 0, 1, runs);
    measure("many", 0, 0, 0, runs_no_hold);
}

static void part_find(void)
{
    struct envblock *env;
    unsigned before = 0;
    unsigned after;
    int i;
    int reason = 0;

    printf("--- FINDENVB and CHEKENVB, %d calls each\n", FIND_RUNS);
    errors = 0;
    env = new_env();
    if (env == NULL)
    {
        CHECK(0, "find: environment");
        return;
    }
    before = free_storage();
    for (i = 0; i < FIND_RUNS + 5 && errors == 0; i++)
    {
        struct envblock *found = NULL;
        struct envblock *chek = env;
        int rc;

        if (i == 5)
        {
            before = free_storage();
        }
        rc = irxmod_init_call(&mods, "FINDENVB", &found, &reason);
        if (rc != 0 || found != env)
        {
            fail("FINDENVB", rc, reason);
        }
        rc = irxmod_init_call(&mods, "CHEKENVB", &chek, &reason);
        if (rc != 0)
        {
            fail("CHEKENVB", rc, reason);
        }
    }
    after = free_storage();
    printf("RESULT find     calls=%d lost=%d errors=%d\n", i,
           (int)(before - after), errors);
    CHECK(errors == 0, "FINDENVB and CHEKENVB find the environment");
    CHECK(before == after, "no storage lost");
    end_env(env);
}

static void part_full(void)
{
    static struct envblock *env[FULL_LIMIT];
    struct envblock *extra = NULL;
    unsigned before;
    unsigned after;
    int n = 0;
    int rc = 0;
    int reason = 0;
    int i;
    int rejected = 0;

    printf("--- full table\n");
    errors = 0;

    while (n < FULL_LIMIT)
    {
        rc = irxmod_new(&mods, &env[n], &reason);
        if (rc != 0)
        {
            break;
        }
        n++;
    }
    printf("RESULT full     alive=%d next rc=%d reason=%d\n", n, rc, reason);
    CHECK(n == TABLE_SLOTS, "62 environments can be alive at a time");
    CHECK(rc == 20 && reason == 24,
          "the next one is rejected with RC 20, reason 24");

    before = free_storage();
    for (i = 0; i < FULL_RETRIES; i++)
    {
        if (irxmod_new(&mods, &extra, &reason) != 0)
        {
            rejected++;
        }
        else if (n < FULL_LIMIT)
        {
            env[n++] = extra;
        }
    }
    after = free_storage();
    printf("RESULT full     rejected=%d lost=%d\n", rejected,
           (int)(before - after));
    CHECK(rejected == FULL_RETRIES, "every further one is rejected");
    CHECK(before == after, "a rejected IRXINIT leaves nothing behind");

    if (n > 0)
    {
        end_env(env[0]);
        env[0] = new_env();
        CHECK(env[0] != NULL, "after one IRXTERM a new one works");
    }

    for (i = 0; i < n; i++)
    {
        if (env[i] != NULL)
        {
            end_env(env[i]);
        }
    }
    CHECK(errors == 0, "every IRXTERM ends with RC 0");
}

static void part_twice(void)
{
    struct envblock *held;
    struct envblock *env;
    unsigned before = 0;
    unsigned after;
    int i;
    int rc = 0;
    int bad = 0;

    printf("--- second IRXTERM for one environment\n");
    errors = 0;
    held = new_env();
    for (i = 0; i < 6; i++)
    {
        if (i == 1)
        {
            before = free_storage();
        }
        env = new_env();
        if (env == NULL)
        {
            break;
        }
        end_env(env);
        rc = irxmod_term(&mods, env);
        if (rc != 20)
        {
            bad++;
        }
    }
    after = free_storage();
    printf("RESULT twice    lost=%d second rc=%d\n", (int)(before - after),
           rc);
    CHECK(bad == 0, "a second IRXTERM ends with RC 20");
    CHECK(before == after, "and frees nothing twice");
    if (held != NULL)
    {
        end_env(held);
    }
    CHECK(errors == 0, "every first IRXTERM ends with RC 0");
}

/* ---------------------------------------------------------------- */

/* Held so that the cycles do not fetch them from the library each
 * time.  IRXANCHR is deliberately not among them. */
static void hold_modules(void)
{
    static const char *const names[] = {"IRXPARMS", "IRXTSPRM", "IRXUID",
                                        "IRXMSGID", "IRXINOUT", "IRXIOTSO",
                                        "IRXLDTSO"};
    int i;

    for (i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
    {
        unsigned int size = 0;
        char ac = 0;

        (void)__load(NULL, names[i], &size, &ac);
    }
}

int main(int argc, char **argv)
{
    const char *part = argc > 1 ? argv[1] : "";
    int all = !isalpha((unsigned char)part[0]);
    int base = all || strcmp(part, "BASE") == 0;
    int runs = argc > 2 ? atoi(argv[2]) : MANY_RUNS;
    int runs_no_hold = argc > 3 ? atoi(argv[3]) : MANY_NO_HOLD;

    printf("=== TSTLEAK: production modules, storage and table (#340) ===\n");

    if (!irxmod_load(&mods))
    {
        printf("  FAIL: IRXINIT, IRXEXEC or IRXTERM cannot be loaded\n");
        return 1;
    }
    hold_modules();

    if (base || strcmp(part, "LEAK") == 0)
    {
        part_leak();
    }
    if (base || strcmp(part, "SAY") == 0)
    {
        part_say();
    }
    if (base || strcmp(part, "FULL") == 0)
    {
        part_full();
    }
    if (base || strcmp(part, "TWICE") == 0)
    {
        part_twice();
    }
    if (all || strcmp(part, "FIND") == 0)
    {
        part_find();
    }
    if (all || strcmp(part, "MANY") == 0)
    {
        part_many(runs, runs_no_hold);
    }

    printf("=== %d checks, %d failed ===\n", tests_run, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
