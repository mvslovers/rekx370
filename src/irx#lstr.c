/* ------------------------------------------------------------------ */
/*  irxlstr.c - REXX/370 <-> lstring370 adapter                       */
/*                                                                    */
/*  Implements the allocator bridge that routes lstring370 storage    */
/*  operations through irxstor, plus the REXX-specific extensions    */
/*  (_Lisnum, irx_datatype) that live on top of the generic library. */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                            */
/* ------------------------------------------------------------------ */

#include <ctype.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "irx.h"
#include "irxfunc.h"
#include "irxlstr.h"
#include "irxtokn.h"
#include "irxwkblk.h"
#include "lstr.h"

/* ------------------------------------------------------------------ */
/*  Allocator bridge                                                  */
/*                                                                    */
/*  The ctx field in the lstr_alloc struct holds the envblock pointer */
/*  so each alloc/dealloc routes through the correct environment's    */
/*  storage management replaceable routine. No statics - everything   */
/*  travels with the struct.                                          */
/*                                                                    */
/*  rexx_lstr_alloc_raw / rexx_lstr_dealloc_raw are the direct        */
/*  irxstor wrappers. rexx_lstr_alloc / rexx_lstr_dealloc are the     */
/*  pool-aware entry points installed in the lstr_alloc callbacks.   */
/* ------------------------------------------------------------------ */

static void *rexx_lstr_alloc_raw(size_t size, void *ctx)
{
    struct envblock *env = (struct envblock *)ctx;
    void *ptr = NULL;
    int rc;

    rc = irxstor(RXSMGET, (int)size, &ptr, env);
    if (rc != 0)
    {
        return NULL;
    }
    return ptr;
}

static void rexx_lstr_dealloc_raw(void *ptr, size_t size, void *ctx)
{
    struct envblock *env = (struct envblock *)ctx;
    void *p = ptr;

    irxstor(RXSMFRE, (int)size, &p, env);
}

/* ------------------------------------------------------------------ */
/*  Allocator pool                                                    */
/*                                                                    */
/*  Bucket capacities match lstring370's round_capacity() sequence:  */
/*    bucket 0 →  16 bytes                                            */
/*    bucket 1 →  32 bytes                                            */
/*    bucket 2 →  64 bytes                                            */
/*    bucket 3 → 128 bytes                                            */
/*                                                                    */
/*  lstr_reserve always calls the allocator with a size that is already */
/*  rounded to one of these values, so pool_bucket_for is exact.      */
/*  Sizes outside these four values bypass the pool entirely.         */
/*                                                                    */
/*  Subpool safety: all buffers in a per-env pool were GETMAIN'd with  */
/*  the same subpool (the env's parmblock_subpool). On MVS, RXSMFRE   */
/*  reads subpool from the 8-byte prefix irxstor puts ahead of each   */
/*  block, not from parmblock — so teardown is safe even after        */
/*  PARMBLOCK has been released.                                       */
/* ------------------------------------------------------------------ */

/* Bucket capacities — must match lstring370's round_capacity() sequence. */
enum lstr_bucket_cap
{
    LSTR_CAP_16 = 16,
    LSTR_CAP_32 = 32,
    LSTR_CAP_64 = 64,
    LSTR_CAP_128 = 128
};

/* pool_bucket_for() is intentionally not a separate function: the switch
 * is pasted directly into the two hot callers so the compiler never emits
 * a call — important both at -O0 on the host and with c2asm370 on MVS.    */
#define POOL_BUCKET_FOR(size_, bkt_)                 \
    do                                               \
    {                                                \
        switch (size_)                               \
        {                                            \
            case LSTR_CAP_16:                        \
                (bkt_) = 0;                          \
                break;                               \
            case LSTR_CAP_32:                        \
                (bkt_) = 1;                          \
                break;                               \
            case LSTR_CAP_64:                        \
                (bkt_) = 2;                          \
                break;                               \
            case LSTR_CAP_128:                       \
                (bkt_) = LSTR_POOL_BUCKET_COUNT - 1; \
                break;                               \
            default:                                 \
                (bkt_) = -1;                         \
                break;                               \
        }                                            \
    } while (0)

