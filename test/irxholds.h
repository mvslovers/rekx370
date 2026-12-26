/* ------------------------------------------------------------------ */
/*  irxholds.h - count the LOADs a task holds                         */
/*                                                                    */
/*  For the MVS tests that check what IRXTERM gives back: IRXANCHR    */
/*  and the replaceable routines an IRXINIT LOADs.  Needs irx#svc.c.  */
/*  MVS only.                                                         */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#ifndef IRXHOLDS_H
#define IRXHOLDS_H

#include <string.h>

#include "irx.h"
#include "irxsvc.h"

enum
{
    IRXHOLDS_MODULES = 5,
    IRXHOLDS_MAX = 100
};

/* The LOADs of name this task holds: DELETE until it is refused, then
 * take them again.  Somebody else must hold the module all along, so
 * that it stays where it is. */
static __attribute__((unused)) int irxholds(const char *name)
{
    int n = 0;
    int i;

    while (n < IRXHOLDS_MAX && irx_svc_delete(name) == 0)
    {
        n++;
    }
    for (i = 0; i < n; i++)
    {
        (void)irx_svc_load(name);
    }
    return n;
}

/* What IRXINIT LOADed for env, from its own MODNAMET.  Returns the
 * number of names. */
static __attribute__((unused)) int irxholds_names(char name[IRXHOLDS_MODULES][9],
                                                  const struct envblock *env)
{
    const struct parmblock *pb = env->envblock_parmblock;
    const struct modnamet *mnt = pb->parmblock_modnamet;
    const unsigned char *slot[] = {
        mnt->modnamet_iorout,
        mnt->modnamet_exrout,
        mnt->modnamet_idrout,
        mnt->modnamet_msgidrt,
    };
    int names = 1;
    int i;

    strcpy(name[0], "IRXANCHR");
    for (i = 0; i < (int)(sizeof(slot) / sizeof(slot[0])); i++)
    {
        int n = 8;

        while (n > 0 && slot[i][n - 1] == ' ')
        {
            n--;
        }
        if (n > 0)
        {
            memcpy(name[names], slot[i], (size_t)n);
            name[names][n] = '\0';
            names++;
        }
    }
    return names;
}

#endif /* IRXHOLDS_H */
