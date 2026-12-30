/* ------------------------------------------------------------------ */
/*  envorder.c - an older environment in a higher IRXANCHR slot       */
/*                                                                    */
/*  For tso/lab/envorder.py: EXEC (IKJCT437) must take the newest     */
/*  environment of the ECT when ECTENVBK is empty, and a slot number  */
/*  says nothing about age, because freed slots are used again.       */
/*                                                                    */
/*  CALLed in the TMP, the program leaves behind                      */
/*    - one environment in the highest slot, address OLDENV;          */
/*    - one created after it in a lower slot, address NEWENV;         */
/*    - ECTENVBK empty.                                               */
/*  A slot is used again only when none is left above USED, so the    */
/*  table is filled first.  Both environments outlive the command     */
/*  (subpool 78), but not the routines IRXINIT LOADed for them, and   */
/*  only the first environment of a task gets the exec load routine   */
/*  (#363).  So both take over the routines of the TMP's environment, */
/*  which stay in storage as long as the TMP runs.                    */
/*                                                                    */
/*  (c) 2026 mvslovers - REKX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "irx.h"
#include "irxanchr.h"
#include "irxmod.h"
#include "irxwkblk.h"

struct envblock **ectenvbk_slot(void);

enum
{
    REASON_FULL = 24
};

static void mark(struct envblock *env, const char *name8)
{
    struct irx_wkblk_int *wk = env->envblock_workblok_ext;

    memcpy(wk->wkbi_address, name8, sizeof(wk->wkbi_address));
}

/* The TSO environment with the lowest token: the TMP's. */
static struct envblock *tmp_env(irxanchr_entry_t *slots)
{
    const irxanchr_entry_t *oldest = NULL;
    int i;

    for (i = 0; i < IRXANCHR_TOTAL_SLOTS; i++)
    {
        if (irx_anchor_envblock(&slots[i]) != NULL &&
            (slots[i].flags & IRXANCHR_FLAG_TSO_ATTACHED) != 0 &&
            (oldest == NULL || slots[i].token < oldest->token))
        {
            oldest = &slots[i];
        }
    }
    return oldest == NULL ? NULL : irx_anchor_envblock(oldest);
}

static int fail(const char *what, int rc, int reason)
{
    printf("ENVORDER FAILED: %s, rc %d reason %d\n", what, rc, reason);
    return 8;
}

int main(void)
{
    static struct irxmod mods;
    static struct envblock *env[IRXANCHR_TOTAL_SLOTS];
    struct envblock *newest = NULL;
    struct envblock *oldest;
    struct envblock *tmp;
    struct envblock **ect = ectenvbk_slot();
    irxanchr_header_t *hdr = NULL;
    irxanchr_entry_t *slots;
    irxanchr_entry_t *old_slot;
    irxanchr_entry_t *new_slot;
    int count = 0;
    int reason = 0;
    int rc = 0;
    int i;

    if (ect == NULL || !irxmod_load(&mods) ||
        irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK)
    {
        return fail("no ECT, REKX/370 module or IRXANCHR", 0, 0);
    }
    slots = (irxanchr_entry_t *)(hdr + 1);
    tmp = tmp_env(slots);
    if (tmp == NULL)
    {
        return fail("the TMP has no environment", 0, 0);
    }

    while (count < IRXANCHR_TOTAL_SLOTS)
    {
        rc = irxmod_new(&mods, &env[count], &reason);
        if (rc != 0)
        {
            break;
        }
        count++;
    }
    if (reason != REASON_FULL || count < 2)
    {
        return fail("the table did not fill", rc, reason);
    }

    /* The first one makes room, the last one stays as the old one. */
    oldest = env[count - 1];
    rc = irxmod_term(&mods, env[0]);
    if (rc != 0)
    {
        return fail("IRXTERM", rc, 0);
    }
    rc = irxmod_new(&mods, &newest, &reason);
    if (rc != 0)
    {
        return fail("INITENVB in the freed slot", rc, reason);
    }
    for (i = 1; i < count - 1; i++)
    {
        rc = irxmod_term(&mods, env[i]);
        if (rc != 0)
        {
            return fail("IRXTERM", rc, i);
        }
    }

    old_slot = irx_anchor_find_by_envblock(oldest);
    new_slot = irx_anchor_find_by_envblock(newest);
    if (old_slot == NULL || new_slot == NULL || old_slot < new_slot ||
        old_slot->token >= new_slot->token)
    {
        return fail("the slots are not in the order wanted", 0, 0);
    }
    mark(oldest, "OLDENV  ");
    mark(newest, "NEWENV  ");
    memcpy(oldest->envblock_irxexte, tmp->envblock_irxexte,
           sizeof(struct irxexte));
    memcpy(newest->envblock_irxexte, tmp->envblock_irxexte,
           sizeof(struct irxexte));
    *ect = NULL;
    printf("ENVORDER OLDENV slot %d token %lu, NEWENV slot %d token %lu,"
           " ECTENVBK %p\n",
           (int)(old_slot - slots), (unsigned long)old_slot->token,
           (int)(new_slot - slots), (unsigned long)new_slot->token,
           (void *)*ect);
    irx_anchor_release_handle();
    return 0;
}