static void *rexx_lstr_alloc(size_t size, void *ctx)
{
    struct envblock *env = (struct envblock *)ctx;
    struct irx_wkblk_int *wkbi;
    int bkt;

    wkbi = (struct irx_wkblk_int *)env->envblock_workblok_ext;
    if (wkbi != NULL)
    {
        POOL_BUCKET_FOR((int)size, bkt);
        if (bkt >= 0 && wkbi->wkbi_lstr_pool.buckets[bkt].count > 0)
        {
            return wkbi->wkbi_lstr_pool.buckets[bkt]
                .items[--wkbi->wkbi_lstr_pool.buckets[bkt].count];
        }
    }
    return rexx_lstr_alloc_raw(size, ctx);
}

static void rexx_lstr_dealloc(void *ptr, size_t size, void *ctx)
{
    struct envblock *env = (struct envblock *)ctx;
    struct irx_wkblk_int *wkbi;
    int bkt;

    wkbi = (struct irx_wkblk_int *)env->envblock_workblok_ext;
    if (wkbi != NULL)
    {
        POOL_BUCKET_FOR((int)size, bkt);
        if (bkt >= 0 &&
            wkbi->wkbi_lstr_pool.buckets[bkt].count < LSTR_POOL_MAX_PER_BUCKET)
        {
            wkbi->wkbi_lstr_pool.buckets[bkt]
                .items[wkbi->wkbi_lstr_pool.buckets[bkt].count++] = ptr;
            return;
        }
    }
    rexx_lstr_dealloc_raw(ptr, size, ctx);
}

struct lstr_alloc *irx_lstr_init(struct envblock *envblock)
{
    struct irx_wkblk_int *wkbi;
    struct lstr_alloc *alloc;
    void *mem = NULL;
    int rc;

    if (envblock == NULL)
    {
        return NULL;
    }

    wkbi = (struct irx_wkblk_int *)envblock->envblock_workblok_ext;
    if (wkbi == NULL)
    {
        return NULL;
    }

    /* The bridge lives as long as the environment, the callbacks only
     * as long as the module that installed them. Under TSO every exec
     * runs in a freshly LOADed IRXEXEC that is deleted when the EXEC
     * subtask ends, so callbacks cached by an earlier exec point into
     * a module that is gone -- harmless while the next copy happens to
     * load at the same address, a branch into foreign code once it does
     * not (#239). Re-bind them to this module on every call. */
    if (wkbi->wkbi_lstr_alloc != NULL)
    {
        alloc = (struct lstr_alloc *)wkbi->wkbi_lstr_alloc;
        alloc->alloc = rexx_lstr_alloc;
        alloc->dealloc = rexx_lstr_dealloc;
        return alloc;
    }

    rc = irxstor(RXSMGET, (int)sizeof(struct lstr_alloc), &mem, envblock);
    if (rc != 0)
    {
        return NULL;
    }

    alloc = (struct lstr_alloc *)mem;
    alloc->alloc = rexx_lstr_alloc;
    alloc->dealloc = rexx_lstr_dealloc;
    alloc->ctx = envblock;

    wkbi->wkbi_lstr_alloc = alloc;
    return alloc;
}

/* ------------------------------------------------------------------ */
/*  REXX number detection                                             */
/*                                                                    */
/*  Grammar per SC28-1883-0 Chapter 6, slightly relaxed:              */
/*                                                                    */
/*    number    ::= spaces? (sign spaces?)? mantissa exponent?        */
/*                  spaces?                                           */
/*    sign      ::= '+' | '-'                                         */
/*    mantissa  ::= digits ('.' digits?)? | '.' digits                */
/*    exponent  ::= ('E' | 'e') sign? digits                          */
/*                                                                    */
/*  Spaces are ASCII/EBCDIC isspace() whitespace. The result is       */
/*  LNUM_INTEGER if no dot and no exponent were seen, LNUM_REAL       */
/*  otherwise, LNUM_NOT_NUM if the input doesn't match the grammar.   */
/* ------------------------------------------------------------------ */

