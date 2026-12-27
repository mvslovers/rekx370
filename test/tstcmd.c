/* ------------------------------------------------------------------ */
/*  tstcmd.c - command clauses that are not run (#342)                */
/*                                                                    */
/*  Commands are not routed to a host environment yet (#343).  Until  */
/*  then every command clause -- "ADDRESS env expression" and a bare  */
/*  expression -- evaluates the expression, sets RC to -3 and raises  */
/*  FAILURE, as for a command the environment does not know.  Every   */
/*  case runs on the bytecode path and on the token walk.             */
/*                                                                    */
/*  Ref: SC28-1883-0 p.23, p.25, p.28, p.149-153                      */
/* ------------------------------------------------------------------ */

#include <stdio.h>
#include <string.h>

#include "irx.h"
#include "irxcond.h"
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

#define CAPBUF_SIZE 2048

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
/*  One run in a fresh environment                                    */
/* ------------------------------------------------------------------ */

enum path
{
    TOKEN_WALK = 0,
    BYTECODE = 1
};

struct outcome
{
    int rc;
    int cond_code;
    char cond_name[IRX_COND_NAME_LEN];
    char cond_desc[IRX_COND_DESC_LEN];
    int exec_count;
    int fallback_count;
};

static const char *path_name(enum path path)
{
    return path == BYTECODE ? "BC" : "TW";
}

static void run(enum path path, const char *src, struct outcome *out)
{
    struct envblock *env = NULL;
    int exit_rc = 0;

    memset(out, 0, sizeof(*out));
    cap_reset();
    if (irxinit(NULL, &env) != 0)
    {
        out->rc = -1;
        return;
    }

    struct irxexte *exte = (struct irxexte *)env->envblock_irxexte;
    struct irx_wkblk_int *wk =
        (struct irx_wkblk_int *)env->envblock_workblok_ext;
    exte->io_routine = (void *)capture_io;
    wk->wkbi_use_bytecode = (path == BYTECODE);
    out->rc = irx_exec_run(src, (int)strlen(src), NULL, 0, &exit_rc, env);
    out->exec_count = wk->wkbi_bc_exec_count;
    out->fallback_count = wk->wkbi_bc_fallback_count;
    if (wk->wkbi_last_condition != NULL)
    {
        out->cond_code = wk->wkbi_last_condition->code;
        strcpy(out->cond_name, wk->wkbi_last_condition->cond_name);
        strcpy(out->cond_desc, wk->wkbi_last_condition->desc);
    }
    irxterm(env);
}

/* Output of one path is exactly `expected`, the run ends with RC 0 and
 * the bytecode run did not fall back to the token walk. */
static void expect_on(enum path path, const char *src, const char *expected,
                      int compiled, const char *tag)
{
    struct outcome o;
    char label[160];
    int ok;

    run(path, src, &o);
    ok = o.rc == 0 && strcmp(g_cap, expected) == 0;
    if (path == BYTECODE && compiled)
    {
        ok = ok && o.exec_count > 0 && o.fallback_count == 0;
    }
    snprintf(label, sizeof(label), "%s %s", path_name(path), tag);
    CHECK(ok, label);
    if (!ok)
    {
        printf("    rc=%d exec=%d fallback=%d\n", o.rc, o.exec_count,
               o.fallback_count);
        printf("    expected:[%s]\n    got:     [%s]\n", expected, g_cap);
    }
}

static void expect(const char *src, const char *expected, const char *tag)
{
    expect_on(BYTECODE, src, expected, 1, tag);
    expect_on(TOKEN_WALK, src, expected, 0, tag);
}

/* A statement the compiler leaves to the token walk. */
static void expect_uncompiled(const char *src, const char *expected,
                              const char *tag)
{
    expect_on(BYTECODE, src, expected, 0, tag);
    expect_on(TOKEN_WALK, src, expected, 0, tag);
}

/* The exec ends with an error before it says "after".  `code` is the
 * SYNTAX number of the recorded condition, 0 for any error.  The token
 * walk records none for some errors, among them a division by zero. */
static void expect_error(const char *src, int code, const char *tag)
{
    for (int path = TOKEN_WALK; path <= BYTECODE; path++)
    {
        struct outcome o;
        char label[160];
        int ok;

        run((enum path)path, src, &o);
        ok = strstr(g_cap, "after") == NULL && o.rc != 0 &&
             (code == 0 || o.cond_code == code ||
              (path == TOKEN_WALK && o.cond_code == 0 &&
               code == SYNTAX_OVERFLOW));
        snprintf(label, sizeof(label), "%s %s", path_name((enum path)path), tag);
        CHECK(ok, label);
        if (!ok)
        {
            printf("    rc=%d cond=%d out=[%s]\n", o.rc, o.cond_code, g_cap);
        }
    }
}

