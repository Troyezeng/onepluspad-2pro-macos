// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "TouchKeys.h"

// USB HID 1.11, Appendix B.2: Mouse, three buttons (the third stays up) and relative X and Y.
static const uint8_t kPadDescriptor[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01,  // Generic Desktop, Mouse, Application
    0x09, 0x01, 0xa1, 0x00,              // Pointer, Physical
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03,  // Buttons 1 to 3
    0x15, 0x00, 0x25, 0x01,              // Logical 0 to 1
    0x75, 0x01, 0x95, 0x03, 0x81, 0x02,  // Three absolute bits
    0x75, 0x05, 0x95, 0x01, 0x81, 0x01,  // Five constant bits
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31,  // Generic Desktop, X, Y
    0x15, 0x81, 0x25, 0x7f,              // Logical -127 to 127
    0x75, 0x08, 0x95, 0x02, 0x81, 0x06,  // Two relative bytes
    0xc0, 0xc0
};
typedef struct {
    uint8_t buttons;
    int8_t x, y;
} PadReport;
typedef enum { kPadNone, kPadMove, kPadPrimary, kPadSecondary, kPadReturn, kPadHide, kPadCount, kPadError } PadRole;
typedef enum { kPadBegan, kPadMoved, kPadEnded, kPadCancelled, kPadCancelAll } PadPhase;

static inline bool pad_show(PadRole action, bool up) {
    return action == kPadReturn || (action == kPadError && up);
}

// An event may both vacate a role and introduce a new finger for it.
static const PadPhase kPadOrder[] = {kPadCancelled, kPadEnded, kPadMoved, kPadBegan};

static inline PadPhase pad_phase(PadPhase phase, bool touching) {
    return phase == kPadCancelled && !touching ? kPadCancelAll : phase;
}

typedef struct {
    uint64_t owner[kPadCount];
    double x, y;  // Advance only by the counts sent, keeping fractions until the moving finger lifts.
    uint8_t buttons;
} TouchPad;

static inline TouchRect pad_rect(PadRole role, float w, float h) {
    // Return and Hide take the last two keys, Right and Hide. The mouse buttons meet at the split.
    const TouchRect back = touch_rect(kTouchKeyCount - 2, kTouchWhole, w, h);
    const float cut = w * kTouchCut[kTouchRows - 1] / kTouchRowQuarters;
    const TouchRect regions[] = {{0, 0, 0, 0}, {0, 0, w, back.y}, {0, back.y, cut, back.h},
                                 {cut, back.y, back.x - cut, back.h}, back, touch_rect(kTouchKeyCount - 1, kTouchWhole, w, h)};
    return regions[role];
}

static inline PadRole pad_hit(float x, float y, float w, float h) {
    for (unsigned i = kPadMove; i < kPadCount; ++i) {
        const TouchRect r = pad_rect((PadRole)i, w, h);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return (PadRole)i;
    }
    return kPadNone;
}

static inline bool pad_event(uintptr_t *seen, uintptr_t event) {
    if (*seen == event) return false;
    *seen = event;
    return true;
}

static inline int8_t pad_axis(double d) {
    return d > INT8_MAX ? INT8_MAX : d < -INT8_MAX ? -INT8_MAX : (int8_t)d;
}

static inline PadRole pad_touch(TouchPad *s, uint64_t finger, PadPhase phase, PadRole hit, double x, double y,
                                bool (*send)(void *, PadReport), void *context) {
    const uint8_t before = s->buttons;
    if (phase == kPadCancelAll) {
        memset(s, 0, sizeof(*s));
    } else {
        if (!finger) return kPadNone;
        unsigned role = kPadMove;
        while (role < kPadCount && s->owner[role] != finger) ++role;
        if (phase == kPadBegan) {
            if (role != kPadCount || hit <= kPadNone || hit >= kPadCount || s->owner[hit]) return kPadNone;
            s->owner[hit] = finger;
            if (hit == kPadMove) {
                s->x = x;
                s->y = y;
            }
        } else if (role == kPadCount) {
            return kPadNone;
        } else if (phase == kPadMoved) {
            while (role == kPadMove) {
                const PadReport r = {before, pad_axis(x - s->x), pad_axis(y - s->y)};
                if (!r.x && !r.y) break;
                if (!send(context, r)) return kPadError;
                s->x += r.x;
                s->y += r.y;
            }
        } else {
            s->owner[role] = 0;
            if (role == kPadMove) s->x = s->y = 0;
            if (phase == kPadEnded && role == hit && (hit == kPadReturn || hit == kPadHide)) return hit;
        }
        s->buttons = (s->owner[kPadPrimary] ? 1 : 0) | (s->owner[kPadSecondary] ? 2 : 0);
    }
    const PadReport r = {s->buttons, 0, 0};
    return before != s->buttons && !send(context, r) ? kPadError : kPadNone;
}