static int classify_number(const unsigned char *p, size_t n)
{
    size_t i = 0;
    int saw_dot = 0;
    int saw_exp = 0;
    int saw_mantissa = 0;

    /* Leading whitespace */
    while (i < n && isspace(p[i]))
    {
        i++;
    }
    if (i >= n)
    {
        return LNUM_NOT_NUM;
    }

    /* Optional sign */
    if (p[i] == '+' || p[i] == '-')
    {
        i++;
        while (i < n && (p[i] == ' ' || p[i] == '\t'))
        {
            i++;
        }
    }

    /* Mantissa: digits, optional dot, optional digits; or . digits */
    while (i < n && isdigit(p[i]))
    {
        i++;
        saw_mantissa = 1;
    }
    if (i < n && p[i] == '.')
    {
        saw_dot = 1;
        i++;
        while (i < n && isdigit(p[i]))
        {
            i++;
            saw_mantissa = 1;
        }
    }
    if (!saw_mantissa)
    {
        return LNUM_NOT_NUM;
    }

    /* Optional exponent */
    if (i < n && (p[i] == 'E' || p[i] == 'e'))
    {
        int saw_exp_digit = 0;
        saw_exp = 1;
        i++;
        if (i < n && (p[i] == '+' || p[i] == '-'))
        {
            i++;
        }
        while (i < n && isdigit(p[i]))
        {
            i++;
            saw_exp_digit = 1;
        }
        if (!saw_exp_digit)
        {
            return LNUM_NOT_NUM;
        }
    }

    /* Trailing whitespace */
    while (i < n && isspace(p[i]))
    {
        i++;
    }
    if (i != n)
    {
        return LNUM_NOT_NUM;
    }

    return (saw_dot || saw_exp) ? LNUM_REAL : LNUM_INTEGER;
}

int _Lisnum(lstr_t *s)
{
    if (s == NULL || s->data == NULL || s->len == 0)
    {
        return LNUM_NOT_NUM;
    }
    return classify_number(s->data, s->len);
}

int irx_lstr_to_long(lstr_t *s, long *out)
{
    char buf[48];
    char *end;
    long v;
    size_t len = 0;
    size_t first = 0;
    size_t last;

    if (_Lisnum(s) == LNUM_NOT_NUM)
    {
        return 0;
    }
    /* Copy the number without its blanks, also the ones after the sign,
     * which strtol() does not accept. */
    last = s->len;
    while (first < last && (s->data[first] == ' ' || s->data[first] == '\t'))
    {
        first++;
    }
    while (last > first &&
           (s->data[last - 1] == ' ' || s->data[last - 1] == '\t'))
    {
        last--;
    }
    if (first < last && (s->data[first] == '+' || s->data[first] == '-'))
    {
        buf[len++] = (char)s->data[first++];
        while (first < last &&
               (s->data[first] == ' ' || s->data[first] == '\t'))
        {
            first++;
        }
    }
    if (last - first >= sizeof(buf) - len)
    {
        return 0;
    }
    memcpy(buf + len, s->data + first, last - first);
    buf[len + (last - first)] = '\0';

    v = strtol(buf, &end, 10);
    if (*end != '\0')
    {
        /* A number with a point or an exponent: take its integer part. */
        double d = strtod(buf, &end);
        if (*end != '\0')
        {
            return 0;
        }
        v = (long)d;
    }
    *out = v;
    return 1;
}

/* ------------------------------------------------------------------ */
/*  DATATYPE() classifiers                                            */
/*                                                                    */
/*  Each helper walks the buffer byte-by-byte; REXX DATATYPE is       */
/*  defined only for non-empty strings - the caller in irx_datatype   */
/*  handles the empty-string short-circuit.                            */
/* ------------------------------------------------------------------ */

static int all_match(const unsigned char *p, size_t n, int (*pred)(int))
{
    size_t i;
    for (i = 0; i < n; i++)
    {
        if (!pred(p[i]))
        {
            return 0;
        }
    }
    return 1;
}

static int is_binary_char(int c)
{
    return c == '0' || c == '1';
}

static int is_alnum(int c)
{
    return isalnum(c);
}