/* ------------------------------------------------------------------ */
/*  Cases                                                             */
/* ------------------------------------------------------------------ */

static void test_rc(void)
{
    printf("\n--- RC = -3, the exec goes on ---\n");

    expect("'cmd'\nsay 'rc='rc\n", "rc=-3\n", "bare string");
    expect("x = 'cm'\nx'd'\nsay rc\n", "-3\n", "bare expression");
    expect("address mvs 'cmd'\nsay rc\n", "-3\n", "ADDRESS MVS cmd");
    expect("address tso \"cmd\"\nsay rc\n", "-3\n", "ADDRESS TSO cmd");
    expect("address linkmvs 'IEFBR14'\nsay rc\n", "-3\n",
           "ADDRESS LINKMVS cmd");
    expect("address 'MVS' 'cmd'\nsay rc\n", "-3\n", "ADDRESS 'MVS' cmd");
    expect("address mvs ('a' || 'b')\nsay rc\n", "-3\n",
           "ADDRESS MVS (expression)");
    expect("'a'; say rc; address tso 'b'; say rc\n", "-3\n-3\n",
           "several clauses on a line");

    printf("\n--- ADDRESS env cmd leaves the environment alone ---\n");

    expect("address 'AAA'\naddress mvs 'cmd'\nsay address()\n", "AAA\n",
           "current environment unchanged");
    expect_on(BYTECODE,
              "address 'AAA'\naddress 'BBB'\naddress mvs 'cmd'\n"
              "address\nsay address()\n",
              "AAA\n", 1, "bare ADDRESS still toggles to the previous one");
    /* The token walk has no toggle: bare ADDRESS is a no-op there. */
    expect_on(TOKEN_WALK,
              "address 'AAA'\naddress 'BBB'\naddress mvs 'cmd'\n"
              "address\nsay address()\n",
              "BBB\n", 0, "bare ADDRESS unchanged");

    printf("\n--- the variable cache sees the new RC ---\n");

    expect("rc = 1\nsay rc\n'cmd'\nsay rc\n", "1\n-3\n", "RC set before");
    expect("rc = 0\ndo 2\n  say rc\n  'cmd'\nend\nsay rc\n", "0\n-3\n-3\n",
           "RC read in a loop");
    expect("call s\nsay rc\nexit\ns: procedure\n'cmd'\nsay rc\nreturn\n",
           "-3\nRC\n", "RC belongs to the routine's variables");
}

static void test_evaluation(void)
{
    printf("\n--- the expression is evaluated ---\n");

    expect_error("address mvs 1/0\nsay 'after'\n", SYNTAX_OVERFLOW,
                 "ADDRESS MVS 1/0 is error 42");
    expect_error("1/0\nsay 'after'\n", SYNTAX_OVERFLOW, "bare 1/0 is error 42");

    /* Internal functions and NOVALUE work on the bytecode path only. */
    expect_on(BYTECODE,
              "address mvs f()\nsay 'done' rc\nexit\n"
              "f: say 'in f'\nreturn 'x'\n",
              "in f\ndone -3\n", 1, "function with a side effect");
    expect_on(BYTECODE,
              "rc = 7\nsignal on novalue\naddress mvs foo\nsay 'no'\nexit\n"
              "novalue: say 'nv' rc sigl\n",
              "nv 7 3\n", 1, "NOVALUE comes first, RC unchanged");
}

/* A function is called while its caller's expression is unfinished.
 * SIGNAL in the function ends what the function has begun, not what the
 * caller has.  Internal functions and SIGNAL ON SYNTAX work on the
 * bytecode path only. */
