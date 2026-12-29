/* ------------------------------------------------------------------ */
/*  tstbcat.c - WP-BC-RT02: abuttal vs. blank concatenation            */
/*                                                                    */
/*  Before WP-BC-RT02 the bytecode compiler's implicit-concatenation   */
/*  branch (src/irx#bcom.c, bc_exp3) unconditionally emitted           */
/*  OP_BCONCAT (0x61, "insert one blank").  It never emitted           */
/*  OP_CONCAT (0x60, no blank) for a true abuttal — two value terms    */
/*  directly adjacent in source with no whitespace and no '||'.  The   */
/*  token-walk gets this right via toks_adjacent() / parse_concat      */
/*  (src/irx#pars.c); the compiler omitted the adjacency check.        */
/*                                                                    */
/*  Symptom: 'a'v'b' produced "a X b" instead of "aXb"; the stem       */
/*  default 1.0''loop became "1.0  1" (two blanks) instead of "1.01",  */
/*  an invalid number that aborted REXXCPS with RC24 (IRXBC_ERR_ARITH).*/
/*  Diagnosed in WP-BC-RT01 (internals/diag/wp-bc-rt01.md).            */
/*                                                                    */
/*  This test verifies:                                               */
/*    1. abuttal compiles to OP_CONCAT, blank to OP_BCONCAT, mixed     */
/*       expressions to the right mix (disassembler proof);            */
/*    2. the b1 root-cause demo (internals/diag/wp-bc-rt01-b1.rexx) and the */
/*       min2 RC24 repro (internals/diag/wp-bc-rt01-min2.rexx) now run on   */
/*       the bytecode path with RC=0 and token-walk-identical output;  */
/*    3. equivalence vs. token-walk across abuttal / blank / mixed     */
/*       concatenation variants (CON-18: byte-identical behaviour);    */
/*    4. ADDRESS() and TRACE() behind another term are function calls  */
/*       and stay on the bytecode path (rekx370#355);                  */
/*    5. a variable named like a keyword is an ordinary symbol unless  */
/*       the instruction reserves it, on both paths (rekx370#366);     */
/*    6. once a WHEN has matched, nothing else runs up to the END of   */
/*       its SELECT, on both paths (rekx370#370);                      */
/*    7. an IF or SELECT in a branch that is not taken is skipped as   */
/*       a whole, on both paths (rekx370#379, #381);                   */
/*    8. any number of clause ends may stand in front of THEN, behind */
/*       THEN and ELSE and in front of ELSE, and a THEN or ELSE with  */
/*       no instruction behind it is an error (rekx370#383, #384,     */
/*       #385).                                                        */
/*                                                                    */
/*  Cross-compile build (Linux/gcc):                                  */
/*    LSTR="-I contrib/lstring370-0.1.0-dev/include"                  */
/*    LSRC="../lstring370/src/lstr#cor.c ../lstring370/src/lstr#cvt.c */
/*          ../lstring370/src/lstr#fmt.c ../lstring370/src/lstr#srch.c */
/*          ../lstring370/src/lstr#sub.c ../lstring370/src/lstr#wrd.c */
/*          ../lstring370/src/lstr#xlt.c"                             */
/*    gcc -I include $LSTR -Wall -Wextra -std=gnu99 \                 */
/*        -o /tmp/tstbcat test/mvs/tstbcat.c \                         */
/*        src/irx#init.c  src/irx#term.c  src/irx#stor.c \           */
/*        src/irx#anch.c  src/irx#env.c   src/irx#uid.c  \           */
/*        src/irx#msid.c  src/irx#cond.c  src/irx#bif.c  \           */
/*        src/irx#bifs.c  src/irx#io.c    src/irx#lstr.c \           */
/*        src/irx#tokn.c  src/irx#vpol.c  src/irx#pars.c \           */
/*        src/irx#ctrl.c  src/irx#exec.c  src/irx#arith.c \          */
/*        src/irx#bcom.c  src/irx#bvm.c   src/irx#bctl.c \           */
/*        $LSRC && /tmp/tstbcat                                       */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <stdio.h>
#include <string.h>

#include "irx.h"
#include "irxbctl.h"
#include "irxbvm.h"
#include "irxexbl.h"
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
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/*  equiv: token-walk vs bytecode output match (CON-18 reference).     */
/* ------------------------------------------------------------------ */

