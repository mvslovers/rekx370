/* ------------------------------------------------------------------ */
/*  irx#anch.c - ECTENVBK anchor library                              */
/*                                                                    */
/*  Implements the cold-path walk and push/pop discipline described   */
/*  in include/irxanchr.h. See CON-1 §6.1 for rationale.              */
/*                                                                    */
/*  Also the IRXANCHR registry: slot allocation with compare and      */
/*  swap, reuse of freed slots, and the LOAD/DELETE pairing that      */
/*  keeps the table alive as long as an environment uses it (#340,    */
/*  #217), and the ENQ that tells whether the task of an entry is     */
/*  still there (#341).  The rules are in include/irxanchr.h.         */
/*                                                                    */
/*  (c) 2026 mvslovers - REXX/370 Project                             */
/* ------------------------------------------------------------------ */

#include <stddef.h>
#include <string.h>

#include "irx.h"
#include "irxanchr.h"
#include "irxsvc.h"

#ifdef __MVS__

/* Low-core / control-block offsets per IBM macros — see header.
 * Named after the IBM fields so reviewers can cross-check the walk
 * against SYS1.AMODGEN (IHAPSA, IHAASCB, IHAASXB, IKJLWA, IKJECT). */
#define PSAAOLD  0x224 /* PSA  -> ASCB of current address space */
#define ASCBASXB 0x06C /* ASCB -> ASXB                          */
#define ASXBLWA  0x014 /* ASXB -> LWA (TSO link-pack work area) */
#define LWAPECT  0x020 /* LWA  -> current ECT                   */
#define ECTENVBK 0x030 /* ECT  -> anchored ENVBLOCK             */

/* Dereference a pointer stored at (base + offset). Returns NULL when
 * base itself is NULL so callers can chain defensively. */
static void *deref_at(void *base, int offset)
{
    if (base == NULL)
    {
        return NULL;
    }
    return *(void **)((char *)base + offset);
}

void *anch_walk(void)
{
    void *ascb = *(void **)PSAAOLD;
    void *asxb = deref_at(ascb, ASCBASXB);
    void *lwa = deref_at(asxb, ASXBLWA);
    void *ect = deref_at(lwa, LWAPECT);
    return ect;
}

/* Intentionally non-static: the test harness forward-declares this
 * helper (see test/mvs/tstanrm.c) so Case-b and Case-c on MVS can
 * seed the real ECTENVBK slot instead of the unused host-only
 * simulation variable. Production callers use anch_push / anch_curr. */
struct envblock **ectenvbk_slot(void)
{
    void *ect = anch_walk();
    if (ect == NULL)
    {
        return NULL;
    }
    return (struct envblock **)((char *)ect + ECTENVBK);
}

#else /* !__MVS__ --- cross-compile harness ---------------------- */

/* On the host we simulate ECTENVBK with a single slot. Test programs
 * define this as a tentative definition (void* keeps the forward-decl
 * burden off the test harness — we cast here). */
extern void *_simulated_ectenvbk;

/* Non-static for symmetry with the MVS branch; the test harness never
 * calls this on host (it goes through _simulated_ectenvbk directly). */
struct envblock **ectenvbk_slot(void)
{
    return (struct envblock **)&_simulated_ectenvbk;
}

void *anch_walk(void)
{
    /* Nothing consumes the raw ECT pointer on host builds, but the
     * push/pop path expects non-NULL when a slot is available. We
     * return the slot's address as a sentinel. */
    return (void *)&_simulated_ectenvbk;
}

#endif /* __MVS__ */

struct envblock *anch_curr(void)
{
    struct envblock **slot = ectenvbk_slot();
    if (slot == NULL)
    {
        return NULL;
    }
    return *slot;
}

