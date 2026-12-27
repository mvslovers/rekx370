/* ------------------------------------------------------------------ */
/*  tstbsig.c - WP-BC-07 PR A: SIGNAL label / SIGNAL VALUE equivalence */
/*                                                                    */
/*  Covers AC 1 (label table via existing sym/label_pc), AC 2         */
/*  (SIGNAL label), AC 3 (SIGNAL VALUE), AC 10 (equivalence tests),   */
/*  AC 11 (existing suites still pass — verified by running all tests).*/
/*                                                                    */
/*  Scope: unconditional SIGNAL only.  ON/OFF and condition traps are  */
/*  WP-BC-07 PR B.                                                    */
/*                                                                    */
/*  Cross-compile build (Linux/gcc):                                  */
/*    LSTR="-I contrib/lstring370-0.1.0-dev/include"                  */
/*    LSRC="../lstring370/src/lstr#cor.c ../lstring370/src/lstr#cvt.c  */
/*          ../lstring370/src/lstr#fmt.c  ../lstring370/src/lstr#srch.c */
/*          ../lstring370/src/lstr#sub.c  ../lstring370/src/lstr#wrd.c  */
/*          ../lstring370/src/lstr#xlt.c"                              */
/*    gcc -I include $LSTR -Wall -Wextra -std=gnu99 \                 */
/*        -o /tmp/tstbsig test/mvs/tstbsig.c \                        */
/*        src/irx#init.c  src/irx#term.c  src/irx#stor.c \           */
/*        src/irx#anch.c  src/irx#env.c   src/irx#uid.c  \           */
/*        src/irx#msid.c  src/irx#cond.c  src/irx#bif.c  \           */
/*        src/irx#bifs.c  src/irx#io.c    src/irx#lstr.c \           */
/*        src/irx#tokn.c  src/irx#vpol.c  src/irx#pars.c \           */
/*        src/irx#ctrl.c  src/irx#exec.c  src/irx#arith.c \          */
/*        src/irx#bcom.c  src/irx#bvm.c   src/irx#bctl.c  $LSRC      */
/*        && /tmp/tstbsig                                              */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <stdio.h>
#include <string.h>

#include "irx.h"
#include "irxbops.h"
#include "irxbvm.h"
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

#define CAPBUF_SIZE 4096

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
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/*  equiv: run via token-walk + bytecode, check SAY output matches.   */
/* ------------------------------------------------------------------ */