static void test_pending_expression(void)
{
    printf("\n--- SIGNAL while the caller's expression is pending ---\n");

    expect_on(BYTECODE,
              "signal on syntax\ncall s\nsay 'back'\nexit\n"
              "s: x = 1/0\nsyntax: return\n",
              "back\n", 1, "SYNTAX handler returns");
    expect_on(BYTECODE,
              "x = 1 + f()\nsay x\nexit\n"
              "f: signal l\nl: return 2\n",
              "3\n", 1, "x = 1 + f() with SIGNAL");
    expect_on(BYTECODE,
              "signal on syntax\nx = 1 + f()\nsay x\nexit\n"
              "f: y = 5 + 1/0\nsyntax: return 2\n",
              "3\n", 1, "x = 1 + f() with a trap");
    expect_on(BYTECODE,
              "x = 1 + g()\nsay x\nexit\n"
              "g: return 10 + f()\n"
              "f: signal l\nl: return 100\n",
              "111\n", 1, "nested functions");
    expect_on(BYTECODE,
              "signal on failure\nsay 'a' || 'b' max(5, f())\nexit\n"
              "f: 'cmd'\nreturn 1\nfailure: return 7\n",
              "ab 7\n", 1, "trap inside a function argument");
    expect_on(BYTECODE,
              "do i = 1 to 2\n  say i f()\nend\nexit\n"
              "f: do 3\n  signal l\nend\nl: return 'f'\n",
              "1 f\n2 f\n", 1, "the caller's loop goes on");
    /* n is exposed, so the exec also ends when the routine is left. */
    expect_on(BYTECODE,
              "n = 0\ncall s\nsay 'back' n\nexit\n"
              "s: procedure expose n\n"
              "again: signal on syntax\nn = n + 1\n"
              "if n <= 300 then x = 2 + 1/0\nreturn\n"
              "syntax: signal again\n",
              "back 301\n", 1, "300 traps in one routine");
    expect_on(BYTECODE,
              "signal on syntax\ncall r\nsay 'back'\nexit\n"
              "r: call r\nreturn\n"
              "syntax: say rc\nreturn\n",
              "11\nback\n", 1, "control stack full, every level returns");
}

/* After SIGNAL, PROCEDURE is no longer the first instruction of the
 * routine: error 17. */
static void test_late_procedure(void)
{
    printf("\n--- PROCEDURE after SIGNAL ---\n");

    expect_error("call s\nsay 'after'\nexit\n"
                 "s: signal t\nt: procedure\nsay 'after'\nreturn\n",
                 0, "PROCEDURE after SIGNAL");
    expect_error("call s\nsay 'after'\nexit\n"
                 "s: procedure\nsignal t\nt: procedure\nsay 'after'\n"
                 "return\n",
                 0, "second PROCEDURE");
    expect_on(BYTECODE,
              "signal on syntax\ncall s\nexit\n"
              "s: procedure\nsignal t\nt: procedure\nreturn\n"
              "syntax: say rc\n",
              "17\n", 1, "PROCEDURE after SIGNAL is error 17");
}