void anch_push(struct envblock *new_env)
{
    if (new_env == NULL)
    {
        return;
    }

    struct envblock **slot = ectenvbk_slot();
    if (slot == NULL)
    {
        /* Batch — no anchor reachable. Only populate the local
         * ENVBLOCK field so the symmetric cleanup path still works. */
        new_env->envblock_ectptr = NULL;
        return;
    }

#ifdef __MVS__
    new_env->envblock_ectptr = (char *)slot - ECTENVBK;
#else
    new_env->envblock_ectptr = NULL;
#endif

    /* DEPRECATED claim-if-NULL — no production callers (TSK-195).
     *
     * IRXPROBE Phase α (CON-14) showed IBM unconditionally overwrites
     * ECTENVBK on TSOFL=1 IRXINIT, so the production path in
     * irx_init_initenvb() step 8 / irxinit() host wrapper writes the
     * slot directly. This helper retains its original claim-if-NULL
     * shape only because legacy assembler glue (irx#anch.s) still
     * exports the symbol; pending full removal in a future cleanup. */
    if (*slot == NULL)
    {
        *slot = new_env;
    }
}

/* ================================================================== */
/*  Part 2: IRXANCHR Registry API (WP-I1a.3)                         */
/* ================================================================== */

#ifdef __MVS__

int irx_anchor_get_handle(irxanchr_header_t **out_anchor)
{
    void *ptr;
    irxanchr_header_t *hdr;

    if (out_anchor == NULL)
    {
        return IRX_ANCHOR_RC_LOAD_FAIL;
    }

    /* Each LOAD raises the use count of the job pack entry, and the
     * count ends in S906 at the 32768th LOAD that was never DELETEd
     * (#340): every caller gives its reference back with
     * irx_anchor_release_handle(), except the one an environment holds
     * for its lifetime. */
    ptr = irx_svc_load("IRXANCHR");
    if (ptr == NULL)
    {
        return IRX_ANCHOR_RC_LOAD_FAIL;
    }

    hdr = (irxanchr_header_t *)ptr;
    if (memcmp(hdr->id, IRXANCHR_EYECATCHER, 8) != 0)
    {
        (void)irx_svc_delete("IRXANCHR");
        return IRX_ANCHOR_RC_BAD_EYE;
    }

    *out_anchor = hdr;
    return IRX_ANCHOR_RC_OK;
}

void irx_anchor_release_handle(void)
{
    (void)irx_svc_delete("IRXANCHR");
}

#else /* !__MVS__ — cross-compile host simulation */

/* Static table mirroring asm/irxanchr.asm for cross-compile testing.
 * Initialised once by irx_anchor_get_handle(). Exposed via
 * _irxanchr_host_buf() so tests can inspect or corrupt the buffer. */
static irxanchr_table_t _host_irxanchr __attribute__((aligned(8)));

static int _host_irxanchr_ready = 0;
static int _host_irxanchr_refs = 0;

static void host_anchor_init(void)
{
    irxanchr_header_t *hdr = &_host_irxanchr.hdr;
    irxanchr_entry_t *slots = _host_irxanchr.slots;

    memset(&_host_irxanchr, 0, sizeof(_host_irxanchr));
    memcpy(hdr->id, IRXANCHR_EYECATCHER, 8);
    memcpy(hdr->version, IRXANCHR_VERSION, 4);
    hdr->total = IRXANCHR_TOTAL_SLOTS;
    hdr->used = 0;
    hdr->length = 40;

    slots[0].envblock_ptr = IRXANCHR_SLOT_SENTINEL; /* permanent sentinel — Slot 0 */
    slots[2].envblock_ptr = IRXANCHR_SLOT_SENTINEL; /* permanent sentinel — Slot 2 */

    _host_irxanchr_ready = 1;
}

void *_irxanchr_host_buf(void)
{
    if (!_host_irxanchr_ready)
    {
        host_anchor_init();
    }
    return (void *)&_host_irxanchr;
}

int irx_anchor_get_handle(irxanchr_header_t **out_anchor)
{
    if (out_anchor == NULL)
    {
        return IRX_ANCHOR_RC_LOAD_FAIL;
    }
    if (!_host_irxanchr_ready)
    {
        host_anchor_init();
    }
    if (memcmp(_host_irxanchr.hdr.id, IRXANCHR_EYECATCHER, 8) != 0)
    {
        return IRX_ANCHOR_RC_BAD_EYE;
    }
    *out_anchor = &_host_irxanchr.hdr;
    __sync_add_and_fetch(&_host_irxanchr_refs, 1);
    return IRX_ANCHOR_RC_OK;
}