static int equiv(struct envblock *env, const char *src, const char *tag)
{
    struct irx_wkblk_int *wk;
    int src_len = (int)strlen(src);
    int rc;
    int exit_rc = 0;
    char tw_out[CAPBUF_SIZE];
    char bc_out[CAPBUF_SIZE];
    char label[128];

    wk = (struct irx_wkblk_int *)env->envblock_workblok_ext;
    if (wk == NULL)
    {
        printf("  FAIL: %s - no work block\n", tag);
        tests_run++;
        tests_failed++;
        return 0;
    }

    cap_reset();
    wk->wkbi_use_bytecode = 0;
    rc = irx_exec_run(src, src_len, NULL, 0, &exit_rc, env);
    (void)rc;
    memcpy(tw_out, g_cap, (size_t)(g_cap_len + 1));

    cap_reset();
    wk->wkbi_use_bytecode = 1;
    rc = irx_exec_run(src, src_len, NULL, 0, &exit_rc, env);
    (void)rc;
    memcpy(bc_out, g_cap, (size_t)(g_cap_len + 1));

    wk->wkbi_use_bytecode = 0;

    snprintf(label, sizeof(label), "equiv: %s", tag);
    CHECK(strcmp(tw_out, bc_out) == 0, label);

    if (strcmp(tw_out, bc_out) != 0)
    {
        printf("    tokwalk: [%s]\n", tw_out);
        printf("    bytecode:[%s]\n", bc_out);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/*  bc_only: run via bytecode VM, check expected SAY output.          */
/* ------------------------------------------------------------------ */

static int bc_only(struct envblock *env, const char *src,
                   const char *expected, const char *tag)
{
    struct irx_wkblk_int *wk;
    int src_len = (int)strlen(src);
    int rc;
    int exit_rc = 0;
    char label[128];

    wk = (struct irx_wkblk_int *)env->envblock_workblok_ext;
    if (wk == NULL)
    {
        printf("  FAIL: %s - no work block\n", tag);
        tests_run++;
        tests_failed++;
        return 0;
    }

    cap_reset();
    wk->wkbi_use_bytecode = 1;
    rc = irx_exec_run(src, src_len, NULL, 0, &exit_rc, env);
    (void)rc;
    wk->wkbi_use_bytecode = 0;

    snprintf(label, sizeof(label), "bc_only: %s", tag);
    CHECK(strcmp(g_cap, expected) == 0, label);

    if (strcmp(g_cap, expected) != 0)
    {
        printf("    expected:[%s]\n", expected);
        printf("    got:     [%s]\n", g_cap);
    }
    return strcmp(g_cap, expected) == 0;
}

/* ------------------------------------------------------------------ */
/*  test_signal_label: SIGNAL label (forward + backward)              */
/* ------------------------------------------------------------------ */

static void test_signal_label(struct envblock *env)
{
    printf("\n--- SIGNAL label ---\n");

    /* Forward jump: SIGNAL skips unreachable code */
    equiv(env,
          "SIGNAL done\n"
          "SAY \"unreachable\"\n"
          "done:\n"
          "SAY \"ok\"\n",
          "forward jump basic");

    /* SIGNAL with code between signal and label */
    equiv(env,
          "x = 1\n"
          "SIGNAL skip\n"
          "x = 99\n"
          "skip:\n"
          "SAY x\n",
          "variable preserved after signal");

    /* SIGNAL from inside DO loop */
    equiv(env,
          "DO i = 1 TO 5\n"
          "  IF i = 3 THEN SIGNAL done\n"
          "  SAY i\n"
          "END\n"
          "done:\n"
          "SAY \"done\"\n",
          "signal from DO loop");

    /* SIGNAL from nested DO loops */
    equiv(env,
          "DO i = 1 TO 3\n"
          "  DO j = 1 TO 3\n"
          "    IF j = 2 THEN SIGNAL out\n"
          "  END\n"
          "END\n"
          "out:\n"
          "SAY \"out\"\n",
          "signal from nested DO");

    /* SIGNAL from IF/THEN branch */
    equiv(env,
          "flag = 1\n"
          "IF flag = 1 THEN SIGNAL branch\n"
          "SAY \"not taken\"\n"
          "branch:\n"
          "SAY \"branched\"\n",
          "signal from IF branch");

    /* Multiple labels, signal to second one */
    equiv(env,
          "SIGNAL second\n"
          "first:\n"
          "SAY \"first\"\n"
          "SIGNAL done\n"
          "second:\n"
          "SAY \"second\"\n"
          "done:\n"
          "SAY \"done\"\n",
          "signal to second label");

    /* Backward SIGNAL (loop-like) using a counter guard */
    equiv(env,
          "n = 0\n"
          "top:\n"
          "n = n + 1\n"
          "IF n < 3 THEN SIGNAL top\n"
          "SAY n\n",
          "backward signal with guard");

    /* SIGNAL clears eval stack — variable state preserved */
    bc_only(env,
            "a = 42\n"
            "SIGNAL lbl\n"
            "lbl:\n"
            "SAY a\n",
            "42\n",
            "variable state after signal");
}

/* ------------------------------------------------------------------ */
/*  test_signal_value: SIGNAL VALUE expr                              */
/* ------------------------------------------------------------------ */

static void test_signal_value(struct envblock *env)
{
    printf("\n--- SIGNAL VALUE ---\n");

    /* Basic SIGNAL VALUE with a variable holding the label name */
    equiv(env,
          "target = \"done\"\n"
          "SIGNAL VALUE target\n"
          "SAY \"unreachable\"\n"
          "done:\n"
          "SAY \"value ok\"\n",
          "signal value via variable");

    /* SIGNAL VALUE with a string literal expression */
    equiv(env,
          "SIGNAL VALUE \"lbl\"\n"
          "SAY \"unreachable\"\n"
          "lbl:\n"
          "SAY \"literal ok\"\n",
          "signal value literal");

    /* SIGNAL VALUE with lowercase label name (must be uppercased) */
    equiv(env,
          "SIGNAL VALUE \"TARGET\"\n"
          "SAY \"unreachable\"\n"
          "target:\n"
          "SAY \"uppercase ok\"\n",
          "signal value uppercase");

    /* SIGNAL VALUE from inside DO loop */
    equiv(env,
          "lname = \"done\"\n"
          "DO i = 1 TO 5\n"
          "  IF i = 2 THEN SIGNAL VALUE lname\n"
          "  SAY i\n"
          "END\n"
          "done:\n"
          "SAY \"value done\"\n",
          "signal value from DO loop");

    /* SIGNAL VALUE with concatenated name */
    equiv(env,
          "prefix = \"la\"\n"
          "SIGNAL VALUE prefix || \"bel\"\n"
          "SAY \"unreachable\"\n"
          "label:\n"
          "SAY \"concat ok\"\n",
          "signal value concatenated");
}

/* ------------------------------------------------------------------ */
/*  test_signal_sigl: SIGL special variable                           */
/* ------------------------------------------------------------------ */

static void test_signal_sigl(struct envblock *env)
{
    /* SIGL is the line of the clause executing when control moved to
     * the label: a SIGNAL, a trapped condition, a CALL or an internal
     * function call (SC28-1883-0 p.152, p.164); for SIGNAL label the
     * line of the SIGNAL (p.63).  Bytecode path; #315. */
    printf("\n--- SIGL special variable (#315) ---\n");

    bc_only(env, "say 'a'\nsignal lbl\nexit 1\nlbl:\nsay sigl\n",
            "a\n2\n", "SIGNAL label: SIGL = line of the SIGNAL");
    bc_only(env,
            "x = 'LBL'\nsignal value x\nexit 1\nlbl:\nsay sigl\n",
            "2\n", "SIGNAL VALUE: SIGL = line of the SIGNAL");
    bc_only(env,
            "signal on syntax\nsay 'a'\nx = 1/0\nexit 1\n"
            "syntax:\nsay rc sigl\n",
            "a\n42 3\n", "SYNTAX trap: SIGL = line in error");
    bc_only(env,
            "signal on novalue\nsay 'a'\nx = y\nexit 1\n"
            "novalue:\nsay sigl\n",
            "a\n3\n", "NOVALUE trap: SIGL = line of the reference");
    bc_only(env, "say 'a'\ncall sub\nexit 0\nsub:\nsay sigl\nreturn\n",
            "a\n2\n", "CALL: SIGL = line of the CALL");
    bc_only(env,
            "say 'a'\nx = f()\nsay x\nexit 0\nf:\nsay sigl\nreturn 7\n",
            "a\n2\n7\n", "function call: SIGL = line of the call");
    /* SIGL is set in the caller's variables: a PROCEDURE sees it only
     * through EXPOSE (p.33). */
    bc_only(env, "call sub\nexit 0\nsub: procedure\nsay sigl\nreturn\n",
            "SIGL\n", "PROCEDURE: SIGL hidden");
    bc_only(env,
            "call sub\nexit 0\nsub: procedure expose sigl\nsay sigl\n"
            "return\n",
            "1\n", "PROCEDURE EXPOSE SIGL: the caller's line");
}

/* ------------------------------------------------------------------ */
/*  test_signal_do_frame_cleanup: verify DO frame state after SIGNAL  */
/* ------------------------------------------------------------------ */

static void test_signal_do_frame_cleanup(struct envblock *env)
{
    printf("\n--- DO frame cleanup after SIGNAL ---\n");

    /* After SIGNAL, a new DO loop must work correctly. */
    bc_only(env,
            "DO i = 1 TO 3\n"
            "  SIGNAL out\n"
            "END\n"
            "out:\n"
            "DO j = 1 TO 3\n"
            "  SAY j\n"
            "END\n",
            "1\n2\n3\n",
            "new DO after signal from DO");

    /* Deeply nested: signal out of 3 levels, then loop again */
    bc_only(env,
            "DO i = 1 TO 10\n"
            "  DO j = 1 TO 10\n"
            "    DO k = 1 TO 10\n"
            "      SIGNAL out\n"
            "    END\n"
            "  END\n"
            "END\n"
            "out:\n"
            "result = 0\n"
            "DO n = 1 TO 4\n"
            "  result = result + n\n"
            "END\n"
            "SAY result\n",
            "10\n",
            "3-deep DO then new DO after signal");
}

/* ------------------------------------------------------------------ */
/*  test_signal_in_routine: SIGNAL when call_sp > 0                   */
/*                                                                    */
/*  The routine stays active: its variables are in effect at the      */
/*  label and RETURN goes back to the caller (#351).                  */
/* ------------------------------------------------------------------ */

static void test_signal_in_routine(struct envblock *env)
{
    printf("\n--- SIGNAL inside a routine ---\n");

    /* The label lies in the main part of the exec; EXIT there, still
     * inside the routine, ends the exec. */
    bc_only(env,
            "CALL sub\n"
            "SAY \"unreachable\"\n"
            "done:\n"
            "SAY \"after_signal\"\n"
            "EXIT\n"
            "sub:\n"
            "SIGNAL done\n"
            "RETURN\n",
            "after_signal\n",
            "signal from call subroutine");

    /* Two nested PROCEDURE scopes: SIGNAL in B keeps both, and each
     * RETURN goes back one level. */
    bc_only(env,
            "x = \"top\"\n"
            "CALL A\n"
            "SAY x\n"
            "EXIT\n"
            "A:\n"
            "PROCEDURE\n"
            "x = \"in_A\"\n"
            "CALL B\n"
            "SAY x\n"
            "RETURN\n"
            "B:\n"
            "PROCEDURE\n"
            "x = \"in_B\"\n"
            "SIGNAL done\n"
            "done:\n"
            "SAY x\n"
            "RETURN\n",
            "in_B\nin_A\ntop\n",
            "signal keeps two nested PROCEDURE scopes");
}

/* ------------------------------------------------------------------ */
/*  main                                                               */
/* ------------------------------------------------------------------ */

int main(void)
{
    struct envblock *env = NULL;
    struct irxexte *exte;
    int rc;

    printf("=== WP-BC-07 PR A: SIGNAL label / SIGNAL VALUE Tests ===\n");

    rc = irxinit(NULL, &env);
    if (rc != 0 || env == NULL)
    {
        fprintf(stderr, "tstbsig: irxinit failed rc=%d\n", rc);
        return 1;
    }

    exte = (struct irxexte *)env->envblock_irxexte;
    if (exte != NULL)
    {
        exte->io_routine = (void *)capture_io;
    }

    test_signal_label(env);
    test_signal_value(env);
    test_signal_sigl(env);
    test_signal_do_frame_cleanup(env);
    test_signal_in_routine(env);

    irxterm(env);

    printf("\n--- Results: %d/%d passed", tests_passed, tests_run);
    if (tests_failed > 0)
    {
        printf(", %d FAILED", tests_failed);
    }
    printf(" ---\n");

    return tests_failed > 0 ? 1 : 0;
}
