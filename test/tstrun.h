/* ------------------------------------------------------------------ */
/*  tstrun.h - run an exec on both paths and check what it did        */
/*                                                                    */
/*  Shared by the tst*.c files that include it.  Each is one          */
/*  translation unit, so state and functions are static.              */
/* ------------------------------------------------------------------ */

#ifndef TSTRUN_H
#define TSTRUN_H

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

static int capture_io(int function, lstr_t *data, struct envblock *envblock)
{
    (void)envblock;
    int n = (data != NULL && lstr_data(data) != NULL) ? (int)lstr_len(data) : -1;

    /* One line per SAY; what does not fit is left out. */
    if (function == RXFWRITE && n >= 0 && g_cap_len + n + 1 < CAPBUF_SIZE)
    {
        memcpy(g_cap + g_cap_len, lstr_data(data), (size_t)n);
        g_cap_len += n;
        g_cap[g_cap_len++] = '\n';
        g_cap[g_cap_len] = '\0';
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
static inline void expect_error(const char *src, int code, const char *tag)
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

#endif /* TSTRUN_H */
