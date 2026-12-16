// core/input/pad_inject.c - scripted presses merged into player 1's pad; see
// openpete_pad_inject.h.

#include "openpete_pad_inject.h"

#include "openpete_fiber.h"          /* openpete_frame */

#ifdef OPENPETE_HAS_PSYCROSS
#include "PsyX/PsyX_public.h"
#endif

#include <stdatomic.h>

/* The pending request, packed so the requester (a game hook, which carries
 * no role annotation) and the stamp read one value: bit 63 armed, bits
 * 48-62 the window's length in yields, bits 32-47 the mask, bits 0-31 the
 * openpete_frame at the request. Zero until the first request, so a run
 * that never requests leaves the channel untouched. Both sides run on the
 * sim thread; relaxed order suffices. */
#define REQ_ARMED     (1ull << 63)
#define REQ_YIELDS_MAX 0x7FFFu

static _Atomic uint64_t s_req;

/* The channel's bits as its writer stamped them at the last fresh latch. */
static unsigned short s_base OP_GUARDED_BY(sim) = 0xFFFFu;

void openpete_pad_inject(uint16_t pressed, unsigned yields) {
    if (yields > REQ_YIELDS_MAX) yields = REQ_YIELDS_MAX;
    if (!pressed) yields = 0u;
    const uint64_t v = REQ_ARMED | ((uint64_t)yields << 48) | ((uint64_t)pressed << 32) |
                       (uint64_t)openpete_frame;
    atomic_store_explicit(&s_req, v, memory_order_relaxed);
}

/* The block request: same packing as s_req, its mask released instead. */
static _Atomic uint64_t s_block;

void openpete_pad_block(uint16_t blocked, unsigned yields) {
    if (yields > REQ_YIELDS_MAX) yields = REQ_YIELDS_MAX;
    if (!blocked) yields = 0u;
    const uint64_t v = REQ_ARMED | ((uint64_t)yields << 48) | ((uint64_t)blocked << 32) |
                       (uint64_t)openpete_frame;
    atomic_store_explicit(&s_block, v, memory_order_relaxed);
}

uint16_t openpete_pad_inject_unfiltered(void) OP_REQUIRES(sim) {
#ifdef OPENPETE_HAS_PSYCROSS
    const uint64_t v = atomic_load_explicit(&s_req, memory_order_relaxed);
    const uint64_t b = atomic_load_explicit(&s_block, memory_order_relaxed);
    if ((v & REQ_ARMED) || (b & REQ_ARMED)) return s_base;
    return (uint16_t)g_PsyX_Pad_InputOverride;
#else
    return 0xFFFFu;
#endif
}

/** @brief The mask of a request whose window holds openpete_frame, 0 when none. */
static uint16_t req_live_mask(uint64_t v) {
    if (!(v & REQ_ARMED)) return 0;
    const unsigned from   = (unsigned)(v & 0xFFFFFFFFu);
    const unsigned yields = (unsigned)((v >> 48) & REQ_YIELDS_MAX);
    /* openpete_frame in from+1 .. from+yields, in unsigned arithmetic. */
    if (openpete_frame - from - 1u >= yields) return 0;
    return (uint16_t)(v >> 32);
}

int openpete_pad_inject_stamp(int fresh) OP_REQUIRES(sim) {
#ifdef OPENPETE_HAS_PSYCROSS
    const uint64_t v = atomic_load_explicit(&s_req, memory_order_relaxed);
    const uint64_t b = atomic_load_explicit(&s_block, memory_order_relaxed);
    if (!(v & REQ_ARMED) && !(b & REQ_ARMED)) return 0;
    if (fresh) s_base = (unsigned short)g_PsyX_Pad_InputOverride;
    else       g_PsyX_Pad_InputOverride = s_base;
    const uint16_t mask    = req_live_mask(v);
    const uint16_t blocked = req_live_mask(b);
    if (!mask && !blocked) return 0;
    if (!g_PsyX_Pad_OverrideActive) {
        g_PsyX_Pad_InputOverride = 0xFFFFu;
        for (int i = 0; i < 4; i++) g_PsyX_Pad_AnalogOverride[i] = 128;
        g_PsyX_Pad_OverrideActive = 1;
    }
    g_PsyX_Pad_InputOverride = (unsigned short)((g_PsyX_Pad_InputOverride | blocked) & ~mask);
    return 1;
#else
    (void)fresh;
    return 0;
#endif
}