void irx_anchor_release_handle(void)
{
    __sync_sub_and_fetch(&_host_irxanchr_refs, 1);
}

int _irxanchr_host_refs(void)
{
    return _host_irxanchr_refs;
}

#endif /* __MVS__ */

/* ---- common registry functions ---- */

static irxanchr_entry_t *anchor_slots(irxanchr_header_t *hdr)
{
    return ((irxanchr_table_t *)hdr)->slots;
}

struct envblock *irx_anchor_envblock(const irxanchr_entry_t *slot)
{
    /* volatile: one load, never repeated by the compiler. */
    uint32_t ebptr = *(const volatile uint32_t *)&slot->envblock_ptr;

    if (ebptr == IRXANCHR_SLOT_FREE || ebptr == IRXANCHR_SLOT_SENTINEL)
    {
        return NULL;
    }
#ifdef __MVS__
    return (struct envblock *)(unsigned long)ebptr;
#else
    /* envblock_ptr truncates a host pointer; see irx_anchor_alloc_slot. */
    void *full_ptr = NULL;
    memcpy(&full_ptr, slot->rsvd1, sizeof(void *));
    return (struct envblock *)full_ptr;
#endif
}

/* Reserve a free slot for this task: FREE -> SENTINEL.  Every reader
 * skips SENTINEL, so nobody sees the slot until it is published.  The
 * two permanent sentinels are never FREE and so never claimed. */
static int anchor_claim(irxanchr_entry_t *slot)
{
    uint32_t want = IRXANCHR_SLOT_FREE;

    return irx_svc_cas(&slot->envblock_ptr, &want,
                       IRXANCHR_SLOT_SENTINEL) == 0;
}

/* The next token of the address space; the first one is 1. */
static uint32_t anchor_next_token(uint32_t *counter)
{
    uint32_t old = *counter;

    while (irx_svc_cas(counter, &old, old + 1U) != 0)
    {
    }
    return old + 1U;
}

/* *word = max(*word, value) */
static void anchor_raise(uint32_t *word, uint32_t value)
{
    uint32_t old = *word;

    while (old < value && irx_svc_cas(word, &old, value) != 0)
    {
    }
}

/* The ENQ name of an environment: the table and its token. */
static void anchor_rname(const irxanchr_header_t *hdr, uint32_t token,
                         uint32_t rname[2])
{
    rname[0] = (uint32_t)(unsigned long)hdr;
    rname[1] = token;
}

/* Change envblock_ptr from ebptr to next, if the slot still holds the
 * environment with this token.  The token stays. */
static int anchor_swap(irxanchr_entry_t *slot, uint32_t ebptr,
                       uint32_t token, uint32_t next)
{
    uint32_t expect[2];
    uint32_t value[2];

    expect[0] = ebptr;
    expect[1] = token;
    value[0] = next;
    value[1] = token;
    return irx_svc_cds(&slot->envblock_ptr, expect, value) == 0;
}

/* Published -> FREE, and give up the ENQ.  Without effect on the ENQ
 * when another task holds it: that one goes with its task. */
static int anchor_vacate(irxanchr_header_t *hdr, irxanchr_entry_t *slot,
                         uint32_t ebptr)
{
    uint32_t token = *(const volatile uint32_t *)&slot->token;
    uint32_t rname[2];

    if (!anchor_swap(slot, ebptr, token, IRXANCHR_SLOT_FREE))
    {
        return 0;
    }
    anchor_rname(hdr, token, rname);
    irx_svc_deq(rname);
    return 1;
}

/* GETMAIN has just given out the storage at ebptr, so an entry that
 * still names it belongs to an environment that is gone.  Left alone it
 * would be found for the new one. */
static void anchor_drop_address(irxanchr_header_t *hdr, uint32_t ebptr)
{
    irxanchr_entry_t *slots = anchor_slots(hdr);
    uint32_t i;

    for (i = 0; i < hdr->used; i++)
    {
        if (slots[i].envblock_ptr == ebptr)
        {
            (void)anchor_vacate(hdr, &slots[i], ebptr);
        }
    }
}

