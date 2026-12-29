/* ------------------------------------------------------------------ */
/*  tstdo.c - DO loops: the header (rekx370#368), LEAVE and ITERATE   */
/*                                                                    */
/*  SC28-1883-0 pages 35-38: TO, BY and FOR stand in any order; they  */
/*  are evaluated once, before the control variable gets its initial  */
/*  value; each pass tests TO, FOR and WHILE, runs the body, tests    */
/*  UNTIL and only then adds BY; WHILE and UNTIL may follow every     */
/*  form of repetitor.                                                */
/*                                                                    */
/*  SC28-1883-0 pages 44-45: LEAVE and ITERATE act on a repetitive    */
/*  loop, never on a simple DO.  A name is the control variable of an  */
/*  active loop, the innermost one if several use it.  The loops of    */
/*  the caller are not active in a routine (rekx370#369, #374, #354). */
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

static int capture_io(int function, lstr_t *data, struct envblock *envblock)
{
    (void)envblock;
    if (function == RXFWRITE && data != NULL && lstr_data(data) != NULL)
    {
        int n = (int)lstr_len(data);
        if (g_cap_len + n + 1 < CAPBUF_SIZE)
        {
            memcpy(g_cap + g_cap_len, lstr_data(data), (size_t)n);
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

/* Both paths print exactly expected and then end with an error. */
static void fails(struct envblock *env, const char *src, const char *expected,
                  const char *tag)
{
    struct irx_wkblk_int *wk =
        (struct irx_wkblk_int *)env->envblock_workblok_ext;

    for (int path = PATH_TW; path <= PATH_BC; path++)
    {
        int exit_rc = 0;
        int rc;
        int ok;
        char label[160];

        cap_reset();
        wk->wkbi_use_bytecode = path;
        rc = irx_exec_run(src, (int)strlen(src), NULL, 0, &exit_rc, env);
        wk->wkbi_use_bytecode = 0;

        ok = rc != 0 && strcmp(g_cap, expected) == 0;
        snprintf(label, sizeof(label), "%s error: %s",
                 path == PATH_BC ? "bc" : "tw", tag);
        CHECK(ok, label);
        if (!ok)
        {
            printf("    rc=%d\n", rc);
            printf("    expected:[%s]\n", expected);
            printf("    got:     [%s]\n", g_cap);
        }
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

static void test_named(struct envblock *env)
{
    printf("\n[LEAVE and ITERATE with a control variable]\n");

    both(env,
         "do i=1 to 3\n  do j=1 to 3\n    if j=2 then leave i\n    say i j\n"
         "  end\nend\nsay 'z' i j",
         "1 1\nz 1 2\n", "LEAVE the outer loop");
    both(env,
         "do i=1 to 2\n  do j=1 to 3\n    if j=2 then leave j\n    say i j\n"
         "  end\nend\nsay 'z' i j",
         "1 1\n2 1\nz 3 2\n", "LEAVE the inner loop by name");
    both(env,
         "do i=1 to 3\n  do j=1 to 3\n    if j=2 then iterate i\n"
         "    say i j\n  end\n  say 'not here'\nend\nsay 'z' i j",
         "1 1\n2 1\n3 1\nz 4 2\n", "ITERATE the outer loop");
    both(env,
         "do i=1 to 2\n  do j=1 to 3\n    if j=2 then iterate j\n"
         "    say i j\n  end\nend\nsay 'z' i j",
         "1 1\n1 3\n2 1\n2 3\nz 3 4\n", "ITERATE the inner loop by name");
    both(env,
         "do i=1 to 3\n  do j=1 to 3\n    select\n"
         "      when j=2 then iterate i\n      when i=3 then leave i\n"
         "      when 1 then say i j\n    end\n  end\nend\nsay 'z' i j",
         "1 1\n2 1\nz 3 1\n", "out of a SELECT");
    both(env,
         "do i=1 to 4\n  do j=1 to 3\n    if j=2 then do\n"
         "      if i<3 then do\n        say 'it'\n        iterate i\n"
         "      end\n      say 'lv'\n      leave i\n    end\n    say i j\n"
         "  end\nend\nsay 'z' i j",
         "1 1\nit\n2 1\nit\n3 1\nlv\nz 3 2\n", "out of simple DO groups");
    both(env,
         "do Idx=1 to 3\n  if idx=2 then leave IDX\n  say idx\nend\n"
         "say 'z' idx",
         "1\nz 2\n", "the name in another case");
    both(env,
         "do i=1 to 3\n  do forever\n    leave i\n  end\nend\nsay 'z' i",
         "z 1\n", "past a loop without a control variable");
    both(env,
         "do i=1 to 3\n  do 2\n    iterate i\n  end\n  say 'not here'\nend\n"
         "say 'z' i",
         "z 4\n", "ITERATE past a counted loop");
    both(env,
         "n=0\ndo i=1 to 2\n  do i=1 to 3\n    if i=2 then leave i\n"
         "    say i\n  end\n  n=n+1\n  if n>2 then leave\nend\nsay 'z' i n",
         "1\nz 3 1\n", "LEAVE picks the inner of two loops on i");
    both(env,
         "do i=1 to 2\n  do i=1 to 3\n    if i=2 then iterate i\n"
         "    say i\n  end\n  say 'o'\n  leave\nend",
         "1\n3\no\n", "ITERATE picks the inner of two loops on i");
    both(env,
         "do a.1=1 to 3\n  do j=1 to 2\n    if a.1=2 then iterate a.1\n"
         "    if a.1=3 then leave a.1\n    say a.1 j\n  end\nend\n"
         "say 'z' a.1",
         "1 1\n1 2\nz 3\n", "a compound control variable");

    /* The two names differ in their last character only. */
    both(env,
         "do abcdefghijklmnopqrstuvwxyzabcdefghijklmn1=1 to 2\n"
         "  do abcdefghijklmnopqrstuvwxyzabcdefghijklmn2=1 to 2\n"
         "    leave abcdefghijklmnopqrstuvwxyzabcdefghijklmn1\n"
         "  end\n  say 'not here'\nend\nsay 'z'",
         "z\n", "long names are told apart");
    fails(env,
          "do abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijklmnop1=1 to 2\n"
          "  say 'b'\n"
          "  leave abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijklmnop2\n"
          "end\nsay 'n'",
          "b\n", "a name of 69 characters, other last character");

    loop(env, "do i=1 to 9 while x<2", "  iterate i\n", "2 3\n");
    loop(env, "do i=1 to 9 until x=3", "  iterate i\n", "3 3\n");
    loop(env, "do i=1 for 3", "  iterate i\n", "3 4\n");
    loop(env, "do i=1 by 2 for 3 while x<9", "  iterate i\n", "3 7\n");
    loop(env, "do i=1 to 5 while x<9", "  if x=2 then leave i\n", "2 2\n");
    loop(env, "do i=1 to 5 until x=9", "  if x=2 then leave i\n", "2 2\n");
    loop(env, "do i=1 for 5", "  if x=2 then leave i\n", "2 2\n");

    both(env,
         "do i=1 to 3\n  do j=1 to 3\n    if j=2 then iterate,\n      i\n"
         "    say i j\n  end\nend\nsay 'z' i",
         "1 1\n2 1\n3 1\nz 4\n", "ITERATE continued before the name");
    both(env,
         "do i=1 to 3\n  do j=1 to 3\n    if j=2 then leave,\n      i\n"
         "    say i j\n  end\nend\nsay 'z' i",
         "1 1\nz 1\n", "LEAVE continued before the name");

    both(env,
         "do i=1 to 2\n  call sub\n  say 'back' i\nend\nexit\nsub: procedure\n"
         "  do j=1 to 3\n    if j=2 then leave j\n  end\n  return",
         "back 1\nback 2\n", "a routine leaves its own loop");
}

static void test_simple_group(struct envblock *env)
{
    printf("\n[a simple DO is not a loop]\n");

    both(env,
         "do i=1 to 3\n  if i=2 then do\n    leave\n  end\n  say i\nend\n"
         "say 'z'",
         "1\nz\n", "LEAVE in a group behind THEN");
    both(env,
         "do i=1 to 3\n  if i=2 then do\n    iterate\n  end\n  say i\nend\n"
         "say 'z'",
         "1\n3\nz\n", "ITERATE in a group behind THEN");
    both(env,
         "do i=1 to 3\n  do\n    do\n      if i=2 then leave i\n    end\n"
         "  end\n  say i\nend\nsay 'z'",
         "1\nz\n", "LEAVE by name in two groups");
    fails(env, "do\n  say 'a'\n  leave\n  say 'b'\nend\nsay 'z'", "a\n",
          "LEAVE in a group without a loop");
    fails(env, "do\n  say 'a'\n  iterate\n  say 'b'\nend\nsay 'z'", "a\n",
          "ITERATE in a group without a loop");
    fails(env, "select\n  when 1 then leave\nend\nsay 'z'", "",
          "LEAVE in a SELECT without a loop");
    fails(env, "select\n  when 1 then iterate\nend\nsay 'z'", "",
          "ITERATE in a SELECT without a loop");
}

/* The body of a loop with the control variable i prints b and then runs
 * the clause, which has to fail. */
static void bad_target(struct envblock *env, const char *clause)
{
    char src[256];

    snprintf(src, sizeof(src), "do i=1 to 3\n  say 'b'\n  %s\nend\nsay 'n'",
             clause);
    fails(env, src, "b\n", clause);
}

static void test_bad_targets(struct envblock *env)
{
    printf("\n[no active loop for LEAVE and ITERATE]\n");

    bad_target(env, "leave q");
    bad_target(env, "iterate q");
    bad_target(env, "leave 5");
    bad_target(env, "iterate 5");
    bad_target(env, "leave 'I'");
    bad_target(env, "iterate 'I'");
    bad_target(env, "leave i j");
    bad_target(env, "iterate i j");
    bad_target(env, "select; when 1 then leave q; end");

    fails(env, "lbl:\ndo i=1 to 3\n  say 'b'\n  leave lbl\nend\nsay 'n'",
          "b\n", "LEAVE with the label of a loop");
    fails(env, "lbl:\ndo i=1 to 3\n  say 'b'\n  iterate lbl\nend\nsay 'n'",
          "b\n", "ITERATE with the label of a loop");
    fails(env, "k=1\ndo a.1=1 to 2\n  say 'b'\n  leave a.k\nend\nsay 'n'",
          "b\n", "no substitution in a compound name");
    fails(env, "do 3\n  say 'b'\n  leave i\nend\nsay 'n'", "b\n",
          "a counted loop has no name");
    fails(env,
          "do i=1 to 1\nend\ndo j=1 to 1\n  say 'b'\n  leave i\nend\nsay 'n'",
          "b\n", "a loop that has ended");

    /* The loops of the caller are not active in a routine. */
    fails(env,
          "do i=1 to 2\n  call s\nend\nsay 'after' i\nexit\ns: procedure\n"
          "leave",
          "", "LEAVE in a routine without a loop");
    fails(env,
          "do i=1 to 2\n  call s\nend\nsay 'after' i\nexit\ns:\n  say 'b'\n"
          "  leave i",
          "b\n", "LEAVE the loop of the caller");
    fails(env,
          "do i=1 to 2\n  call s\nend\nsay 'after' i\nexit\ns:\n  say 'b'\n"
          "  iterate i",
          "b\n", "ITERATE the loop of the caller");
    fails(env,
          "do i=1 to 2\n  call s\nend\nsay 'after' i\nexit\ns:\n"
          "  do j=1 to 2\n    say 'b'\n    iterate i\n  end\n  return",
          "b\n", "from a loop of the routine to one of the caller");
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

    printf("=== DO loops (rekx370#368, #369) ===\n");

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
    test_named(env);
    test_simple_group(env);
    test_bad_targets(env);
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