static int is_lower(int c)
{
    return islower(c);
}

static int is_upper(int c)
{
    return isupper(c);
}

static int is_alpha(int c)
{
    return isalpha(c);
}

/* Hexadecimal digits in groups. Blanks may stand between two groups
 * only, and every group but the first has an even number of digits.
 * The null string is a valid hexadecimal string. */
static int check_hex(const unsigned char *p, size_t n)
{
    size_t group = 0; /* digits of the current group */
    int first_group = 1;
    size_t i;

    for (i = 0; i < n; i++)
    {
        if (p[i] == ' ' || p[i] == '\t')
        {
            if (i == 0 || i == n - 1)
            {
                return 0;
            }
            if (group == 0)
            {
                continue; /* a second blank */
            }
            if (!first_group && group % 2 != 0)
            {
                return 0;
            }
            first_group = 0;
            group = 0;
        }
        else if (isxdigit(p[i]))
        {
            group++;
        }
        else
        {
            return 0;
        }
    }
    return first_group || group % 2 == 0;
}

/* An exponent is not counted beyond this value. No string is that long,
 * so a larger exponent cannot change the answer. */
#define EXPONENT_CAP 100000000L

/* Does the number p, which classify_number() has accepted, have a whole
 * value of at most `digits` digits? Leading zeros do not count, and
 * nothing is rounded. */
static int is_whole_value(const unsigned char *p, size_t n, int digits)
{
    long count = 0;       /* digits of the mantissa */
    long before_dot = -1; /* ... of them in front of the point */
    long first = -1;      /* first and last digit that is not zero */
    long last = -1;
    long exponent = 0;
    long point; /* position of the point after the exponent */
    int negative = 0;
    size_t i = 0;

    while (i < n && !isdigit(p[i]) && p[i] != '.')
    {
        i++; /* blanks and sign */
    }
    for (; i < n && (isdigit(p[i]) || p[i] == '.'); i++)
    {
        if (p[i] == '.')
        {
            before_dot = count;
            continue;
        }
        if (p[i] != '0')
        {
            if (first < 0)
            {
                first = count;
            }
            last = count;
        }
        count++;
    }
    if (first < 0)
    {
        return 1; /* zero */
    }
    if (before_dot < 0)
    {
        before_dot = count;
    }
    if (i < n && (p[i] == 'E' || p[i] == 'e'))
    {
        i++;
        if (p[i] == '+' || p[i] == '-')
        {
            negative = (p[i] == '-');
            i++;
        }
        for (; i < n && isdigit(p[i]); i++)
        {
            if (exponent < EXPONENT_CAP)
            {
                exponent = exponent * 10 + (p[i] - '0');
            }
        }
    }
    point = before_dot + (negative ? -exponent : exponent);
    return last < point && point - first <= digits;
}

int irx_datatype(lstr_t *s, char option, int digits)
{
    if (s == NULL || s->data == NULL || s->len == 0)
    {
        return option == 'X' || option == 'x';
    }

    switch (option)
    {
        case '\0':
        case 'N':
        case 'n':
            return classify_number(s->data, s->len) != LNUM_NOT_NUM;

        case 'A':
        case 'a':
            return all_match(s->data, s->len, is_alnum);

        case 'B':
        case 'b':
            return all_match(s->data, s->len, is_binary_char);

        case 'L':
        case 'l':
            return all_match(s->data, s->len, is_lower);

        case 'M':
        case 'm':
            return all_match(s->data, s->len, is_alpha);

        case 'S':
        case 's':
            /* Any symbol, also a number or a constant symbol such as
             * '3d' or '.x'. SYMBOL() asks for more (is_rexx_symbol). */
            return all_match(s->data, s->len, irx_is_symbol_char);

        case 'U':
        case 'u':
            return all_match(s->data, s->len, is_upper);

        case 'W':
        case 'w':
            return classify_number(s->data, s->len) != LNUM_NOT_NUM &&
                   is_whole_value(s->data, s->len, digits);

        case 'X':
        case 'x':
            return check_hex(s->data, s->len);

        default:
            return 0;
    }
}
