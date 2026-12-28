/* ------------------------------------------------------------------ */
/*  tstdo.c - the header of a DO (rekx370#368)                        */
/*                                                                    */
/*  SC28-1883-0 pages 35-38: TO, BY and FOR stand in any order; they  */
/*  are evaluated once, before the control variable gets its initial  */
/*  value; each pass tests TO, FOR and WHILE, runs the body, tests    */
/*  UNTIL and only then adds BY; WHILE and UNTIL may follow every     */
/*  form of repetitor.                                                */
/*                                                                    */
/*  Every case runs on the bytecode path, without a fallback, and on  */
/*  the token walk, and both must print exactly the expected lines.   */
/*                                                                    */
/*  A body that could run for ever leaves at x>20, or fills the       */
/*  output buffer, so that a defect fails the test instead of         */
/*  hanging it.                                                       */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <stdio.h>
#include <string.h>

#include "irx.h"
#include "irxexec.h"
#include "irxfunc.h"
#include "irxwkblk.h"

#ifndef __MVS__
void *_simulated_ectenvbk = NULL;
#endif

static int tests_run = 0;
static int tests_passed = 0;
static int tests_failed = 0;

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
/*  Output capture                                                    */
/* ------------------------------------------------------------------ */

#define CAPBUF_SIZE 512

static char g_cap[CAPBUF_SIZE];
static int g_cap_len = 0;

static void cap_reset(void)
{
    g_cap_len = 0;
    g_cap[0] = '\0';
}

