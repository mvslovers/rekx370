/* ------------------------------------------------------------------ */
/*  tstupper.c - UPPER, and PUSH/QUEUE/PULL without a data stack      */
/*                                                                    */
/*  UPPER translates the values of simple and compound symbols, left  */
/*  to right.  An argument that names no such variable is error 20.   */
/*  Until the data stack exists (#285) PUSH, QUEUE and PULL end with  */
/*  error 48.  Every case runs on the bytecode path and on the token  */
/*  walk.                                                             */
/*                                                                    */
/*  Ref: SC28-1883-0 p.69                                             */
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

static void test_upper(void)
{
    printf("\n--- UPPER translates ---\n");

    expect("x = 'abc'\nupper x\nsay x\n", "ABC\n", "a simple symbol");
    expect("a = 'one'\nb = 'two'\nc = 'three'\nupper a b c\nsay a b c\n",
           "ONE TWO THREE\n", "several names");
    expect("x = 'a 1+b_c'\nupper x\nsay x\n", "A 1+B_C\n",
           "only letters change");
    expect("x = ''\nupper x\nsay length(x) symbol('x')\n", "0 VAR\n",
           "a null value stays a value");
    expect("a = 'p'\nb = 'q'\nupper a,\n  b\nsay a b\n", "P Q\n",
           "a continued list");
    expect("x = 'q'\ndo 2\n  say x\n  upper x\nend\n", "q\nQ\n",
           "the variable cache sees the new value");
    expect("if 1 then upper x\nelse say 'no'\nsay 'done'\n", "done\n",
           "THEN upper");

    printf("\n--- compound symbols ---\n");

    expect("i = 3\na.i = 'mixed'\nupper a.i\nsay a.3\n", "MIXED\n",
           "a variable tail");
    expect("i = 1\nj = 2\na.i.j = 'x y'\nupper a.1.j\nsay a.i.j\n", "X Y\n",
           "two tails");
    expect("a. = 'dflt'\nupper a.5\nsay a.5 a.6\n", "DFLT dflt\n",
           "a tail with the stem's value");
    expect("a.1 = 'u'\nb = 'v'\nupper a.1 b\nsay a.1 b\n", "U V\n",
           "compound and simple in one list");

    printf("\n--- PROCEDURE EXPOSE ---\n");

    expect("x = 'a'\ny = 'b'\ncall s\nsay x y\nexit\n"
           "s: procedure expose x\ny = 'loc'\nupper x y\nsay y\nreturn\n",
           "LOC\nA b\n", "exposed and local");
    expect("a.1 = 'z'\ncall s\nsay a.1\nexit\n"
           "s: procedure expose a.\nupper a.1\nreturn\n",
           "Z\n", "an exposed stem");

    printf("\n--- a variable without a value ---\n");

    expect("upper z\nsay z symbol('z')\n", "Z LIT\n", "stays uninitialized");
    expect("upper q.1\nsay q.1 symbol('q.1')\n", "Q.1 LIT\n",
           "a compound stays uninitialized");
    expect("x = 'a'\nupper z x\nsay x\n", "A\n", "the list goes on");

    /* The token walk has no NOVALUE trap. */
    expect_on(BYTECODE,
              "signal on novalue\nupper z\nsay 'no'\nexit\n"
              "novalue: say 'nv' sigl symbol('z')\n",
              "nv 2 LIT\n", 1, "NOVALUE where trapped");
    expect_on(BYTECODE,
              "i = 7\nsignal on novalue\nupper q.i\nsay 'no'\nexit\n"
              "novalue: say 'nv' sigl\n",
              "nv 3\n", 1, "NOVALUE for a compound");
}

static void test_upper_errors(void)
{
    static const char *const bad[] = {
        "upper", "upper 1", "upper .x", "upper a.",
        "upper 'x'", "upper (x)", "upper a, b", "upper a + b",
        "upper x 2 y", "upper a. b"};

    printf("\n--- UPPER with a wrong argument is error 20 ---\n");

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    {
        char src[128];

        snprintf(src, sizeof(src), "%s\nsay 'after'\n", bad[i]);
        expect_error(src, SYNTAX_NO_SYMBOL, bad[i]);
    }

    /* The token walk has no SYNTAX trap: only the bytecode path can show
     * what the exec left behind. */
    expect_on(BYTECODE,
              "signal on syntax\na = 'a'\nb = 'b'\nupper a 1 b\nsay 'no'\n"
              "exit\nsyntax: say a b rc sigl\n",
              "A b 20 4\n", 1, "trapped; the names to the left are translated");
    expect("if 0 then upper 1\nsay 'ok'\n", "ok\n",
           "a clause that is not reached");
}

