// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "TouchPad.h"

typedef struct {
    IOHIDUserDeviceRef device;
    uint8_t before;
    bool revoked;
} PadOutput;

static bool sendPad(void *context, PadReport report);

// Detach before sending the last report. A failed release still ends this device's lifetime.
static inline bool pad_disconnect(IOHIDUserDeviceRef *current, TouchPad *pad, void (*clear)(void *), void *context) {
    PadOutput out = {*current, pad->buttons, false};
    *current = NULL;
    bool released = true;
    if (out.device)
        released = pad_touch(pad, 0, kPadCancelAll, kPadNone, 0, 0, sendPad, &out) != kPadError;
    clear(context);
    if (out.device) IOHIDUserDeviceCancel(out.device);
    return released;
}