/* The table is full: take over the slot of the oldest environment whose
 * task has ended, but never the one ECTENVBK points to.  Returns the
 * slot, then reserved, or hdr->total when there is none.  The storage of
 * that environment is not read and not freed. */
static uint32_t anchor_reclaim(irxanchr_header_t *hdr)
{
    irxanchr_entry_t *slots = anchor_slots(hdr);
    struct envblock **ect_slot = ectenvbk_slot();
    uint32_t anchored = IRXANCHR_SLOT_FREE;
    uint32_t tried = 0; /* tokens up to this one have been looked at */

    if (ect_slot != NULL)
    {
        anchored = (uint32_t)(unsigned long)*ect_slot;
    }

    for (;;)
    {
        uint32_t oldest = hdr->total;
        uint32_t oldest_token = 0;
        uint32_t oldest_eb = 0;
        uint32_t rname[2];
        uint32_t i;

        for (i = 0; i < hdr->used; i++)
        {
            const volatile irxanchr_entry_t *slot = &slots[i];
            uint32_t ebptr = slot->envblock_ptr;
            uint32_t token = slot->token;

            if (ebptr == IRXANCHR_SLOT_FREE ||
                ebptr == IRXANCHR_SLOT_SENTINEL || ebptr == anchored ||
                slot->rsvd2 != IRXANCHR_ENQ_HELD || token <= tried)
            {
                continue;
            }
            if (oldest == hdr->total || token < oldest_token)
            {
                oldest = i;
                oldest_token = token;
                oldest_eb = ebptr;
            }
        }
        if (oldest == hdr->total)
        {
            return hdr->total;
        }
        tried = oldest_token;

        /* The CDS fails when the slot changed hands since it was read. */
        anchor_rname(hdr, oldest_token, rname);
        if (irx_svc_enq_test(rname) == IRX_SVC_ENQ_OK &&
            anchor_swap(&slots[oldest], oldest_eb, oldest_token,
                        IRXANCHR_SLOT_SENTINEL))
        {
            return oldest;
        }
    }
}

/* Claim a slot: first the ones never used, from USED up, then the freed
 * ones below it.  Returns hdr->total when the table is full.  The scan is
 * no snapshot: a slot freed behind it while another task takes the last
 * one ahead of it is missed, and the caller is told the table is full
 * although fewer than 62 environments are alive. */
static uint32_t anchor_claim_any(irxanchr_header_t *hdr)
{
    irxanchr_entry_t *slots = anchor_slots(hdr);
    uint32_t used = hdr->used;
    uint32_t i;

    if (used < 1)
    {
        used = 1;
    }

    for (i = used; i < hdr->total; i++)
    {
        if (anchor_claim(&slots[i]))
        {
            return i;
        }
    }

    for (i = 1; i < used && i < hdr->total; i++)
    {
        if (anchor_claim(&slots[i]))
        {
            return i;
        }
    }

    return hdr->total;
}