static void test_traps(void)
{
    printf("\n--- SIGNAL ON FAILURE / ERROR ---\n");

    expect("signal on failure\n'cmd'\nsay 'no'\nexit\n"
           "failure: say 'f' rc sigl\n",
           "f -3 2\n", "FAILURE, RC and SIGL set");
    expect("signal on failure name oops\nsay 'x'\naddress tso 'cmd'\n"
           "say 'no'\nexit\noops: say 'o' rc sigl\n",
           "x\no -3 3\n", "FAILURE with NAME");
    expect("signal on error\n'cmd'\nsay 'no'\nexit\n"
           "error: say 'e' rc sigl\n",
           "e -3 2\n", "ERROR alone takes a negative RC");
    expect("signal on error\nsignal on failure\n'cmd'\nexit\n"
           "failure: say 'f'\n'cmd2'\nsay 'no'\nexit\n"
           "error: say 'e' rc sigl\n'cmd3'\nsay 'end' rc\n",
           "f\ne -3 6\nend -3\n",
           "FAILURE first, then ERROR; both off afterwards");
    expect("signal on failure\nsignal off failure\n'cmd'\nsay 'on' rc\n"
           "exit\nfailure: say 'no'\n",
           "on -3\n", "SIGNAL OFF FAILURE");
    expect("signal on error\nsignal on failure\nsignal off failure\n'cmd'\n"
           "exit\nfailure: say 'no'\nexit\nerror: say 'e'\n",
           "e\n", "FAILURE off leaves ERROR");
    expect("signal on failure\n'cmd'\nexit\n"
           "failure: 'again'\nsay 'handled' rc\n",
           "handled -3\n", "command in the handler does not loop");

    printf("\n--- traps and subroutines ---\n");

    expect("call s\n'cmd'\nsay 'main' rc\nexit\n"
           "s: signal on failure\nreturn\n"
           "failure: say 'no'\n",
           "main -3\n", "trap set in a routine ends with RETURN");
    expect("signal on failure\ncall s\nsay 'no'\nexit\n"
           "s: 'cmd'\nreturn\n"
           "failure: say 'f' rc sigl\n",
           "f -3 5\n", "trap of the caller applies in the routine");
    expect("signal on failure\ncall s\n'cmd'\nexit\n"
           "s: signal off failure\nreturn\n"
           "failure: say 'f' sigl\n",
           "f 3\n", "RETURN restores the caller's trap");
    printf("\n--- a trap stays in the current routine ---\n");

    expect("signal on failure\ncall s 'a', 'b'\nexit\n"
           "s: 'cmd'\nreturn\n"
           "failure: say arg()\n",
           "2\n", "the routine's arguments");
    expect("signal on failure\nv = 'main'\ncall s\nexit\n"
           "s: procedure\nv = 'sub'\n"
           "do i = 1 to 3\n  'cmd'\nend\nreturn\n"
           "failure: say v rc sigl\n",
           "sub -3 8\n",
           "from DO in PROCEDURE: the routine's variables");
    expect("signal on failure\nv = 'main'\ncall s\n"
           "say 'back' v rc\n'cmd2'\nsay 'no'\nexit\n"
           "s: procedure\nsignal on failure name inner\nv = 'sub'\n"
           "'cmd'\nsay 'no'\nreturn\n"
           "inner: say v rc sigl\nreturn\n"
           "failure: say 'outer' v sigl\n",
           "sub -3 11\nback main RC\nouter main 5\n",
           "handler returns: caller's variables and trap");
    expect_on(BYTECODE,
              "signal on failure\nx = f()\nsay 'no'\nexit\n"
              "f: 'cmd'\nreturn 1\n"
              "failure: say 'f' rc sigl\n",
              "f -3 5\n", 1, "trap inside a function call");

    printf("\n--- SIGNAL label stays in the routine the same way ---\n");

    expect("call s\nsay 'back'\nexit\n"
           "s: signal l\nl: return\n",
           "back\n", "SIGNAL label, then RETURN");
    expect("call s\nsay 'back'\nexit\n"
           "s: procedure\nv = 5\nsignal l\n"
           "l: say v\nexit\n",
           "5\n", "SIGNAL label from PROCEDURE");
    expect("call s\nsay 'back'\nexit\n"
           "s: procedure\nv = 5\nsignal value 'L'\n"
           "l: say v\nexit\n",
           "5\n", "SIGNAL VALUE from PROCEDURE");
    expect("do i = 1 to 2\n  call s\n  say i\nend\nexit\n"
           "s: do\n  signal l\nend\nl: return\n",
           "1\n2\n", "SIGNAL keeps the caller's DO");
    expect("if 1 then call s\nsay 'back'\nexit\n"
           "s: do\n  signal l\nend\nl: return\n",
           "back\n", "SIGNAL in a routine called from IF");
    expect("v = 'main'\ncall s\nsay 'back' v\nexit\n"
           "s: procedure\nv = 'sub'\nsignal l\nl: say v\nreturn\n",
           "sub\nback main\n", "SIGNAL in PROCEDURE, then RETURN");
    expect("call s\nsay 'back'\nexit\n"
           "s: do 1\n  signal l\nend\nl: return\n",
           "back\n", "SIGNAL out of DO in a routine");
    expect("signal on failure\ncall s 1\ncall s 2\nsay 'back'\nexit\n"
           "s: 'cmd'\nsay 'no'\nreturn\n"
           "failure: say 'f' arg(1)\nreturn\n",
           "f 1\nf 2\nback\n", "trap applies again after RETURN");

    expect("call s\nsay 'no'\ndone: say 'after signal'\nexit\n"
           "s: signal done\nreturn\n",
           "after signal\n", "label in the main part of the exec");
    expect("x = 'top'\ncall a\nsay x\nexit\n"
           "a: procedure\nx = 'in a'\ncall b\nsay x\nreturn\n"
           "b: procedure\nx = 'in b'\nsignal done\n"
           "done: say x\nreturn\n",
           "in b\nin a\ntop\n", "two nested PROCEDURE scopes");

    test_pending_expression();
    test_late_procedure();

    printf("\n--- trap without its label ---\n");

    expect_error("signal on failure\n'cmd'\nsay 'after'\n", SYNTAX_NO_LABEL,
                 "FAILURE label missing is error 16");
    expect_error("signal on error name nowhere\n'cmd'\nsay 'after'\n",
                 SYNTAX_NO_LABEL, "ERROR label missing is error 16");
}

