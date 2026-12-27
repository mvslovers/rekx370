/* ------------------------------------------------------------------ */
/*  tstr0.c - PGM=IRXJCL with any content of register 0               */
/*                                                                    */
/*  GitHub #361.  IRXJCL takes an ENVBLOCK address in R0 when         */
/*  CHEKENVB accepts it.  Whatever R0 holds, it must not abend: an    */
/*  address in storage that is not allocated is ignored, the exec     */
/*  runs and its return code is the result.  A registered environment */
/*  in R0 is still the one the exec runs in.                          */
/*                                                                    */
/*  Runs the production modules from STEPLIB.  SYSEXEC: EXIT7 and     */
/*  SAYENV.  MVS only.                                                */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <stdio.h>
#include <string.h>

#include "irx.h"
#include "irxmod.h"
#include "irxwkblk.h"

extern int trx_jcl(void *ep, void *r0, void *r1) asm("TRXJCL");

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
    PAGE_BYTES = 4096,
    BLOCK_MAX = 4 * 1024 * 1024,
    BLOCK_MIN = 64 * 1024,
    EXIT7_RC = 7,
    SAYENV_RC = 5
};

static struct irxmod mods;
static void *irxjcl;

/* The environment the last SAY ran in. */
static struct envblock *said_in;

static int which_io(int function, void *data, struct envblock *env)
{
    (void)data;
    if (function == RXFWRITE)
    {
        said_in = env;
    }
    return 0;
}

/* An address in storage that is not allocated: the middle of a large
 * block that is obtained and freed again.  Small requests are served
 * from its ends, so the page stays unallocated. */
static void *unallocated(void)
{
    unsigned len;

    for (len = BLOCK_MAX; len >= BLOCK_MIN; len /= 2)
    {
        int rc = 0;
        unsigned block = 0;

        __asm__ volatile("GETMAIN RC,LV=(%2),SP=(%3)\n\t"
                         "LR\t%0,15\n\t"
                         "LR\t%1,1"
                         : "=r"(rc), "=r"(block)
                         : "r"(len), "r"(0)
                         : "0", "1", "14", "15");
        if (rc == 0)
        {
            __asm__ volatile("FREEMAIN RC,A=(%0),LV=(%1),SP=(%2)"
                             :
                             : "r"(block), "r"(len), "r"(0)
                             : "0", "1", "14", "15", "memory");
            return (void *)(unsigned long)((block + len / 2) &
                                           ~(unsigned)(PAGE_BYTES - 1));
        }
    }
    return NULL;
}

/* IRXJCL as the system calls it: R1 -> address of the PARM, VL bit. */
static int run_jcl(void *r0, const char *member)
{
    static struct
    {
        short len;
        char text[8];
    } parm;

    unsigned plist;

    parm.len = (short)strlen(member);
    memcpy(parm.text, member, (size_t)parm.len);
    plist = (unsigned)(unsigned long)&parm | 0x80000000U;
    return trx_jcl(irxjcl, r0, &plist);
}

static struct envblock *new_env(void)
{
    struct envblock *env = NULL;
    int reason = 0;

    if (irxmod_new(&mods, &env, &reason) != 0 || env == NULL)
    {
        printf("    IRXINIT reason=%d\n", reason);
        return NULL;
    }
    ((struct irxexte *)env->envblock_irxexte)->io_routine = (void *)which_io;
    return env;
}

static int chekenvb(struct envblock *env, int *reason)
{
    return irxmod_init_call(&mods, "CHEKENVB", &env, reason);
}

static void test_unallocated_r0(void)
{
    void *addr = unallocated();
    int rc;

    printf("--- IRXJCL, R0 -> storage that is not allocated (%08X)\n",
           (unsigned)(unsigned long)addr);
    fflush(stdout);
    CHECK(addr != NULL, "an unallocated address is at hand");
    if (addr == NULL)
    {
        return;
    }
    rc = run_jcl(addr, "EXIT7");
    printf("RESULT unalloc  rc=%d\n", rc);
    CHECK(rc == EXIT7_RC, "the exec runs and its return code is the result");
}

static void test_chekenvb(void)
{
    void *addr = unallocated();
    int reason = -1;
    int rc;

    printf("--- IRXINIT CHEKENVB, storage that is not allocated (%08X)\n",
           (unsigned)(unsigned long)addr);
    fflush(stdout);
    if (addr == NULL)
    {
        CHECK(0, "an unallocated address is at hand");
        return;
    }
    rc = chekenvb((struct envblock *)addr, &reason);
    printf("RESULT chekenvb rc=%d reason=%d\n", rc, reason);
    CHECK(rc == 20 && reason == 8, "RC 20, reason 8");
}

static void test_environment_in_r0(void)
{
    struct envblock *first = new_env();
    struct envblock *found = NULL;
    struct envblock *other;
    struct envblock *second = new_env();
    int reason = 0;
    int rc;

    printf("--- IRXJCL, R0 -> one of two environments\n");
    fflush(stdout);
    if (first == NULL || second == NULL)
    {
        CHECK(0, "two environments");
        return;
    }
    rc = irxmod_init_call(&mods, "FINDENVB", &found, &reason);
    CHECK(rc == 0 && (found == first || found == second),
          "FINDENVB delivers one of them");
    other = found == first ? second : first;

    /* IRXINIT gives an environment made while another one exists no
     * exec load routine; without one IRXJCL cannot run in it. */
    ((struct irxexte *)second->envblock_irxexte)->load_routine =
        ((struct irxexte *)first->envblock_irxexte)->load_routine;

    said_in = NULL;
    rc = run_jcl(NULL, "SAYENV");
    CHECK(rc == SAYENV_RC && said_in == found,
          "R0 = 0: the exec runs in the one FINDENVB delivers");

    said_in = NULL;
    rc = run_jcl(other, "SAYENV");
    printf("RESULT given    rc=%d given=%08X said_in=%08X found=%08X\n", rc,
           (unsigned)(unsigned long)other, (unsigned)(unsigned long)said_in,
           (unsigned)(unsigned long)found);
    CHECK(rc == SAYENV_RC && said_in == other,
          "R0 = the other one: the exec runs in that one");
    CHECK(chekenvb(other, &reason) == 0, "which still exists afterwards");

    said_in = NULL;
    rc = run_jcl(unallocated(), "SAYENV");
    CHECK(rc == SAYENV_RC && said_in == found,
          "R0 -> unallocated: the one FINDENVB delivers is used");

    CHECK(irxmod_term(&mods, second) == 0, "IRXTERM of the second");
    CHECK(irxmod_term(&mods, first) == 0, "IRXTERM of the first");
}

int main(void)
{
    unsigned int size = 0;
    char ac = 0;

    printf("=== TSTR0: IRXJCL and register 0 (#361) ===\n");

    irxjcl = __load(NULL, "IRXJCL", &size, &ac);
    if (irxjcl == NULL || !irxmod_load(&mods))
    {
        printf("  FAIL: IRXJCL, IRXINIT, IRXEXEC or IRXTERM not loaded\n");
        return 1;
    }

    test_unallocated_r0();
    test_chekenvb();
    test_environment_in_r0();

    printf("=== %d checks, %d failed ===\n", tests_run, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