int irx_anchor_alloc_slot(void *envblock, void *tcb, int is_tso,
                          uint32_t *out_token)
{
    irxanchr_header_t *hdr;
    irxanchr_entry_t *slot;
    volatile irxanchr_entry_t *entry;
    uint32_t reserved = IRXANCHR_SLOT_SENTINEL;
    uint32_t rname[2];
    uint32_t token;
    uint32_t i;
    int rc;

    /* NULL envblock is indistinguishable from SLOT_FREE (0x00000000). */
    if (envblock == NULL || out_token == NULL)
    {
        return IRX_ANCHOR_RC_LOAD_FAIL;
    }

    /* On success this reference stays: it is the environment's hold on
     * the table, given back by irx_init_term(). */
    rc = irx_anchor_get_handle(&hdr);
    if (rc != IRX_ANCHOR_RC_OK)
    {
        return rc;
    }

    anchor_drop_address(hdr, (uint32_t)(unsigned long)envblock);

    i = anchor_claim_any(hdr);
    if (i >= hdr->total)
    {
        i = anchor_reclaim(hdr);
    }
    if (i >= hdr->total)
    {
        irx_anchor_release_handle();
        return IRX_ANCHOR_RC_FULL;
    }
    slot = &anchor_slots(hdr)[i];

    /* Fill the whole entry before the ENVBLOCK address is stored: in a
     * reused slot a reader would otherwise see the new environment with
     * the TCB of the previous owner.
     *
     * flags=0x40000000 marks the slot as TSO-attached (verified
     * IRXPROBE Phase α Case A1 vs A3, CON-14). Non-TSO envs leave
     * flags=0x00000000 — slot occupancy is tracked via envblock_ptr,
     * not via this bit. */
    /* token counter @ header+0x18 */
    token = anchor_next_token((uint32_t *)(void *)hdr->reserved);
    slot->tcb_ptr = (uint32_t)(unsigned long)tcb;
    slot->flags = is_tso ? IRXANCHR_FLAG_TSO_ATTACHED : 0U;

    /* The sign of life of this task, held before the entry is published.
     * MINE happens after irx_anchor_table_reset() handed out a token
     * again.  Without the ENQ the slot is never taken over.
     *
     * The ENQ comes before the token is stored.  anchor_reclaim() in
     * another task asks about the token it reads here.  A new token
     * without its ENQ would pass for that of an ended task, and a slot
     * refilled with the same ENVBLOCK address would be taken from a
     * living one.  Volatile keeps the mark ahead of the token. */
    anchor_rname(hdr, token, rname);
    rc = irx_svc_enq(rname);
    entry = slot;
    entry->rsvd2 = (rc == IRX_SVC_ENQ_OK || rc == IRX_SVC_ENQ_MINE)
                       ? IRXANCHR_ENQ_HELD
                       : 0U;
    entry->token = token;
#ifndef __MVS__
    /* On the 64-bit cross-compile host, envblock_ptr truncates the
     * pointer to 32 bits.  irx_init_findenvb needs to dereference
     * the envblock to read the RENTRANT flag; stash the full host
     * pointer in rsvd1[0..sizeof(void*)-1] so irx_anchor_envblock()
     * can recover it.
     * rsvd1 is undefined-use reserved space — this is the only
     * writer and is harmless on any field reset (table_reset clears
     * all slots, including rsvd1). */
    {
        void *full_ptr = envblock;
        memcpy(slot->rsvd1, &full_ptr, sizeof(void *));
    }
#endif

    anchor_raise(&hdr->used, i + 1U);
    *out_token = token;

    /* Publish.  CS rather than a store, so that the compiler cannot
     * move it ahead of the fields above. */
    (void)irx_svc_cas(&slot->envblock_ptr, &reserved,
                      (uint32_t)(unsigned long)envblock);
    return IRX_ANCHOR_RC_OK;
}

int irx_anchor_free_slot(void *envblock)
{
    irxanchr_header_t *hdr;
    irxanchr_entry_t *slots;
    uint32_t ebptr;
    uint32_t i;
    int rc = IRX_ANCHOR_RC_NOT_FOUND;

    if (envblock == NULL ||
        (uint32_t)(unsigned long)envblock == IRXANCHR_SLOT_SENTINEL)
    {
        return IRX_ANCHOR_RC_NOT_FOUND;
    }

    if (irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK)
    {
        return IRX_ANCHOR_RC_NOT_FOUND;
    }

    slots = anchor_slots(hdr);
    ebptr = (uint32_t)(unsigned long)envblock;

    for (i = 0; i < hdr->used; i++)
    {
        /* Token, tcb_ptr and flags stay, for post-mortem debugging. */
        if (slots[i].envblock_ptr == ebptr &&
            anchor_vacate(hdr, &slots[i], ebptr))
        {
            rc = IRX_ANCHOR_RC_OK;
            break;
        }
    }

    irx_anchor_release_handle();
    return rc;
}