static int capture_io(int function, PLstr data, struct envblock *envblock)
{
    (void)envblock;
    if (function == RXFWRITE && data != NULL && Lpstr(data) != NULL)
    {
        int n = (int)Llen(data);
        if (g_cap_len + n + 1 < CAPBUF_SIZE)
        {
            memcpy(g_cap + g_cap_len, Lpstr(data), (size_t)n);
            g_cap_len += n;
            g_cap[g_cap_len++] = '\n';
            g_cap[g_cap_len] = '\0';
        }
        else
        {
            return 8; /* a loop that does not stop ends the exec */
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/*  Runners                                                           */
/* ------------------------------------------------------------------ */

#define PATH_TW 0
#define PATH_BC 1

/* src ends with RC=0 on the given path and prints exactly expected. */
static void run_exact(struct envblock *env, int path, const char *src,
                      const char *expected, const char *tag)
{
    struct irx_wkblk_int *wk =
        (struct irx_wkblk_int *)env->envblock_workblok_ext;
    int exit_rc = 0;
    int rc;
    int ok;
    char label[160];

    cap_reset();
    wk->wkbi_use_bytecode = path;
    wk->wkbi_bc_exec_count = 0;
    wk->wkbi_bc_fallback_count = 0;
    rc = irx_exec_run(src, (int)strlen(src), NULL, 0, &exit_rc, env);
    wk->wkbi_use_bytecode = 0;

    ok = rc == 0 && exit_rc == 0 && strcmp(g_cap, expected) == 0;
    if (path == PATH_BC)
    {
        ok = ok && wk->wkbi_bc_exec_count > 0 &&
             wk->wkbi_bc_fallback_count == 0;
    }

    snprintf(label, sizeof(label), "%s %s", path == PATH_BC ? "bc" : "tw",
             tag);
    CHECK(ok, label);
    if (!ok)
    {
        printf("    rc=%d exit_rc=%d exec=%d fallback=%d\n", rc, exit_rc,
               wk->wkbi_bc_exec_count, wk->wkbi_bc_fallback_count);
        printf("    expected:[%s]\n", expected);
        printf("    got:     [%s]\n", g_cap);
    }
}

static void both(struct envblock *env, const char *src, const char *expected,
                 const char *tag)
{
    run_exact(env, PATH_BC, src, expected, tag);
    run_exact(env, PATH_TW, src, expected, tag);
}

/* "x=0", the header, a body that counts its passes in x, then tail,
 * and after the loop "say x i". */
static void loop(struct envblock *env, const char *header, const char *tail,
                 const char *expected)
{
    char src[512];

    snprintf(src, sizeof(src),
             "x=0\n%s\n  x=x+1\n  if x>20 then leave\n%send\nsay x i", header,
             tail);
    both(env, src, expected, header);
}

/* Both paths end with an error before anything is printed. */
static void both_fail(struct envblock *env, const char *header)
{
    struct irx_wkblk_int *wk =
        (struct irx_wkblk_int *)env->envblock_workblok_ext;
    char src[256];

    snprintf(src, sizeof(src), "x=0\n%s\n  say 'body'\n  leave\nend\nsay 'n'",
             header);
    for (int path = PATH_TW; path <= PATH_BC; path++)
    {
        int exit_rc = 0;
        int rc;
        char label[160];

        cap_reset();
        wk->wkbi_use_bytecode = path;
        rc = irx_exec_run(src, (int)strlen(src), NULL, 0, &exit_rc, env);
        wk->wkbi_use_bytecode = 0;

        snprintf(label, sizeof(label), "%s error: %s",
                 path == PATH_BC ? "bc" : "tw", header);
        CHECK(rc != 0 && g_cap_len == 0, label);
    }
}

/* ------------------------------------------------------------------ */
/*  Cases                                                             */
/* ------------------------------------------------------------------ */

static void test_conditions(struct envblock *env)
{
    printf("\n[WHILE and UNTIL behind a repetitor]\n");

    loop(env, "do i=1 to 5 while x<2", "", "2 3\n");
    loop(env, "do i=1 to 5 until x=2", "", "2 2\n");
    loop(env, "do 3 while x<1", "", "1 I\n");
    loop(env, "do 3 until x=1", "", "1 I\n");
    loop(env, "do forever while x<2", "", "2 I\n");
    loop(env, "do forever until x=2", "", "2 I\n");
    loop(env, "do i=1 while x<3", "", "3 4\n");
    loop(env, "do i=1 to 5 until i=3", "", "3 3\n");
    loop(env, "do i=1 to 3 while x>0", "", "0 1\n");
    loop(env, "do 3 while x>0", "", "0 I\n");
    loop(env, "do 0 until x=0", "", "0 I\n");
    loop(env, "do 2 while x<9", "", "2 I\n");
    loop(env, "do i=1 to 2 until x=9", "", "2 3\n");
    loop(env, "do while x<2", "", "2 I\n");
    loop(env, "do until x=2", "", "2 I\n");

    /* The example of page 38: UNTIL sees the value before BY. */
    both(env, "do i=1 to 10 by 2 until i>6\n  say i\nend", "1\n3\n5\n7\n",
         "UNTIL before BY");
}

static void test_control_phrases(struct envblock *env)
{
    printf("\n[TO, BY and FOR]\n");

    loop(env, "do i=1 by 2 to 5", "", "3 7\n");
    loop(env, "do i=1 for 2", "", "2 3\n");
    loop(env, "do i=1 to 5 for 2", "", "2 3\n");
    loop(env, "do i=1 to 3 by 2", "", "2 5\n");
    loop(env, "do i=1 for 3 to 10 by 2", "", "3 7\n");
    loop(env, "do i=1 by 3 for 2", "", "2 7\n");
    loop(env, "do i=5 by -2 to 1", "", "3 -1\n");
    loop(env, "do i=1 to 5 for 0", "", "0 1\n");
    loop(env, "do i=1 to 0", "", "0 1\n");
    loop(env, "do i=1", "  if x=3 then leave\n", "3 3\n");
    loop(env, "do i=1 by 2", "  if x=3 then leave\n", "3 5\n");
    loop(env, "do i=1 to 5 by 0", "  if x>3 then leave\n", "4 1\n");
    loop(env, "do i=1 to 2 by 0.5", "", "3 2.5\n");
    loop(env, "do i=1 to 10", "  i=i+1\n", "5 11\n");

    /* The phrases are evaluated before the variable is set. */
    loop(env, "i=5; do i=1 to i", "", "5 6\n");
    loop(env, "i=5; do i=1 to 3 by i", "", "1 6\n");
    loop(env, "i=5; do i=1 to 10 for i", "", "5 6\n");
    loop(env, "i=2; do i=i to i+2", "", "3 5\n");
    /* ... and only once. */
    loop(env, "n=3; do i=1 to n", "  n=10\n", "3 4\n");
    loop(env, "s=1; do i=1 to 3 by s", "  s=10\n", "3 4\n");

    loop(env, "do 1||1", "", "11 I\n");

    /* A whole number need not be written as plain digits. */
    loop(env, "n='3.0'; do i=1 to 9 for n", "", "3 4\n");
    loop(env, "do i=1 to 5 for 1E0", "", "1 2\n");
    loop(env, "do i=1 for 2.0", "", "2 3\n");
    loop(env, "do i=1 for ' 2 '", "", "2 3\n");
    loop(env, "n='3.0'; do n", "", "3 I\n");
    loop(env, "do 1E1", "", "10 I\n");
    loop(env, "do 2.0", "", "2 I\n");
    loop(env, "do ' 2 '", "", "2 I\n");

    /* The examples of pages 36 and 37.  Those of steps that are no
     * whole numbers are moved to values without a trailing zero, which
     * the arithmetic does not keep (rekx370#267). */
    both(env, "do i=3 to -2 by -1\n  say i\nend", "3\n2\n1\n0\n-1\n-2\n",
         "a negative step");
    both(env, "n=0\nx=0.1\ndo y=x to x+3.5 by 0.7\n  say y\n  n=n+1\n  if n>9 then leave\nend",
         "0.1\n0.8\n1.5\n2.2\n2.9\n3.6\n", "no whole numbers");
    both(env, "n=0\ndo y=0.1 to 4.3 by 0.7 for 3\n  say y\n  n=n+1\n  if n>9 then leave\nend", "0.1\n0.8\n1.5\n",
         "FOR bounds the loop");

    /* TO, BY, FOR, WHILE and UNTIL can name the control variable. */
    both(env, "do while=1 to 2\n  say while\nend", "1\n2\n",
         "WHILE as the control variable");
    both(env, "do until=1 to 2\n  say until\nend", "1\n2\n",
         "UNTIL as the control variable");
    both(env, "do for=1 for 2\n  say for\nend", "1\n2\n",
         "FOR as the control variable");
}

static void test_iterate_leave(struct envblock *env)
{
    printf("\n[ITERATE and LEAVE]\n");

    /* ITERATE goes on to the UNTIL test. */
    loop(env, "do until x>=2", "  if x=2 then iterate\n", "2 I\n");
    loop(env, "do i=1 to 9 until x=3", "  iterate\n", "3 3\n");
    loop(env, "do 9 until x=2", "  iterate\n", "2 I\n");
    loop(env, "do forever until x=2", "  iterate\n", "2 I\n");
    loop(env, "do forever while x<2", "  iterate\n", "2 I\n");
    loop(env, "do 9 while x<2", "  iterate\n", "2 I\n");
    loop(env, "do i=1 to 9 while x<2", "  iterate\n", "2 3\n");
    loop(env, "do i=1 for 3", "  iterate\n", "3 4\n");
    loop(env, "do i=1 to 3 by 2", "  iterate\n", "2 5\n");

    loop(env, "do i=1 to 5 while x<9", "  if x=2 then leave\n", "2 2\n");
    loop(env, "do i=1 for 5 until x=9", "  if x=2 then leave\n", "2 2\n");
    loop(env, "do 3 until x=9", "  if x=2 then leave\n", "2 I\n");
    loop(env, "do forever while x<9", "  if x=2 then leave\n", "2 I\n");
}

static void test_nested(struct envblock *env)
{
    printf("\n[nested loops]\n");

    both(env,
         "x=0\ndo i=1 to 9 for 2\n  do j=1 to 5 while j<3\n    x=x+1\n"
         "  end\nend\nsay x i j",
         "4 3 3\n", "controlled in controlled");
    both(env,
         "x=0\ndo 2\n  do 9 until x//3=0\n    x=x+1\n  end\nend\nsay x",
         "6\n", "count in count");
    both(env,
         "do i=1 for 2\n  do j=1 for 3 until j=2\n    say i j\n  end\nend",
         "1 1\n1 2\n2 1\n2 2\n", "FOR in FOR");
    both(env,
         "n=0\ndo i=1 to 3\n  do j=1 by 1 while j<=i\n    if j=1 then iterate\n"
         "    n=n+1\n  end\nend\nsay n i j",
         "3 4 4\n", "ITERATE in the inner loop");

    /* A loop in a called routine without PROCEDURE leaves the limit,
     * the step and the counter of the caller's loop alone. */
    both(env,
         "do i=1 to 3\n  call sub\nend\nsay i\nexit\nsub:\n"
         "  do j=1 to 10 by 5\n  end\n  return",
         "4\n", "a loop in a routine");
    both(env,
         "n=0\ndo i=1 to 9 for 2\n  call sub\nend\nsay i n\nexit\nsub:\n"
         "  do j=1 for 5\n    n=n+1\n  end\n  return",
         "3 10\n", "FOR in a routine");

    /* A function in a condition may run loops of its own.  The token
     * walk calls no internal functions. */
    run_exact(env, PATH_BC,
              "x=0\ndo 3 while f()=1\n  x=x+1\nend\nsay x\nexit\nf:\n"
              "  do 5\n  end\n  return 1",
              "3\n", "a loop in a WHILE function behind a count");
    run_exact(env, PATH_BC,
              "x=0\ndo 3 until f()=0\n  x=x+1\nend\nsay x\nexit\nf:\n"
              "  do 5\n  end\n  return 1",
              "3\n", "a loop in an UNTIL function behind a count");
    run_exact(env, PATH_BC,
              "x=0\ndo i=1 to 9 for 3 while f()=1\n  x=x+1\nend\nsay x i\n"
              "exit\nf:\n  do k=1 for 7\n  end\n  return 1",
              "3 4\n", "a loop in a WHILE function behind FOR");
}

static void test_continuation(struct envblock *env)
{
    printf("\n[continuation lines]\n");

    loop(env, "do i=1 to 5,\n while x<2", "", "2 3\n");
    loop(env, "do i=1 to 5,\n until x=2", "", "2 2\n");
    loop(env, "do forever,\n while x<2", "", "2 I\n");
    loop(env, "do forever,\n until x=2", "", "2 I\n");
    loop(env, "do 3,\n while x<1", "", "1 I\n");
    loop(env, "do,\n i=1,\n to 9,\n by 2,\n for 2", "", "2 5\n");
    loop(env, "do while x<9 &,\n x<2", "", "2 I\n");
}

static void test_errors(struct envblock *env)
{
    printf("\n[what is left of a header is an error]\n");

    both_fail(env, "do i=1 to 3 to 4");
    both_fail(env, "do i=1 by 1 by 2");
    both_fail(env, "do i=1 for 1 for 2");
    both_fail(env, "do 3 for 2");
    both_fail(env, "do 3 to 4");
    both_fail(env, "do forever for 2");
    both_fail(env, "do forever 3");
    both_fail(env, "do while x<1 for 2");
    both_fail(env, "do until x=1 while x<2");
    both_fail(env, "do i=1 to 3 while x<1 until x=1");
}

/* ------------------------------------------------------------------ */
/*  main                                                              */
/* ------------------------------------------------------------------ */

int main(void)
{
    struct envblock *env = NULL;
    struct irxexte *exte;
    int rc;

    printf("=== DO header (rekx370#368) ===\n");

    rc = irxinit(NULL, &env);
    if (rc != 0 || env == NULL)
    {
        fprintf(stderr, "tstdo: irxinit failed rc=%d\n", rc);
        return 1;
    }

    exte = (struct irxexte *)env->envblock_irxexte;
    if (exte != NULL)
    {
        exte->io_routine = (void *)capture_io;
    }

    test_conditions(env);
    test_control_phrases(env);
    test_iterate_leave(env);
    test_nested(env);
    test_continuation(env);
    test_errors(env);

    irxterm(env);

    printf("\n--- Results: %d/%d passed", tests_passed, tests_run);
    if (tests_failed > 0)
    {
        printf(", %d FAILED", tests_failed);
    }
    printf(" ---\n");

    return tests_failed > 0 ? 1 : 0;
}