static int equiv(struct envblock *env, const char *src, const char *tag)
{
    struct irx_wkblk_int *wk = (struct irx_wkblk_int *)env->envblock_workblok_ext;
    int src_len = (int)strlen(src);
    int exit_rc = 0;
    char tw_out[CAPBUF_SIZE];
    char bc_out[CAPBUF_SIZE];
    char label[160];

    if (wk == NULL)
    {
        printf("  FAIL: %s - no work block\n", tag);
        tests_run++;
        tests_failed++;
        return 0;
    }

    cap_reset();
    wk->wkbi_use_bytecode = 0;
    (void)irx_exec_run(src, src_len, NULL, 0, &exit_rc, env);
    memcpy(tw_out, g_cap, (size_t)(g_cap_len + 1));

    cap_reset();
    wk->wkbi_use_bytecode = 1;
    (void)irx_exec_run(src, src_len, NULL, 0, &exit_rc, env);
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
/*  bc_exact: bytecode run is RC=0, never falls back to token-walk,    */
/*  and produces exactly the expected output.  This is the end-to-end  */
/*  proof for the b1 / min2 repros (min2 aborted with RC24 pre-fix).   */
/* ------------------------------------------------------------------ */

static int bc_exact(struct envblock *env, const char *src,
                    const char *expected, const char *tag)
{
    struct irx_wkblk_int *wk = (struct irx_wkblk_int *)env->envblock_workblok_ext;
    int src_len = (int)strlen(src);
    int exit_rc = 0;
    int rc;
    char label[160];

    if (wk == NULL)
    {
        printf("  FAIL: %s - no work block\n", tag);
        tests_run++;
        tests_failed++;
        return 0;
    }

    cap_reset();
    wk->wkbi_use_bytecode = 1;
    wk->wkbi_bc_exec_count = 0;
    wk->wkbi_bc_fallback_count = 0;
    rc = irx_exec_run(src, src_len, NULL, 0, &exit_rc, env);
    wk->wkbi_use_bytecode = 0;

    snprintf(label, sizeof(label), "bc-exact: %s", tag);
    CHECK(rc == 0 && exit_rc == 0 && strcmp(g_cap, expected) == 0 &&
              wk->wkbi_bc_exec_count > 0 && wk->wkbi_bc_fallback_count == 0,
          label);

    if (rc != 0 || exit_rc != 0 || strcmp(g_cap, expected) != 0 ||
        wk->wkbi_bc_exec_count == 0 || wk->wkbi_bc_fallback_count != 0)
    {
        printf("    rc=%d exit_rc=%d exec=%d fallback=%d\n", rc, exit_rc,
               wk->wkbi_bc_exec_count, wk->wkbi_bc_fallback_count);
        printf("    expected:[%s]\n", expected);
        printf("    got:     [%s]\n", g_cap);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/*  Disassembler-based opcode proof.                                   */
/*                                                                    */
/*  disasm_has matches ": <mnem>" so a query for "CONCAT" does NOT     */
/*  also match the "BCONCAT" line (the disasm format is               */
/*  "OOOO: MNEMONIC ...").                                             */
/* ------------------------------------------------------------------ */

static int disasm_has(const char *disasm, const char *mnem)
{
    char needle[32];
    snprintf(needle, sizeof(needle), ": %s", mnem);
    return strstr(disasm, needle) != NULL;
}

static void disasm_check(struct envblock *env, const char *src,
                         int want_concat, int want_bconcat, const char *tag)
{
    struct irx_bc_execblk *bc = NULL;
    int reason = 0;
    int line = 0;
    int rc;
    char buf[CAPBUF_SIZE];
    char label[160];
    int has_c;
    int has_b;

    rc = irx_bc_compile(env, src, (int)strlen(src), &bc, &reason, &line);
    if (rc != 0 || bc == NULL)
    {
        snprintf(label, sizeof(label), "disasm: %s (compile rc=%d)", tag, rc);
        CHECK(0, label);
        return;
    }

    buf[0] = '\0';
    irx_bc_disasm(bc, buf, sizeof(buf));
    has_c = disasm_has(buf, "CONCAT");
    has_b = disasm_has(buf, "BCONCAT");

    snprintf(label, sizeof(label), "disasm: %s", tag);
    CHECK(has_c == want_concat && has_b == want_bconcat, label);
    if (has_c != want_concat || has_b != want_bconcat)
    {
        printf("    want CONCAT=%d BCONCAT=%d, got CONCAT=%d BCONCAT=%d\n",
               want_concat, want_bconcat, has_c, has_b);
        printf("    disasm:\n%s", buf);
    }

    {
        void *p = bc;
        irxstor(RXSMFRE, 0, &p, env);
    }
}

/* ------------------------------------------------------------------ */
/*  Codegen proof: abuttal -> CONCAT, blank -> BCONCAT, mixed -> both. */
/* ------------------------------------------------------------------ */

static void test_codegen(struct envblock *env)
{
    printf("\n[codegen: OP_CONCAT (abuttal) vs OP_BCONCAT (blank)]\n");

    /* Pure abuttal: 'a'v'b' — three adjacent terms, no blanks, no '||'.
     * Two junctions, both OP_CONCAT, no OP_BCONCAT. */
    disasm_check(env, "say 'a'v'b'", 1, 0, "'a'v'b' -> CONCAT, no BCONCAT");

    /* Pure blank concatenation: two symbols separated by whitespace. */
    disasm_check(env, "say a b", 0, 1, "a b -> BCONCAT, no CONCAT");

    /* Mixed: '<'a'>' is abuttal (CONCAT), ' b' is blank (BCONCAT). */
    disasm_check(env, "say '<'a'>' b", 1, 1, "'<'a'>' b -> CONCAT and BCONCAT");

    /* Explicit '||' is unaffected: still OP_CONCAT, no blank. */
    disasm_check(env, "say a||b", 1, 0, "a||b -> CONCAT, no BCONCAT");

    /* Number abuttal string: the min2 junction 1.0''loop pattern. */
    disasm_check(env, "say 1.0'x'", 1, 0, "1.0'x' -> CONCAT, no BCONCAT");
}

/* ------------------------------------------------------------------ */
/*  The WP-BC-RT01 repros land here as regression tests.               */
/* ------------------------------------------------------------------ */

/* internals/diag/wp-bc-rt01-b1.rexx — clean abuttal root-cause demo. */
static const char B1_SRC[] =
    "v='X'\n"
    "say 'a'v'b'\n"
    "say '['v']'\n";

/* internals/diag/wp-bc-rt01-min2.rexx — minimal RC24 repro.
 * Pre-fix bytecode: avar. default becomes "1.0  1" -> RC24 on the *1.1. */
static const char MIN2_SRC[] =
    "loop=1\n"
    "avar.=1.0''loop\n"
    "say 'avar.1.2=['avar.1.2']'\n"
    "avar.1.2=avar.1.2*1.1\n"
    "say 'result=['avar.1.2']'\n";

static void test_repros(struct envblock *env)
{
    printf("\n[WP-BC-RT01 repros: b1 and min2]\n");

    /* b1: abuttal now concatenates with no blank, identical to token-walk. */
    equiv(env, B1_SRC, "b1");
    bc_exact(env, B1_SRC, "aXb\n[X]\n", "b1 -> aXb / [X]");

    /* min2: the stem default is a valid number "1.01"; the *1.1 no longer
     * sees the blank-poisoned "1.0  1" and the program completes RC=0. */
    equiv(env, MIN2_SRC, "min2");
    bc_exact(env, MIN2_SRC, "avar.1.2=[1.01]\nresult=[1.111]\n",
             "min2 -> 1.01 / 1.111, RC=0 (no RC24)");
}

/* ------------------------------------------------------------------ */
/*  Equivalence across concatenation variants (CON-18).                */
/* ------------------------------------------------------------------ */

static void test_equivalence(struct envblock *env)
{
    printf("\n[equivalence: concatenation variants vs token-walk]\n");

    /* Abuttal of a literal and a variable, both orders. */
    equiv(env, "v='X'\nsay 'a'v", "literal then var abuttal");
    equiv(env, "v='X'\nsay v'b'", "var then literal abuttal");

    /* Blank concatenation stays a single blank. */
    equiv(env, "a=1\nb=2\nsay a b", "blank concat of two vars");

    /* Mixed abuttal and blank in one expression. */
    equiv(env, "v='X'\nsay '['v']' v", "mixed abuttal + blank");

    /* Three-way abuttal chain. */
    equiv(env, "a='1'\nb='2'\nc='3'\nsay a||b||c", "explicit || chain");
    equiv(env, "a='1'\nsay '['a']['a']'", "multi-junction abuttal chain");

    /* Abuttal in an assignment RHS, then displayed. */
    equiv(env, "loop=2\nx='v'loop'w'\nsay x", "abuttal in assignment RHS");

    /* Numeric abuttal that feeds arithmetic (the min2 shape, simple var). */
    equiv(env, "n.=1.0''2\nsay n.5+1", "numeric abuttal into arithmetic");
}

/* ------------------------------------------------------------------ */
/*  ADDRESS() and TRACE() behind another term (rekx370#355).          */
/*                                                                    */
/*  TRACE and ADDRESS are instruction keywords and end an expression,  */
/*  but directly followed by '(' they are function calls.  bc_exact   */
/*  proves the exec stays on the bytecode path; the internal function */
/*  call after it is what failed with RC24 in the token-walk.         */
/* ------------------------------------------------------------------ */

#define CALL_F "say f()\nexit\nf: return 1\n"

static void test_bif_after_term(struct envblock *env)
{
    printf("\n[ADDRESS() / TRACE() behind another term]\n");

    bc_exact(env, "address foo\nsay 'a='address()\n" CALL_F,
             "a=FOO\n1\n", "'a='address() abuttal");
    bc_exact(env, "address foo\nsay 'a=' address()\n" CALL_F,
             "a= FOO\n1\n", "'a=' address() blank");
    bc_exact(env, "trace n\nsay 'a='trace()\n" CALL_F,
             "a=N\n1\n", "'a='trace() abuttal");
    bc_exact(env, "trace n\nsay 'a=' trace()\n" CALL_F,
             "a= N\n1\n", "'a=' trace() blank");

    bc_exact(env, "address foo\nsay 'a',\n    address()\n" CALL_F,
             "a FOO\n1\n", "address() after a continuation comma");
    bc_exact(env, "trace n\nsay 'a',\n    trace()\n" CALL_F,
             "a N\n1\n", "trace() after a continuation comma");

    /* The instructions still end the expression or the clause. */
    bc_exact(env, "if 1 then address foo\nsay address()\n", "FOO\n",
             "THEN ADDRESS env");
    bc_exact(env, "if 0 then nop\nelse address foo\nsay address()\n",
             "FOO\n", "ELSE ADDRESS env");
    bc_exact(env, "if 1 then trace o\nsay trace()\n", "O\n",
             "THEN TRACE option");
    bc_exact(env, "if 0 then nop\nelse trace o\nsay trace()\n", "O\n",
             "ELSE TRACE option");
    bc_exact(env, "say 'x',\n    ; address foo\nsay address()\n",
             "x\nFOO\n", "ADDRESS after a continuation comma and ';'");
    equiv(env, "e='FOO'\naddress (e)\nsay address()", "ADDRESS (expr)");
    equiv(env, "if 1 then address ('FOO')\nsay address()",
          "THEN ADDRESS (expr)");
}

/* ------------------------------------------------------------------ */
/*  Keywords are not reserved (rekx370#366)                           */
/*                                                                    */
/*  TO, BY, FOR, WHILE and UNTIL are reserved within a DO             */
/*  instruction, THEN within the expression of IF and WHEN            */
/*  (SC28-1883-0); everywhere else these and all other keywords name   */
/*  variables.  The expected output is checked on both paths: a       */
/*  comparison of the two passes when both are wrong.                 */
/* ------------------------------------------------------------------ */

static const char *const g_words[] = {
    "then", "else", "end", "when", "otherwise", "to", "by", "for",
    "while", "until", "forever", "if", "do", "say", "select", "exit",
    "iterate", "leave", "nop", "call", "return", "procedure", "parse",
    "drop", "signal", "trace", "address", "arg", "numeric"};

#define WORD_COUNT ((int)(sizeof(g_words) / sizeof(g_words[0])))

static int is_do_word(const char *w)
{
    return strcmp(w, "to") == 0 || strcmp(w, "by") == 0 ||
           strcmp(w, "for") == 0 || strcmp(w, "while") == 0 ||
           strcmp(w, "until") == 0;
}

/* The token walk runs src with RC=0 and prints exactly expected. */
static void tw_exact(struct envblock *env, const char *src,
                     const char *expected, const char *tag)
{
    struct irx_wkblk_int *wk = (struct irx_wkblk_int *)env->envblock_workblok_ext;
    int exit_rc = 0;
    int rc;
    char label[160];

    cap_reset();
    wk->wkbi_use_bytecode = 0;
    rc = irx_exec_run(src, (int)strlen(src), NULL, 0, &exit_rc, env);

    snprintf(label, sizeof(label), "tw-exact: %s", tag);
    CHECK(rc == 0 && exit_rc == 0 && strcmp(g_cap, expected) == 0, label);
    if (rc != 0 || exit_rc != 0 || strcmp(g_cap, expected) != 0)
    {
        printf("    rc=%d exit_rc=%d\n", rc, exit_rc);
        printf("    expected:[%s]\n", expected);
        printf("    got:     [%s]\n", g_cap);
    }
}

static void both_exact(struct envblock *env, const char *src,
                       const char *expected, const char *tag)
{
    bc_exact(env, src, expected, tag);
    tw_exact(env, src, expected, tag);
}

/* Both paths end with an error before anything is printed. */
static void both_fail(struct envblock *env, const char *src, const char *tag)
{
    struct irx_wkblk_int *wk = (struct irx_wkblk_int *)env->envblock_workblok_ext;

    for (int bc = 0; bc <= 1; bc++)
    {
        int exit_rc = 0;
        int rc;
        char label[160];

        cap_reset();
        wk->wkbi_use_bytecode = bc;
        rc = irx_exec_run(src, (int)strlen(src), NULL, 0, &exit_rc, env);
        wk->wkbi_use_bytecode = 0;

        snprintf(label, sizeof(label), "%s error: %s",
                 bc ? "bc" : "tw", tag);
        CHECK(rc != 0 && g_cap_len == 0, label);
    }
}

/* One word behind a term, in the places where an expression can stand.
 * fmt takes the word twice. */
static void word_case(struct envblock *env, const char *fmt, const char *word,
                      const char *expected, const char *where)
{
    char src[256];
    char tag[96];

    snprintf(src, sizeof(src), fmt, word, word);
    snprintf(tag, sizeof(tag), "%s %s", word, where);
    both_exact(env, src, expected, tag);
}

static void test_keyword_variables(struct envblock *env)
{
    printf("\n[variables named like a keyword]\n");

    for (int i = 0; i < WORD_COUNT; i++)
    {
        const char *w = g_words[i];

        word_case(env, "%s='v'\nsay 'a' %s 'z'", w, "a v z\n",
                  "between terms");
        word_case(env, "%s='v'\nsay 'a',\n    %s", w, "a v\n",
                  "after a continuation comma");
        word_case(env, "do 1\n  %s='v'\n  say 'a' %s\nend\nsay 'n'", w,
                  "a v\nn\n", "in a DO body");
        word_case(env, "if 0 then nop\n%s='v'\nsay 'a' %s", w, "a v\n",
                  "behind an IF");
        word_case(env,
                  "select\nwhen 0 then nop\notherwise\n  %s='v'\n"
                  "  say 'a' %s\nend",
                  w, "a v\n", "behind OTHERWISE");
        word_case(env,
                  "%s='v'\ndo while 0\n  say 'x' %s\nend\nsay 'n'", w, "n\n",
                  "in a skipped block");

        if (strcmp(w, "then") != 0)
        {
            word_case(env, "%s='v'\nif 'a' %s = 'a v' then say 'y'", w,
                      "y\n", "in an IF condition");
            word_case(env,
                      "%s='v'\nselect\nwhen 'a' %s = 'a v' then say 'y'\nend",
                      w, "y\n", "in a WHEN condition");
        }
        if (!is_do_word(w))
        {
            word_case(env,
                      "%s='v'\ndo while 'a' %s = 'a v'\n  say 'y'\n"
                      "  leave\nend",
                      w, "y\n", "in a WHILE condition");
            /* n bounds the loop when the condition never holds. */
            word_case(env,
                      "%s='v'\nn=0\ndo until 'a' %s = 'a v'\n  n=n+1\n"
                      "  say 'y'\n  if n > 1 then leave\nend",
                      w, "y\n", "in an UNTIL condition");
        }
    }

    /* The examples of the issue. */
    both_exact(env, "to='bob'; say 'mail' to", "mail bob\n", "mail to");
    both_exact(env, "by=2; x='a' by; say x", "a 2\n", "x='a' by");
    both_exact(env, "address='Main'; say 'at' address", "at Main\n",
               "at address");
    both_exact(env, "trace=5; say 'v' trace", "v 5\n", "v trace");
    both_exact(env, "end=5; say 'last' end 'x'", "last 5 x\n", "last end x");
}

/* A skipped block ends at its own END, not at a variable named END. */
static void test_skipped_blocks(struct envblock *env)
{
    printf("\n[END of a skipped block]\n");

    both_exact(env, "do while 0; say 'last' end 'x'; end\nsay 'n'", "n\n",
               "'last' end 'x'");
    both_exact(env, "do while 0; say then end; end\nsay 'n'", "n\n",
               "then end");
    both_exact(env, "do while 0; say else do; end\nsay 'n'", "n\n",
               "else do");
    both_exact(env, "do while 0; say otherwise end; end\nsay 'n'", "n\n",
               "otherwise end");
    both_exact(env, "if 0 then do\n  say then end\nend\nsay 'n'", "n\n",
               "THEN DO skipped");
    /* THEN on its own line always takes the token walk. */
    tw_exact(env,
             "do while 0\n  if 1\n  then do\n    nop\n  end\nend\nsay 'n'",
             "n\n", "THEN on its own line");
    both_exact(env,
               "do while 0; if 1 then nop else do; nop; end; end\nsay 'n'",
               "n\n", "ELSE DO behind NOP");
    both_exact(env,
               "do while 0\n  select\n    when 0 then do\n      nop\n"
               "    end\n    otherwise do\n      nop\n    end\n  end\n"
               "end\nsay 'n'",
               "n\n", "SELECT inside a skipped block");
}

/* The sub-keywords of DO, IF and WHEN keep their meaning. */
static void test_sub_keywords(struct envblock *env)
{
    printf("\n[sub-keywords of DO, IF and WHEN]\n");

    both_exact(env, "do i = 1 to 3\n  say i\nend", "1\n2\n3\n", "TO");
    both_exact(env, "do i = 1 to 5 by 2\n  say i\nend", "1\n3\n5\n", "BY");
    /* FOR: the token walk ignores it, with or without this change. */
    bc_exact(env, "do i = 1 to 5 for 2\n  say i\nend", "1\n2\n", "FOR");
    both_exact(env, "n=0\ndo while n < 2\n  n = n + 1\n  say n\nend",
               "1\n2\n", "WHILE");
    both_exact(env, "n=0\ndo until n = 2\n  n = n + 1\n  say n\nend",
               "1\n2\n", "UNTIL");
    both_exact(env, "do forever\n  leave\nend\nsay 'n'", "n\n", "FOREVER");
    both_exact(env, "do to = 1 to 2\n  say to\nend", "1\n2\n",
               "TO as the control variable");
    both_exact(env, "to='v'\ndo i = 1 to 2\n  say i to\nend", "1 v\n2 v\n",
               "TO in the loop body");
    both_fail(env, "do i = 1 to length(x to)\n  say i\nend",
              "TO as a function argument in a DO");

    both_exact(env, "if 1 then say 'y'", "y\n", "IF THEN");
    both_exact(env, "if 1,\n  then say 'y'", "y\n",
               "IF, continuation comma, THEN");
    both_exact(env, "select\nwhen 1,\n  then say 'y'\nend", "y\n",
               "WHEN, continuation comma, THEN");
    both_exact(env, "if 1 then say 'x'; else say 'y'", "x\n", "; ELSE");
    both_exact(env, "if 0 then say 'x'; else say 'y'", "y\n", "; ELSE taken");

    /* Without the ';' ELSE and END belong to the expression. */
    both_exact(env, "if 1 then say 'x' else say 'y'", "x ELSE SAY y\n",
               "ELSE without ';'");
    both_exact(env, "do 1\n  say 'x' end\nend", "x END\n", "END without ';'");
    both_fail(env, "do i = 1 to 2; say i end", "DO without END");
    both_fail(env, "select; when 1 then say 'a'", "SELECT without END");
}

/* Once a WHEN has matched, nothing runs up to the END of its SELECT. */
static void test_select_after_match(struct envblock *env)
{
    printf("\n[SELECT: behind the WHEN that matched]\n");

    /* The example of the issue. */
    both_exact(env,
               "select\n  when 1 then say 'w'\n  otherwise\n    say 'o1'\n"
               "    say 'o2'\n    say 'o3'\nend\nsay 'z'",
               "w\nz\n", "OTHERWISE list");
    both_exact(env,
               "select; when 1 then say 'w'; otherwise; say 'o1'; say 'o2';"
               " say 'o3'; end; say 'z'",
               "w\nz\n", "OTHERWISE list on one line");

    /* Further WHENs behind the one that matched. */
    both_exact(env,
               "select\n  when 1 then say 'a'\n  when 1 then say 'b'\n"
               "  otherwise\n    say 'o1'\n    say 'o2'\nend\nsay 'z'",
               "a\nz\n", "first of two WHEN");
    both_exact(env,
               "select; when 1 then say 'a'; when 1 then say 'b'; otherwise;"
               " say 'o1'; say 'o2'; end; say 'z'",
               "a\nz\n", "first of two WHEN on one line");
    both_exact(env,
               "select\n  when 1 then say 'a'\n  when 1 then say 'b'\n"
               "  when 1 then say 'c'\n  otherwise\n    say 'o1'\n"
               "    say 'o2'\nend\nsay 'z'",
               "a\nz\n", "first of three WHEN");
    both_exact(env,
               "select\n  when 0 then say 'a'\n  when 1 then say 'b'\n"
               "  when 1 then say 'c'\n  otherwise\n    say 'o1'\nend\n"
               "say 'z'",
               "b\nz\n", "second of three WHEN");
    both_exact(env,
               "select\n  when 1 then\n    say 'a'\n  when 1 then\n"
               "    say 'b'\nend\nsay 'z'",
               "a\nz\n", "no OTHERWISE, THEN at a line end");
    both_exact(env,
               "select\n  when 1 then say 'a'\n  when 1/0 then say 'b'\n"
               "end\nsay 'z'",
               "a\nz\n", "later condition is not evaluated");

    /* DO blocks in the matched and in the skipped branches. */
    both_exact(env,
               "select\n  when 1 then do\n    say 'a1'\n    say 'a2'\n"
               "  end\n  when 1 then say 'b'\n  otherwise\n    say 'o1'\n"
               "    say 'o2'\nend\nsay 'z'",
               "a1\na2\nz\n", "DO in the matched WHEN");
    both_exact(env,
               "select\n  when 1 then say 'a'\n  when 1 then do\n"
               "    say 'b1'\n    say 'b2'\n  end\n  otherwise do\n"
               "    say 'o1'\n    say 'o2'\n  end\nend\nsay 'z'",
               "a\nz\n", "DO in the skipped WHEN");
    both_exact(env,
               "select; when 1 then say 'a'; when 1 then do; say 'b1';"
               " say 'b2'; end; end; say 'z'",
               "a\nz\n", "DO in the skipped WHEN on one line");

    /* No WHEN matched: all of the OTHERWISE list runs. */
    both_exact(env,
               "select\n  when 0 then say 'w'\n  otherwise\n    say 'o1'\n"
               "    say 'o2'\n    say 'o3'\nend\nsay 'z'",
               "o1\no2\no3\nz\n", "no match");
    both_exact(env,
               "select; when 0 then say 'w'; otherwise; say 'o1'; say 'o2';"
               " end; say 'z'",
               "o1\no2\nz\n", "no match on one line");
    both_exact(env, "select\n  when 0 then say 'w'\n  otherwise\nend\nsay 'z'",
               "z\n", "empty OTHERWISE, no match");
    both_exact(env, "select\n  when 1 then say 'w'\n  otherwise\nend\nsay 'z'",
               "w\nz\n", "empty OTHERWISE behind a match");

    /* Nested blocks. */
    both_exact(env,
               "select\n  when 1 then say 'w'\n  otherwise\n    select\n"
               "      when 1 then say 'i'\n      otherwise say 'j'\n"
               "    end\n    do\n      say 'd'\n    end\n    say 'o'\nend\n"
               "say 'z'",
               "w\nz\n", "SELECT and DO behind OTHERWISE");
    both_exact(env,
               "select\n  when 1 then do\n    select\n"
               "      when 1 then say 'i'\n      when 1 then say 'j'\n"
               "      otherwise\n        say 'k'\n        say 'l'\n    end\n"
               "    do\n      say 'd'\n    end\n  end\n  otherwise\n"
               "    say 'o1'\n    say 'o2'\nend\nsay 'z'",
               "i\nd\nz\n", "SELECT and DO in the matched WHEN");
    both_exact(env,
               "select\n  when 1 then select\n    when 1 then say 'i'\n"
               "    otherwise say 'j'\n  end\n  when 1 then say 'b'\n"
               "  otherwise\n    say 'o1'\n    say 'o2'\nend\nsay 'z'",
               "i\nz\n", "SELECT as the THEN instruction");
    both_exact(env,
               "select\n  when 1 then say 'w'\n  otherwise\n"
               "    say 'last' end 'x'\n    say 'o2'\nend\nsay 'z'",
               "w\nz\n", "variable END behind OTHERWISE");

    /* In a loop: the SELECT frame is gone after every pass. */
    both_exact(env,
               "do i = 1 to 4\n  say 'i' i\n  select\n"
               "    when i < 3 then iterate\n    otherwise\n"
               "      say 'o' i\n      leave\n  end\n  say 'n' i\nend\n"
               "say 'z' i",
               "i 1\ni 2\ni 3\no 3\nz 3\n",
               "ITERATE in WHEN, LEAVE behind OTHERWISE");
    both_exact(env,
               "do i = 1 to 3\n  select\n    when i < 3 then say 'w' i\n"
               "    otherwise\n      say 'o' i\n      leave\n  end\n"
               "  say 'n' i\nend\nsay 'z' i",
               "w 1\nn 1\nw 2\nn 2\no 3\nz 3\n",
               "skipped LEAVE behind OTHERWISE");
    both_exact(env,
               "do i = 1 to 3\n  select\n    when i < 3 then say 'w' i\n"
               "    otherwise\n      say 'o1'\n      say 'o2'\n  end\nend\n"
               "say 'z'",
               "w 1\nw 2\no1\no2\nz\n", "SELECT in a loop");

    /* The frame is popped for an enclosing IF and a calling routine. */
    both_exact(env,
               "if 1 then select\n  when 1 then say 'w'\n  otherwise\n"
               "    say 'o1'\n    say 'o2'\nend\nelse say 'e'\nsay 'z'",
               "w\nz\n", "SELECT as the THEN of an IF");
    both_exact(env,
               "call s\nsay 'z'\nexit\ns:\nselect\n  when 1 then say 'w'\n"
               "  otherwise\n    say 'o1'\n    say 'o2'\nend\nreturn",
               "w\nz\n", "SELECT in a routine");

    /* An IF behind the skipped OTHERWISE is not run either. */
    both_exact(env,
               "select\n  when 1 then say 'w'\n  otherwise\n    say 'o1'\n"
               "    if 1 then say 't'\n    else say 'e'\nend\nsay 'z'",
               "w\nz\n", "IF ELSE behind OTHERWISE");
    both_exact(env,
               "select\n  when 1 then say 'w'\n  otherwise\n    if 0 then do\n"
               "      say 't'\n    end\n    else do\n      say 'e'\n    end\n"
               "end\nsay 'z'",
               "w\nz\n", "IF ELSE DO behind OTHERWISE");
}

/* ------------------------------------------------------------------ */
/*  IF and SELECT in a branch that is not taken (rekx370#379, #381)   */
/* ------------------------------------------------------------------ */

/* Run a format with three flags a, b, c set in front of it. */
static void with_flags(struct envblock *env, int a, int b, int c,
                       const char *body, const char *expected, const char *tag)
{
    char src[512];
    char label[80];

    snprintf(src, sizeof(src), "a = %d; b = %d; c = %d\n%s", a, b, c, body);
    snprintf(label, sizeof(label), "%s, a b c = %d %d %d", tag, a, b, c);
    both_exact(env, src, expected, label);
}

static void test_skipped_if_select(struct envblock *env)
{
    printf("\n[IF and SELECT in a branch that is not taken]\n");

    /* The four execs of #379. */
    both_exact(env,
               "if 0 then if 1 then say 'a'\nelse say 'b'\nsay 'z'",
               "z\n", "IF ELSE behind THEN");
    both_exact(env,
               "if 0 then if 1 then do\n  say 'a'\n  say 'b'\nend\nsay 'z'",
               "z\n", "IF DO behind THEN");
    both_exact(env,
               "if 1 then say 'x'\nelse if 1 then do\n  say 'a'\n"
               "  say 'b'\nend\nsay 'z'",
               "x\nz\n", "IF DO behind ELSE");
    both_exact(env,
               "select\nwhen 0 then if 1 then say 'a'\n  else say 'b'\n"
               "otherwise say 'o'\nend\nsay 'z'",
               "o\nz\n", "IF ELSE behind WHEN THEN");

    /* The example of #381 and its two variants. */
    both_exact(env,
               "if 0 then select\n  when 1 then say 'in'\nend\nsay 'z'",
               "z\n", "SELECT behind THEN");
    both_exact(env,
               "if 1 then say 'y'\nelse select\n  when 1 then say 'in'\n"
               "end\nsay 'z'",
               "y\nz\n", "SELECT behind ELSE");
    both_exact(env,
               "i = 1\nselect\n  when i=2 then select\n"
               "    when 0 then nop\n    otherwise\n      say 'in1'\n"
               "      say 'in2'\n  end\n  when i=1 then say 'one'\n"
               "  otherwise say 'other'\nend\nsay 'z'",
               "one\nz\n", "SELECT behind WHEN THEN");

    /* Three IFs, each with its ELSE: every ELSE has to find its IF. */
    {
        static const char *body =
            "if a then\n  if b then\n    if c then say 'p'\n"
            "    else say 'q'\n  else say 'r'\nelse say 's'\nsay 'z'";

        with_flags(env, 0, 1, 1, body, "s\nz\n", "three IF ELSE");
        with_flags(env, 1, 0, 1, body, "r\nz\n", "three IF ELSE");
        with_flags(env, 1, 1, 0, body, "q\nz\n", "three IF ELSE");
        with_flags(env, 1, 1, 1, body, "p\nz\n", "three IF ELSE");
    }
    /* The same on one line, and nested in a branch that is skipped. */
    both_exact(env,
               "if 0 then if 1 then if 1 then say 'p'; else say 'q';"
               " else say 'r'; else say 's'; say 'z'",
               "s\nz\n", "three IF ELSE on one line");
    both_exact(env,
               "if 0 then if 1 then if 1 then say 'p'; else say 'q';"
               " else say 'r'; say 'z'",
               "z\n", "outer IF without ELSE");
    both_exact(env,
               "if 0 then if 1 then if 1 then say 'p'; say 'z'",
               "z\n", "no ELSE at all");
    both_exact(env,
               "if 0 then if 1 then say 'a'\nsay 'z1'\nsay 'z2'",
               "z1\nz2\n", "the clause behind the IF runs");
    both_fail(env, "if 0 then if 1\nsay 'z'", "skipped IF without THEN");

    /* ELSE IF chain. */
    {
        static const char *body =
            "if a then say 'x'\nelse if b then say 'y'\n"
            "else if c then do\n  say 'w1'\n  say 'w2'\nend\n"
            "else say 'v'\nsay 'z'";

        with_flags(env, 1, 1, 1, body, "x\nz\n", "ELSE IF chain");
        with_flags(env, 0, 1, 1, body, "y\nz\n", "ELSE IF chain");
        with_flags(env, 0, 0, 1, body, "w1\nw2\nz\n", "ELSE IF chain");
        with_flags(env, 0, 0, 0, body, "v\nz\n", "ELSE IF chain");
    }

    /* DO and SELECT as the instruction of the inner IF. */
    both_exact(env,
               "if 0 then if 1 then do\n  say 'a'\nend\nelse do\n"
               "  say 'b'\n  say 'c'\nend\nelse say 'e'\nsay 'z'",
               "e\nz\n", "inner IF with DO and ELSE DO");
    both_exact(env,
               "if 0 then if 1 then select\n  when 1 then say 'a'\n"
               "  otherwise say 'b'\nend\nelse select\n"
               "  when 1 then say 'c'\nend\nsay 'z'",
               "z\n", "inner IF with SELECT and ELSE SELECT");
    both_exact(env,
               "if 0 then if 1 then do; if 1 then say 'a'; else say 'b';"
               " end; else do i = 1 to 2; say i; end; say 'z'",
               "z\n", "IF inside the DO of the inner IF");
    both_exact(env,
               "select; when 0 then if 1 then select; when 1 then say 'a';"
               " end; else do; say 'b'; end; when 1 then say 'w';"
               " otherwise say 'o'; end; say 'z'",
               "w\nz\n", "IF with SELECT behind WHEN on one line");

    /* THEN and ELSE on lines of their own.  The compiler leaves a THEN
     * at the start of a line to the token walk, so no bc_exact here. */
    {
        static const char *src =
            "if 0 then\n  if 1\n  then\n    say 'a'\n  else\n"
            "    say 'b'\nsay 'z'";

        tw_exact(env, src, "z\n", "THEN and ELSE on their own lines");
        equiv(env, src, "THEN and ELSE on their own lines");
    }

    /* Names that look like keywords. */
    both_exact(env,
               "if = 1; else = 2\nif 0 then if if then else = 3\n"
               "say else\nsay 'z'",
               "2\nz\n", "variables IF and ELSE");
}

/* ------------------------------------------------------------------ */
/*  main                                                              */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/*  Clause ends around THEN and ELSE (rekx370#383, #384, #385)        */
/*                                                                    */
/*  A ';' and a line end are both clause ends, and a null clause is   */
/*  not an instruction (SC28-1883-0, IF, note 1).                     */
/* ------------------------------------------------------------------ */

struct clause_case
{
    const char *tag;
    const char *src;
    const char *expected; /* for an error: what is printed before it */
};

static const struct clause_case g_clause_ok[] = {
    /* #383: ';' and a line end in front of ELSE */
    {"ELSE of the inner IF", "if 1 then\n  if 0 then say 'a';\n  else say 'b';\nsay 'z'", "b\nz\n"},
    {"ELSE in a skipped IF", "if 0 then if 1 then say 'a';\nelse say 'b'\nsay 'z'", "z\n"},
    {"ELSE of a single IF", "if 0 then say 'a';\nelse say 'b'\nsay 'z'", "b\nz\n"},
    {"ELSE behind null clauses", "if 0 then do; say 'a'; end;\n;\nelse say 'b'\nsay 'z'", "b\nz\n"},
    /* #384: a clause end in front of THEN */
    {"THEN at the start of a line", "if 1\nthen say 5\nsay 'z'", "5\nz\n"},
    {"';' in front of THEN", "if 1; then say 'a'\nsay 'z'", "a\nz\n"},
    {"';' in front of THEN, not taken", "if 0; then say 'a'\nsay 'z'", "z\n"},
    {"WHEN, THEN on the next line", "select\nwhen 1\nthen say 5\nend\nsay 'z'", "5\nz\n"},
    {"WHEN, ';' in front of THEN", "select; when 1; then say 'a'; end\nsay 'z'", "a\nz\n"},
    {"THEN DO on a new line", "if 1\nthen do; say 'a'; end\nsay 'z'", "a\nz\n"},
    {"skipped DO, THEN on a new line", "if 0 then do; if 1\nthen do; say 'x'; end; end\nsay 'z'", "z\n"},
    /* #385: a ';' behind THEN or ELSE is not an instruction */
    {"THEN; not taken", "if 0 then; say 'a'\nsay 'z'", "z\n"},
    {"THEN; taken", "if 1 then; say 'a'\nsay 'z'", "a\nz\n"},
    {"ELSE; not taken", "if 1 then say 'a'; else; say 'b'\nsay 'z'", "a\nz\n"},
    {"ELSE; taken", "if 0 then say 'a'; else; say 'b'\nsay 'z'", "b\nz\n"},
    {"several null clauses", "if 0 then;\n\n; say 'a'\nsay 'z'", "z\n"},
    {"THEN; DO", "if 0 then;\ndo; say 'a'; end; else;\ndo; say 'b'; end\nsay 'z'", "b\nz\n"},
    {"THEN; LEAVE", "do i=1 to 3; if i=2 then; leave; say i; end", "1\n"},
    {"nested, skipped", "if 0 then if 1 then; say 'a'; else; say 'b'\nsay 'z'", "z\n"},
    {"nested, two ELSE", "if 0 then if 1 then; say 'a'; else; say 'b'; else; say 'c'\nsay 'z'", "c\nz\n"},
    {"WHEN THEN; not taken", "select; when 0 then; say 'a'; otherwise say 'b'; end\nsay 'z'", "b\nz\n"},
    {"WHEN THEN; taken", "select; when 1 then; say 'a'; otherwise say 'b'; end\nsay 'z'", "a\nz\n"},
    {"skipped SELECT, THEN;", "if 0 then; select; when 1; then; say 'a'; end\nsay 'z'", "z\n"},
    /* NOP is an instruction, and so is an assignment to a keyword */
    {"THEN NOP", "if 1 then nop; else say 'b'\nsay 'z'", "z\n"},
    {"variable named then", "then=9; if then=9; then say then\nsay 'z'", "9\nz\n"},
    {"assignment to else", "if 1 then say 'a'; else=3; say else\nsay 'z'", "a\n3\nz\n"},
    {"assignment to end", "if 1 then; end=4; say end\nsay 'z'", "4\nz\n"}};

/* A THEN or ELSE with no instruction behind it. */
static const struct clause_case g_clause_bad[] = {
    {"IF taken, end of source", "say 'x'; if 1 then;", "x\n"},
    {"IF not taken, end of source", "say 'x'; if 0 then;", "x\n"},
    {"IF taken, ELSE", "say 'x'; if 1 then; else say 'b'", "x\n"},
    {"IF not taken, ELSE", "say 'x'; if 0 then; else say 'b'", "x\n"},
    {"IF taken, END", "do i=1 to 3; say i; if 1 then; end", "1\n"},
    {"IF not taken, END", "do i=1 to 3; say i; if 0 then; end", "1\n"},
    {"IF, END on the next line", "do i=1 to 3; say i; if i=2 then\nend", "1\n"},
    {"ELSE taken, end of source", "say 'x'; if 0 then say 'a'; else;", "x\n"},
    {"ELSE not taken, end of source", "say 'x'; if 1 then say 'a'; else;", "x\na\n"},
    {"ELSE taken, END", "do; if 0 then say 'a'; else; end", ""},
    {"ELSE not taken, END", "do; if 1 then say 'a'; else; end", "a\n"},
    {"skipped nested IF", "say 'x'; if 0 then if 1 then; else nop", "x\n"},
    {"THEN THEN", "say 'x'; if 1 then then say 'a'", "x\n"},
    {"ELSE THEN", "say 'x'; if 0 then nop; else then say 'a'", "x\n"},
    {"ELSE ELSE", "say 'x'; if 0 then nop; else; else say 'a'", "x\n"},
    {"WHEN taken, WHEN", "select; when 1 then; when 1 then say 'b'; end", ""},
    {"WHEN not taken, WHEN", "select; when 0 then; when 1 then say 'b'; end", ""},
    {"WHEN taken, OTHERWISE", "select; when 1 then; otherwise say 'o'; end", ""},
    {"WHEN not taken, OTHERWISE", "select; when 0 then; otherwise say 'o'; end", ""},
    {"WHEN taken, END", "select; when 1 then; end", ""},
    {"WHEN not taken, END", "select; when 0 then; end", ""}};

#define CASE_COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* Both paths print exactly expected and then end with an error. */
static void both_stop(struct envblock *env, const struct clause_case *c)
{
    struct irx_wkblk_int *wk = (struct irx_wkblk_int *)env->envblock_workblok_ext;

    for (int bc = 0; bc <= 1; bc++)
    {
        int exit_rc = 0;
        int rc;
        char label[160];

        cap_reset();
        wk->wkbi_use_bytecode = bc;
        rc = irx_exec_run(c->src, (int)strlen(c->src), NULL, 0, &exit_rc, env);
        wk->wkbi_use_bytecode = 0;

        snprintf(label, sizeof(label), "%s error: %s", bc ? "bc" : "tw",
                 c->tag);
        CHECK(rc != 0 && strcmp(g_cap, c->expected) == 0, label);
        if (rc == 0 || strcmp(g_cap, c->expected) != 0)
        {
            printf("    rc=%d\n", rc);
            printf("    expected:[%s]\n", c->expected);
            printf("    got:     [%s]\n", g_cap);
        }
    }
}

static void test_clause_ends(struct envblock *env)
{
    printf("\n[clause ends around THEN and ELSE]\n");

    for (int i = 0; i < CASE_COUNT(g_clause_ok); i++)
    {
        both_exact(env, g_clause_ok[i].src, g_clause_ok[i].expected,
                   g_clause_ok[i].tag);
    }
    for (int i = 0; i < CASE_COUNT(g_clause_bad); i++)
    {
        both_stop(env, &g_clause_bad[i]);
    }

    /* The token walk cannot run these two: an internal function call
     * ends there with RC=24 (rekx370#263). */
    bc_exact(env, "if 1\nthen say f()\nexit\nf: return 5", "5\n",
             "THEN on a new line, function call");
    bc_exact(env, "select\nwhen 1\nthen say f()\nend\nexit\nf: return 5", "5\n",
             "WHEN, THEN on a new line, function call");
}

int main(void)
{
    struct envblock *env = NULL;
    struct irxexte *exte;
    int rc;

    printf("=== WP-BC-RT02: abuttal vs blank concatenation ===\n");

    rc = irxinit(NULL, &env);
    if (rc != 0 || env == NULL)
    {
        fprintf(stderr, "tstbcat: irxinit failed rc=%d\n", rc);
        return 1;
    }

    exte = (struct irxexte *)env->envblock_irxexte;
    if (exte != NULL)
    {
        exte->io_routine = (void *)capture_io;
    }

    test_codegen(env);
    test_repros(env);
    test_equivalence(env);
    test_bif_after_term(env);
    test_keyword_variables(env);
    test_skipped_blocks(env);
    test_sub_keywords(env);
    test_select_after_match(env);
    test_skipped_if_select(env);
    test_clause_ends(env);

    irxterm(env);

    printf("\n--- Results: %d/%d passed", tests_passed, tests_run);
    if (tests_failed > 0)
    {
        printf(", %d FAILED", tests_failed);
    }
    printf(" ---\n");

    return tests_failed > 0 ? 1 : 0;
}