irxanchr_entry_t *irx_anchor_find_by_envblock(void *envblock)
{
    irxanchr_header_t *hdr;
    irxanchr_entry_t *slots;
    irxanchr_entry_t *found = NULL;
    uint32_t ebptr;
    uint32_t i;

    /* Sentinel values must never be returned as a valid match. */
    if (envblock == NULL || (uint32_t)(unsigned long)envblock == IRXANCHR_SLOT_SENTINEL)
    {
        return NULL;
    }

    if (irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK)
    {
        return NULL;
    }

    slots = anchor_slots(hdr);
    ebptr = (uint32_t)(unsigned long)envblock;

    for (i = 0; i < hdr->used; i++)
    {
        if (slots[i].envblock_ptr == ebptr)
        {
            found = &slots[i];
            break;
        }
    }

    irx_anchor_release_handle();
    return found;
}

int irx_anchor_is_own(const irxanchr_header_t *hdr,
                      const irxanchr_entry_t *slot, uint32_t tcb)
{
    uint32_t rname[2];

    if (slot->tcb_ptr != tcb)
    {
        return 0;
    }
    if (slot->rsvd2 != IRXANCHR_ENQ_HELD)
    {
        return 1; /* no sign of life: the TCB address is all there is */
    }
    anchor_rname(hdr, slot->token, rname);
    return irx_svc_enq_test(rname) == IRX_SVC_ENQ_MINE;
}

irxanchr_entry_t *irx_anchor_find_by_tcb(void *tcb)
{
    irxanchr_header_t *hdr;
    irxanchr_entry_t *slots;
    uint32_t tcbptr;
    uint32_t i;
    irxanchr_entry_t *best = NULL;

    if (tcb == NULL)
    {
        return NULL;
    }

    if (irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK)
    {
        return NULL;
    }

    slots = anchor_slots(hdr);
    tcbptr = (uint32_t)(unsigned long)tcb;

    for (i = 0; i < hdr->used; i++)
    {
        if (irx_anchor_envblock(&slots[i]) == NULL)
        {
            continue;
        }
        if (irx_anchor_is_own(hdr, &slots[i], tcbptr))
        {
            if (best == NULL || slots[i].token > best->token)
            {
                best = &slots[i];
            }
        }
    }

    irx_anchor_release_handle();
    return best;
}

struct envblock *irx_anchor_find_previous_used(uint32_t token)
{
    irxanchr_header_t *hdr;
    irxanchr_entry_t *slots;
    struct envblock *best = NULL;
    uint32_t best_token = 0;
    uint32_t i;

    if (irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK)
    {
        return NULL;
    }

    slots = anchor_slots(hdr);

    for (i = 0; i < hdr->used; i++)
    {
        struct envblock *eb = irx_anchor_envblock(&slots[i]);
        uint32_t found;

        if (eb == NULL || !(slots[i].flags & IRXANCHR_FLAG_TSO_ATTACHED))
        {
            continue; /* non-TSO env never wrote ECTENVBK */
        }
        found = slots[i].token;
        if (found < token && (best == NULL || found > best_token))
        {
            best = eb;
            best_token = found;
        }
    }

    irx_anchor_release_handle();
    return best;
}

void irx_anchor_table_reset(void)
{
    irxanchr_header_t *hdr;
    irxanchr_entry_t *slots;
    uint32_t i;

#ifndef __MVS__
    _host_irxanchr_ready = 0;
    host_anchor_init();
    return;
#endif

    /* Requires IRXANCHR to be in writable private storage (not LPA). */
    if (irx_anchor_get_handle(&hdr) != IRX_ANCHOR_RC_OK)
    {
        return;
    }

    slots = (irxanchr_entry_t *)((char *)hdr + sizeof(irxanchr_header_t));
    memset(hdr->reserved, 0, 8); /* clear token counter at header+0x18 */
    hdr->used = 0;

    for (i = 0; i < hdr->total; i++)
    {
        memset(&slots[i], 0, sizeof(irxanchr_entry_t));
    }

    slots[0].envblock_ptr = IRXANCHR_SLOT_SENTINEL; /* permanent sentinel */
    slots[2].envblock_ptr = IRXANCHR_SLOT_SENTINEL; /* permanent sentinel */

    irx_anchor_release_handle();
}