static void test_blocks(void)
{
    printf("\n--- commands inside IF, SELECT and DO ---\n");

    expect("if 1 then 'cmd'\nelse say 'no'\nsay 'rc='rc\n", "rc=-3\n",
           "THEN command, ELSE skipped");
    expect("if 0 then 'cmd'\nelse say 'e'\nsay rc\n", "e\nRC\n",
           "THEN command skipped");
    expect("if 0 then nop\nelse address tso 'cmd'\nsay rc\n", "-3\n",
           "ELSE command");
    expect("select\n  when 1 then 'a'\n  otherwise say 'no'\nend\nsay rc\n",
           "-3\n", "WHEN command");
    expect("select\n  when 0 then nop\n  otherwise address mvs 'b'\nend\n"
           "say rc\n",
           "-3\n", "OTHERWISE command");
    expect("do 2\n  'x'\n  say rc\nend\n", "-3\n-3\n", "DO body");
    expect("signal on failure\ndo i = 1 to 3\n  if i = 2 then 'cmd'\n"
           "  else say i\nend\nsay 'no'\nexit\nfailure: say 'f' sigl\n",
           "1\nf 3\n", "trap from IF in DO");
    expect("signal on failure\nselect\n  when 1 then address mvs 'a'\n"
           "  otherwise nop\nend\nsay 'no'\nexit\nfailure: say 'f' sigl\n",
           "f 3\n", "trap from WHEN");
}

/* Instructions that are not implemented yet (#344, #263) pass through
 * the same place as a command.  They are not commands. */
static void test_not_commands(void)
{
    static const char *const stmt[] = {
        "queue 'one'", "push 'one'", "pull q", "options 'ETMODE'",
        "upper x", "interpret 'x = 1'"};

    printf("\n--- instructions that are not commands ---\n");

    for (size_t i = 0; i < sizeof(stmt) / sizeof(stmt[0]); i++)
    {
        char src[256];

        snprintf(src, sizeof(src),
                 "signal on failure\nsignal on error\n%s\n"
                 "say 'on' rc\nexit\n"
                 "failure: say 'trap'\nexit\nerror: say 'trap'\n",
                 stmt[i]);
        expect_uncompiled(src, "on RC\n", stmt[i]);
    }
    /* The token walk has no DROP instruction yet. */
    expect_on(TOKEN_WALK, "x = 1\ndrop x\nsay x rc\n", "1 RC\n", 0,
              "token walk DROP");

    expect("queue = 5\nsay queue rc\n", "5 RC\n", "queue = 5 assigns");
    expect("signal queue\nsay 'no'\nqueue: say 'label' rc\n", "label RC\n",
           "queue: is a label");

    expect_error("end\nsay 'after'\n", 0, "stray END stays an error");
    expect_error("then\nsay 'after'\n", 0, "stray THEN stays an error");
    expect_error("else\nsay 'after'\n", 0, "stray ELSE stays an error");
    expect_error("when 1\nsay 'after'\n", 0, "stray WHEN stays an error");
    expect_error("otherwise\nsay 'after'\n", 0,
                 "stray OTHERWISE stays an error");
}

/* The command is the description of the condition (p.152), cut to the
 * size of its field. */
static void test_description(void)
{
    static const char *const src =
        "signal on failure\nx = copies('A', 200)\naddress mvs x\n"
        "failure: say rc\n";
    static const char *const err_src =
        "signal on error\n'short command'\nerror: say rc\n";

    printf("\n--- condition information ---\n");

    for (int path = TOKEN_WALK; path <= BYTECODE; path++)
    {
        struct outcome o;
        char label[160];
        char want[IRX_COND_DESC_LEN];

        memset(want, 'A', sizeof(want) - 1);
        want[sizeof(want) - 1] = '\0';

        run((enum path)path, src, &o);
        snprintf(label, sizeof(label), "%s FAILURE, long command cut",
                 path_name((enum path)path));
        CHECK(o.rc == 0 && strcmp(g_cap, "-3\n") == 0 &&
                  strcmp(o.cond_name, "FAILURE") == 0 &&
                  strcmp(o.cond_desc, want) == 0,
              label);

        run((enum path)path, err_src, &o);
        snprintf(label, sizeof(label), "%s ERROR, command as description",
                 path_name((enum path)path));
        CHECK(o.rc == 0 && strcmp(o.cond_name, "ERROR") == 0 &&
                  strcmp(o.cond_desc, "short command") == 0,
              label);
    }
}

int main(void)
{
    printf("=== TSTCMD: command clauses (#342) ===\n");

    test_rc();
    test_evaluation();
    test_traps();
    test_blocks();
    test_not_commands();
    test_description();

    printf("\n=== TSTCMD: %d run, %d passed, %d failed ===\n",
           tests_run, tests_passed, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}
