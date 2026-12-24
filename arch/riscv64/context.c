#include <cos/arch_context.h>

#include "context_offsets.h"

#include <stdint.h>

struct switch_frame {
    void (*resume)(void);
    uint64_t saved[12];
    uint64_t padding;
};

_Static_assert(offsetof(struct switch_frame, resume) == RV_CONTEXT_RA, "switch PC offset");
_Static_assert(offsetof(struct switch_frame, saved[0]) == RV_CONTEXT_S(0), "saved register offset");
_Static_assert(offsetof(struct switch_frame, saved[11]) == RV_CONTEXT_S(11), "saved register end");
_Static_assert(sizeof(struct switch_frame) == RV_CONTEXT_SIZE, "switch frame size");
_Static_assert(RV_CONTEXT_SIZE % RV_CONTEXT_ALIGN == 0, "switch frame alignment");

void *arch_context_build(void *stack, size_t size, void (*entry)(void))
{
    uintptr_t bottom = (uintptr_t)stack;
    if (stack == NULL || entry == NULL || size > UINTPTR_MAX - bottom ||
        size < sizeof(struct switch_frame)) {
        return NULL;
    }

    uintptr_t top = bottom + size;
    if (top % RV_CONTEXT_ALIGN != 0) {
        return NULL;
    }
    struct switch_frame *frame = (struct switch_frame *)(top - sizeof(*frame));
    *frame = (struct switch_frame){.resume = entry};
    return frame;
}