static void test_stack(void)
{
    static const char *const stmt[] = {
        "queue 'one'", "queue", "push 'one'", "push", "pull q",
        "pull", "pull a b .", "queue 'a' || 'b'"};

    printf("\n--- PUSH, QUEUE and PULL are error 48 ---\n");

    for (size_t i = 0; i < sizeof(stmt) / sizeof(stmt[0]); i++)
    {
        char src[128];

        snprintf(src, sizeof(src), "%s\nsay 'after'\n", stmt[i]);
        expect_error(src, SYNTAX_SYSTEM, stmt[i]);

        snprintf(src, sizeof(src),
                 "signal on syntax\nsay 'before'\n%s\nsay 'no'\nexit\n"
                 "syntax: say rc sigl\n",
                 stmt[i]);
        /* The token walk has no SYNTAX trap. */
        expect_on(BYTECODE, src, "before\n48 3\n", 1, stmt[i]);
    }

    printf("\n--- PUSH and QUEUE evaluate their expression first ---\n");

    expect_error("queue 1/0\nsay 'after'\n", SYNTAX_OVERFLOW,
                 "QUEUE 1/0 is error 42");
    expect_error("push 1/0\nsay 'after'\n", SYNTAX_OVERFLOW,
                 "PUSH 1/0 is error 42");
    /* Internal functions and NOVALUE work on the bytecode path only. */
    expect_on(BYTECODE,
              "signal on syntax\nqueue f()\nsay 'no'\nexit\n"
              "f: say 'in f'\nreturn 'x'\nsyntax: say rc sigl\n",
              "in f\n48 2\n", 1, "QUEUE f()");
    expect_on(BYTECODE,
              "signal on novalue\npush foo\nsay 'no'\nexit\n"
              "novalue: say 'nv' sigl\n",
              "nv 2\n", 1, "NOVALUE comes first");
    expect_on(BYTECODE,
              "signal on syntax\nx = 1 + f()\nsay 'no'\nexit\n"
              "f: queue 'a'\nreturn 1\nsyntax: say rc sigl\n",
              "48 5\n", 1, "inside a function call");

    printf("\n--- where the clause is reached ---\n");

    expect("if 0 then queue 'x'\nif 0 then push 'x'\nif 0 then pull x\n"
           "say 'ok'\n",
           "ok\n", "a clause that is not reached");
    expect_error("do i = 1 to 3\n  if i = 2 then queue i\nend\nsay 'after'\n",
                 SYNTAX_SYSTEM, "from IF in DO ends the exec");
    expect_on(BYTECODE,
              "signal on syntax\ndo i = 1 to 3\n  if i = 2 then queue i\n"
              "  else say i\nend\nsay 'no'\nexit\nsyntax: say rc sigl i\n",
              "1\n48 3 2\n", 1, "from IF in DO");
    expect_on(BYTECODE,
              "x = 'kept'\nsignal on syntax\npull x\nexit\nsyntax: say x\n",
              "kept\n", 1, "PULL leaves its variable alone");
}

static void test_names(void)
{
    printf("\n--- the four words stay usable as names ---\n");

    expect("queue = 5\nupper = 6\npush = 7\npull = 8\n"
           "say queue upper push pull\n",
           "5 6 7 8\n", "assignments");
    expect("signal queue\nsay 'no'\nqueue: say 'q'\n", "q\n", "queue: label");
    expect("signal upper\nsay 'no'\nupper: say 'u'\n", "u\n", "upper: label");
    expect("signal push\nsay 'no'\npush: say 'p'\n", "p\n", "push: label");
    expect("signal pull\nsay 'no'\npull: say 'l'\n", "l\n", "pull: label");
    expect("queue = 'a'\nupper queue\nsay queue\n", "A\n",
           "a variable named QUEUE");
    expect("queue = 'q'\nupper = 'u'\npush = 'p'\npull = 'l'\n"
           "say 'x' queue upper push pull\n",
           "x q u p l\n", "the words inside an expression");
}

int main(void)
{
    printf("=== TSTUPPER ===\n");

    test_upper();
    test_upper_errors();
    test_stack();
    test_names();

    printf("\n=== TSTUPPER: %d run, %d passed, %d failed ===\n",
           tests_run, tests_passed, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}
