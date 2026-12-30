// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for the choice of the on-screen keyboard and HID keyboard classification.
#include "../OskPolicy.h"
#include "../TouchPad.h"
#include "osk_session.h"
#include "osk_layout.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <vector>

static void testDeviceClassification() {
    // Non-keyboard HID devices and boundary usages are ignored.
    assert(!erhai_osk_is_external_keyboard(false, 0x046d, 0xc52b, "USB", 1u, 2u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 0u, 0u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 0u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 1u, 0u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 1u, 7u, true));   // Keypad (not Keyboard)
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 2u, 6u, true));   // Non-Generic-Desktop page
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 6u, 1u, true));   // Swapped page/usage

    // The tablet's own HID services (cover, buttons, USB debug HID, touch screen, stylus) publish Built-In.
    assert(!erhai_osk_is_external_keyboard(true, 0x22d9, 0x3869, "Serial", 1u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(true, 0x1af4, 0x5055, "USB", 1u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(true, 0x1234, 0x5678, "SPI", 1u, 6u, true));
    // Built-In wins over transport and vendor.
    assert(!erhai_osk_is_external_keyboard(true, 0x05ac, 0x029c, "Bluetooth", 1u, 6u, true));
    // Software/virtual keyboards never suppress OSK.
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "Virtual", 1u, 6u, true));

    // Non-keyboard PrimaryUsage values (e.g. BLE styluses, mice, pointers, gamepads,
    // consumer remotes, and digitizers) are rejected by the primary-usage gate.
    assert(!erhai_osk_is_external_keyboard(false, 0x22d9, 0x386a, "Bluetooth Low Energy", 1u, 2u, true));  // OnePlus Pencil Pro
    assert(!erhai_osk_is_external_keyboard(false, 0x046d, 0xb034, "Bluetooth Low Energy", 1u, 2u, true));  // BLE Mouse
    assert(!erhai_osk_is_external_keyboard(false, 0x046d, 0xb034, "Bluetooth Low Energy", 1u, 1u, true));  // Pointer
    assert(!erhai_osk_is_external_keyboard(false, 0x054c, 0x0ce6, "Bluetooth", 1u, 5u, true));             // Gamepad
    assert(!erhai_osk_is_external_keyboard(false, 0x0000, 0x0000, "Bluetooth Low Energy", 12u, 1u, true)); // Consumer Control
    assert(!erhai_osk_is_external_keyboard(false, 0x056a, 0x037a, "USB", 13u, 2u, true));                  // Digitizer / Pen

    // Real external USB and Bluetooth keyboards with primary usage (1, 6) count, whatever their vendor.
    assert(erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 1u, 6u, true));
    assert(erhai_osk_is_external_keyboard(false, 0x3434, 0x0404, "Bluetooth Low Energy", 1u, 6u, true));   // BLE keyboard
    assert(erhai_osk_is_external_keyboard(false, 0x046d, 0xb35b, "BluetoothLowEnergy", 1u, 6u, true));
    assert(erhai_osk_is_external_keyboard(false, 0x1af4, 0x0001, "USB", 1u, 6u, true));
    assert(erhai_osk_is_external_keyboard(false, 0x05ac, 0x029c, "Bluetooth", 1u, 6u, true));
    // The cover, attached or over Bluetooth, is ErhaiKeyboard's to report.
    for (const char *transport : {"Serial", "Bluetooth", "Bluetooth Low Energy"})
        assert(!erhai_osk_is_external_keyboard(false, 0x22d9, 0x3869, transport, 1u, 6u, true));
    // The first OnePlus Pencil calls itself a keyboard.
    assert(!erhai_osk_is_external_keyboard(false, 0x330a, 0x0001, "Bluetooth Low Energy", 1u, 6u, false));
}

static void testLetters() {
    const auto types = [](std::initializer_list<uint8_t> d) { return erhai_osk_types_letters(d.begin(), d.size()); };
    // The first OnePlus Pencil: five slots for F21 alone (#669).
    assert(!types({0x05, 1, 0x09, 6, 0xa1, 1, 0x85, 2, 0x95, 5, 0x75, 8, 0x15, 0, 0x25, 0x70, 0x05, 7, 0x19, 0x70, 0x29, 0x70, 0x81, 0, 0xc0}));
    // The boot keyboard of HID 1.11, appendix E.6: modifiers, LEDs, then six slots for the keys 0 to 101.
    assert(types({0x05, 1, 0x09, 6, 0xa1, 1, 0x05, 7, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0, 0x25, 1, 0x75, 1, 0x95, 8, 0x81, 2,
                  0x95, 5, 0x05, 8, 0x19, 1, 0x29, 5, 0x91, 2, 0x95, 6, 0x75, 8, 0x25, 0x65, 0x05, 7, 0x19, 0, 0x29, 0x65, 0x81, 0, 0xc0}));
    assert(types({0x05, 7, 0x19, 4, 0x2a, 0xff, 0, 0x81, 2}));     // a bit for each key, two-byte maximum
    assert(types({0x05, 7, 0x09, 4, 0x81, 2}));
    assert(!types({0x05, 7, 0x19, 0, 0x29, 0x65, 0x91, 0}));       // an output is not a key
    assert(!types({0x05, 9, 0x19, 1, 0x29, 5, 0x81, 2}));          // mouse buttons 1 to 5
    assert(!types({0x05, 7, 0x19, 0, 0x2a, 0xff}));                // cut short
    assert(!types({}));
    // Logitech's M585 mouse (#831): keys 0 to 164 and no light. With lights it is a keyboard that has a touchpad.
    std::vector<uint8_t> m585 = {
        5, 1, 9, 6, 0xa1, 1, 0x85, 1, 5, 7, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0, 0x25, 1, 0x75, 1,
        0x95, 8, 0x81, 2, 0x95, 6, 0x75, 8, 0x15, 0, 0x26, 0xa4, 0, 5, 7, 0x19, 0, 0x2a, 0xa4, 0,
        0x81, 0, 0xc0, 5, 1, 9, 2, 0xa1, 1, 0x85, 2, 9, 1, 0xa1, 0, 0x95, 0x10, 0x75, 1, 0x15,
        0, 0x25, 1, 5, 9, 0x19, 1, 0x29, 0x10, 0x81, 2, 5, 1, 0x16, 1, 0xf8, 0x26, 0xff, 7, 0x75,
        0x0c, 0x95, 2, 9, 0x30, 9, 0x31, 0x81, 6, 0x15, 0x81, 0x25, 0x7f, 0x75, 8, 0x95, 1, 9, 0x38, 0x81,
        6, 0x95, 1, 5, 0x0c, 0x0a, 0x38, 2, 0x81, 6, 0xc0, 0xc0, 6, 0x43, 0xff, 0x0a, 2, 2, 0xa1, 1,
        0x85, 0x11, 0x75, 8, 0x95, 0x13, 0x15, 0, 0x26, 0xff, 0, 9, 2, 0x81, 0, 9, 2, 0x91, 0, 0xc0};
    assert(!erhai_osk_types_letters(m585.data(), m585.size()));
    for (const uint8_t b : {0x05, 8, 0x19, 1, 0x29, 5, 0x91, 2}) m585.push_back(b);
    assert(erhai_osk_types_letters(m585.data(), m585.size()));
}

static void testRules() {
    // Every row of the rules, with each of the facts a row does not look at both ways.
    for (unsigned bits = 0; bits < 256; ++bits) {
        const ErhaiOskFacts now = {bool(bits & 1), bool(bits & 2), bool(bits & 4), bool(bits & 8), bool(bits & 16), bool(bits & 32),
                                   bool(bits & 64), bool(bits & 128)};
        ErhaiOskTarget want = {now.loginOrLocked ? ERHAI_OSK_ALWAYS : ERHAI_OSK_AUTO, ERHAI_OSK_ON};
        if (now.switchControl) want = {ERHAI_OSK_MANUAL, ERHAI_OSK_LEAVE};
        else if (now.systemAsked && now.loginOrLocked) want = {ERHAI_OSK_MANUAL, ERHAI_OSK_ON};
        else if (now.keyboard) want = {ERHAI_OSK_MANUAL, ERHAI_OSK_OFF};
        else if (now.coverUnknown) want = {ERHAI_OSK_MANUAL, ERHAI_OSK_LEAVE};
        else if (now.waiting) want.system = ERHAI_OSK_OFF;
        else if (now.touchDevice && !now.loginOrLocked) want.system = ERHAI_OSK_OFF;
        else if (now.touchDevice && now.touchSeen) want.system = ERHAI_OSK_OFF;
        const ErhaiOskTarget target = erhai_osk_target(now);
        assert(target.touch == want.touch && target.system == want.system);
    }
}

static void testRise() {
    ErhaiOskRise k = {};
    // By the icon alone beside a real keyboard: neither the focus nor a finger does anything.
    erhai_osk_focused(&k, true);
    erhai_osk_pressed(&k, false);
    erhai_osk_looked(&k, false, true, true);
    assert(!k.up);
    k.up = true;
    erhai_osk_focused(&k, false);
    assert(k.up);
    // The cover comes off with the focus out of a text, and in one.
    erhai_osk_set_mode(&k, ERHAI_OSK_AUTO);
    assert(!k.up);
    erhai_osk_set_mode(&k, ERHAI_OSK_MANUAL);
    erhai_osk_focused(&k, true);
    erhai_osk_set_mode(&k, ERHAI_OSK_AUTO);
    assert(k.up);
    // From field to field, by a mouse as well once it is up (#945), but a mouse alone does not raise it.
    erhai_osk_pressed(&k, true);
    erhai_osk_focused(&k, true);
    assert(k.up);
    erhai_osk_focused(&k, false);
    assert(!k.up);
    erhai_osk_focused(&k, true);
    assert(!k.up);
    erhai_osk_pressed(&k, false);
    erhai_osk_focused(&k, true);
    assert(k.up);
    // Hidden, then in the same text (#958): a scroll, a selection, a tap elsewhere in it, a tap in an empty field.
    k.up = false;
    erhai_osk_looked(&k, false, false, false);
    erhai_osk_looked(&k, true, true, false);
    assert(!k.up);
    erhai_osk_looked(&k, false, true, false);
    assert(k.up);
    k.up = false;
    erhai_osk_looked(&k, false, false, true);
    assert(k.up);
    // A look that comes after the focus has gone.
    erhai_osk_focused(&k, false);
    erhai_osk_looked(&k, false, true, true);
    assert(!k.up);
    // Locked: up whatever the focus, until hidden; then a finger brings it back, a mouse does not.
    erhai_osk_set_mode(&k, ERHAI_OSK_ALWAYS);
    erhai_osk_focused(&k, false);
    assert(k.up);
    k.up = false;
    erhai_osk_set_mode(&k, ERHAI_OSK_ALWAYS);
    erhai_osk_pressed(&k, true);
    assert(!k.up);
    erhai_osk_pressed(&k, false);
    assert(k.up);
    erhai_osk_set_mode(&k, ERHAI_OSK_AUTO);
    assert(!k.up);
}

// The system's keyboard through SEQUENCE: what is wanted, whether the preference is on, whether Assistive Control is
// running, and whether UAVirtualKeyboardSetEnabled has to be called.
struct Step {
    ErhaiOskState wanted;
    bool enabled, running, switches;
};

static void testSystemKeyboard() {
    const Step sequence[] = {
        {ERHAI_OSK_OFF, true, true, true},     // at startup with a keyboard attached, still on from the last session
        {ERHAI_OSK_OFF, true, true, false},    // the user opened it
        {ERHAI_OSK_OFF, false, false, false},  // and closed it
        {ERHAI_OSK_ON, false, false, true},    // the only way to type: neither preference nor process is on
        {ERHAI_OSK_ON, true, true, false},     // both preference and Assistive Control are now on
        {ERHAI_OSK_ON, true, false, true},     // virtualKeyboardOnOff is true (seeded or process exited), Assistive Control not running
        {ERHAI_OSK_ON, false, true, true},     // preference cleared while process still lingers
        {ERHAI_OSK_ON, false, false, true},    // the user closed it: it comes back
        {ERHAI_OSK_OFF, true, false, true},    // touch or physical keyboard arrives while preference is true and process not running
        {ERHAI_OSK_ON, true, true, false},     // back to system keyboard already running
        {ERHAI_OSK_OFF, false, true, true},    // touch or physical keyboard arrives while process lingers with preference already false
        {ERHAI_OSK_LEAVE, false, false, false},// Switch Control is on
        {ERHAI_OSK_LEAVE, true, false, false},
        {ERHAI_OSK_LEAVE, false, true, false},
        {ERHAI_OSK_LEAVE, true, true, false},
        {ERHAI_OSK_ON, false, false, true},
    };
    ErhaiOskState last = ERHAI_OSK_LEAVE;
    for (const Step &step : sequence)
        assert(erhai_osk_switches(&last, step.wanted, step.enabled, step.running) == step.switches);

    // Exhaustive truth table across all 3 x 3 x 2 x 2 = 36 (prev, wanted, enabled, running) combinations.
    for (const auto prev : {ERHAI_OSK_LEAVE, ERHAI_OSK_ON, ERHAI_OSK_OFF}) {
        for (const auto wanted : {ERHAI_OSK_LEAVE, ERHAI_OSK_ON, ERHAI_OSK_OFF}) {
            for (const bool enabled : {false, true}) {
                for (const bool running : {false, true}) {
                    ErhaiOskState st = prev;
                    const bool wantSwitch = wanted == ERHAI_OSK_ON
                                                ? !(enabled && running)
                                                : (wanted == ERHAI_OSK_OFF && prev != ERHAI_OSK_OFF && (enabled || running));
                    assert(erhai_osk_switches(&st, wanted, enabled, running) == wantSwitch);
                    assert(st == wanted);
                }
            }
        }
    }
}

static void testInterruptedHide() {
    assert(erhai_osk_right_panel(false, true, true, true) == ERHAI_RIGHT_FRONT);
    // A split keyboard can still be sliding out with shown=false and both windows visible.
    for (bool shown : {false, true}) {
        assert(erhai_osk_right_panel(true, true, true, shown) == ERHAI_RIGHT_OUT);
        assert(erhai_osk_right_panel(false, true, false, shown) == ERHAI_RIGHT_OUT);
        assert(erhai_osk_right_panel(false, false, true, shown) == ERHAI_RIGHT_OUT);
        assert(erhai_osk_right_panel(false, true, true, shown) == (shown ? ERHAI_RIGHT_FRONT : ERHAI_RIGHT_SLIDE));
    }
}

static void testPendingFocus() {
    // A query launched before the switch still owns the caret after entry, Return or Hide.
    for (bool returned : {false, true}) {
        ErhaiOskRise rise = {ERHAI_OSK_AUTO, returned, false, false};
        ErhaiOskFocus query = {1, true};
        assert(erhai_osk_ask_selection(rise, query) == !returned);
        assert(erhai_osk_update_focus(&query, 1, &rise, true, 1, 2));
        assert(!query.pending && rise.text && rise.up == returned);
        assert(erhai_osk_ask_selection(rise, query) == !returned);
        if (!returned) {
            erhai_osk_pressed(&rise, false);
            erhai_osk_looked(&rise, false, false, false);
            assert(!rise.up);
            erhai_osk_looked(&rise, true, true, false);
            assert(!rise.up);
            erhai_osk_looked(&rise, false, true, false);
            assert(rise.up);
        }
    }
    ErhaiOskRise rise = {ERHAI_OSK_AUTO, false, false, false};
    ErhaiOskFocus query = {3, true};
    // The original controller has entered a second time. Discard the first reply even if the identity matches.
    assert(!erhai_osk_update_focus(&query, 1, &rise, true, 1, 1));
    assert(query.pending && !rise.text && !rise.up);
    assert(erhai_osk_update_focus(&query, 3, &rise, true, 2, 2));
    assert(rise.text && rise.up);
    query.pending = true;
    assert(erhai_osk_update_focus(&query, ++query.serial, &rise, false, 2, 3));
    assert(!rise.text && rise.up);
    assert(!erhai_osk_update_focus(&query, query.serial, &rise, true, 3, 3));
}

static void testLayoutSnapshot() {
    const uint64_t whole = kLayoutCount + kLayoutWhole, halves = kLayoutCount + kLayoutSplit;
    const uint64_t far = whole + (uint64_t{kLayoutCount} << 32);
    assert(!erhai_osk_keys_visible(whole, far, 1));
    assert(!erhai_osk_keys_visible(kLayoutCount, kLayoutCount, 0));
    assert(erhai_osk_keys_visible(whole, whole, 1));
    assert(erhai_osk_keys_visible(halves, halves, 2));
    assert(!erhai_osk_keys_visible(halves, halves, 1));
    assert(!erhai_osk_keys_visible(whole, whole, 2));
    assert(!erhai_osk_keys_visible(whole, whole + kLayoutCount, 1));
    assert(!erhai_osk_keys_visible(whole, halves, 2));
    assert(!erhai_osk_keys_visible(0, 0, 1));
    assert(!erhai_osk_keys_visible(kLayoutCount, kLayoutCount, 1));
    assert(!erhai_osk_keys_visible(kLayoutHidden, kLayoutHidden, 1));
    assert(!erhai_osk_keys_visible(kLayoutPad, kLayoutPad, 1));
    assert(!erhai_osk_keys_visible(kLayoutPad, kLayoutPad, kLayoutPad));
}

static void testPointerClassification() {
    const bool keyboard = erhai_osk_types_letters(kTouchDescriptor, sizeof kTouchDescriptor);
    const bool pointer = erhai_osk_types_letters(kPadDescriptor, sizeof kPadDescriptor);
    assert(keyboard && !pointer);
    // Probe both descriptors without a Built-In or Virtual short circuit. The primary usage and letters are independent.
    assert(erhai_osk_is_external_keyboard(false, 0, 0, "USB", 1, 6, keyboard));
    assert(!erhai_osk_is_external_keyboard(false, 0, 0, "USB", 1, 6, pointer));
    assert(!erhai_osk_is_external_keyboard(false, 0, 0, "USB", 1, 2, keyboard));
    assert(!erhai_osk_is_external_keyboard(false, 0, 0, "USB", 1, 2, pointer));
    // Reusing the keyboard product would match the one slot the agent reserves for this user.
    const char *name = "ErhaiTouchKeyboard", *mouse = ERHAI_OSK_PAD_PRODUCT("ErhaiTouchKeyboard");
    assert(erhai_osk_streq(mouse, "ErhaiTouchKeyboard Mouse"));
    assert(erhai_osk_is_ours(name, "42", name, "42"));
    assert(!erhai_osk_is_ours(mouse, "42", name, "42"));
    assert(!erhai_osk_is_ours(name, "43", name, "42"));
    assert(!erhai_osk_is_ours(nullptr, "42", name, "42"));
    assert(!erhai_osk_is_ours(name, nullptr, name, "42"));
}

static void testPadEligibility() {
    // Each positive fact is false for both a negative answer and an unknown one (absent or ill-typed).
    for (const auto mode : {ERHAI_OSK_MANUAL, ERHAI_OSK_AUTO}) {
        assert(erhai_osk_pad_allowed(true, true, true, true, false, mode));
        assert(!erhai_osk_pad_allowed(false, true, true, true, false, mode));
        assert(!erhai_osk_pad_allowed(true, false, true, true, false, mode));
        assert(!erhai_osk_pad_allowed(true, true, false, true, false, mode));
        assert(!erhai_osk_pad_allowed(true, true, true, false, false, mode));
        assert(!erhai_osk_pad_allowed(true, true, true, true, true, mode));
    }
    assert(!erhai_osk_pad_allowed(true, true, true, true, false, ERHAI_OSK_ALWAYS));
    // Pair events by index so two reasons accidentally sharing a bit are still exercised.
    const unsigned reasons[] = {ERHAI_OSK_LOCKED, ERHAI_OSK_INACTIVE, ERHAI_OSK_ASLEEP};
    const size_t count = sizeof reasons / sizeof reasons[0];
    for (size_t i = 0; i < count; ++i) {
        const unsigned reason = reasons[i];
        unsigned blocked = 0;
        assert(erhai_osk_session(&blocked, reason, true, true));
        assert(!erhai_osk_pad_allowed(true, true, true, true, blocked, ERHAI_OSK_AUTO));
        for (size_t j = 0; j < count; ++j) {
            if (i == j) continue;
            const unsigned other = reasons[j];
            assert(!erhai_osk_session(&blocked, other, true, false));
            assert(!erhai_osk_session(&blocked, other, false, false));
            assert(blocked == reason);
            assert(!erhai_osk_pad_allowed(true, true, true, true, blocked, ERHAI_OSK_AUTO));
        }
        assert(!erhai_osk_session(&blocked, reason, false, false));
        assert(!blocked);
    }
}

static void testLockOrdering() {
    // With a hardware keyboard the agent does not send a new mode when the screen locks.
    ErhaiOskFacts facts = {};
    facts.keyboard = true;
    assert(erhai_osk_target(facts).touch == ERHAI_OSK_MANUAL);
    facts.loginOrLocked = true;
    assert(erhai_osk_target(facts).touch == ERHAI_OSK_MANUAL);
    unsigned blocked = 0;
    assert(erhai_osk_session(&blocked, ERHAI_OSK_LOCKED, true, true));
    assert(!erhai_osk_pad_allowed(true, true, true, true, blocked, erhai_osk_target(facts).touch));

    // Without a hardware keyboard, either the lock notice or ALWAYS can arrive first.
    facts.keyboard = false;
    const auto mode = erhai_osk_target(facts).touch;
    assert(mode == ERHAI_OSK_ALWAYS);
    const uint64_t always = (ERHAI_OSK_MODE_BITS + 1) | ERHAI_OSK_ALWAYS;
    for (bool lockFirst : {true, false}) {
        blocked = 0;
        ErhaiOskRise rise = {};
        erhai_osk_set_mode(&rise, ERHAI_OSK_AUTO);
        assert(erhai_osk_pad_allowed(true, true, true, true, blocked, rise.mode));
        if (lockFirst) {
            assert(erhai_osk_session(&blocked, ERHAI_OSK_LOCKED, true, true));
            assert(!erhai_osk_pad_allowed(true, true, true, true, blocked, rise.mode));
        }
        erhai_osk_set_mode(&rise, mode);
        assert(rise.up);
        assert(!erhai_osk_pad_allowed(true, true, true, true, blocked, rise.mode));
        if (!lockFirst) assert(!erhai_osk_session(&blocked, ERHAI_OSK_LOCKED, true, false));
        assert(!erhai_osk_seen(always, always, rise.up, false));
        assert(erhai_osk_seen(always, always, rise.up, true));
        erhai_osk_set_mode(&rise, ERHAI_OSK_AUTO);
        assert(!rise.up);
        assert(!erhai_osk_pad_allowed(true, true, true, true, blocked, rise.mode));
        assert(!erhai_osk_session(&blocked, ERHAI_OSK_LOCKED, false, false));
        assert(erhai_osk_pad_allowed(true, true, true, true, blocked, rise.mode));
    }
    assert(!erhai_osk_seen(always, ERHAI_OSK_AUTO, true, true));
    assert(!erhai_osk_seen(always, always + (uint64_t{1} << 32), true, true));
    assert(!erhai_osk_seen(always, ERHAI_OSK_ALWAYS, true, true));  // same mode, different request
    assert(!erhai_osk_seen(always, always, true, false));          // same window still shows the pad
    assert(!erhai_osk_seen(always, always, false, true));
    assert(!erhai_osk_seen(0, 0, true, true));
    assert(!erhai_osk_seen(ERHAI_OSK_AUTO, ERHAI_OSK_AUTO, true, true));
    assert(erhai_osk_seen(always, always, true, true));
}

static void testIcon() {
    assert(!erhai_osk_current(1, 1 + (uint64_t{1} << 32)));
    for (bool up : {false, true}) {
        assert(pad_show(kPadReturn, up));
        assert(!pad_show(kPadHide, up));
        assert(pad_show(kPadError, up) == up);
    }
    const double interval = 0.5;  // test input for the user's double-click interval
    struct Case {
        bool shown, pad;
        ErhaiOskAction tap, hold;
    };
    const Case starts[] = {
        {false, false, ERHAI_OSK_SHOW, ERHAI_OSK_PAD},
        {true, false, ERHAI_OSK_HIDE, ERHAI_OSK_PAD},  // whole
        {true, false, ERHAI_OSK_HIDE, ERHAI_OSK_PAD},  // split
        {true, true, ERHAI_OSK_HIDE, ERHAI_OSK_SHOW},
    };
    for (const auto &s : starts) {
        const auto icon = [&](bool valid, double held, bool beganEligible, bool eligible) {
            bool armed = true;
            const auto first = erhai_osk_icon(&armed, valid, held, interval, beganEligible, eligible, s.pad, s.shown);
            assert(!armed);
            assert(erhai_osk_icon(&armed, true, held, interval, true, true, s.pad, s.shown) == ERHAI_OSK_IGNORE);
            return first;
        };
        assert(icon(erhai_osk_current(1, 1), interval / 2, true, true) == s.tap);
        assert(icon(true, interval / 2, false, false) == s.tap);
        assert(icon(true, interval / 2, false, true) == s.tap);
        assert(icon(true, interval, true, true) == s.hold);
        assert(icon(true, interval * 2, true, true) == s.hold);
        assert(icon(true, interval, false, true) == ERHAI_OSK_IGNORE);
        assert(icon(true, interval, false, false) == ERHAI_OSK_IGNORE);
        for (double held : {0.0, interval}) {
            assert(icon(false, held, true, true) == ERHAI_OSK_IGNORE);
            assert(icon(erhai_osk_current(1, 2), held, true, true) == ERHAI_OSK_IGNORE);
            assert(icon(true, held, true, false) == ERHAI_OSK_IGNORE);
        }
    }
}

int main() {
    testPointerClassification();
    testPadEligibility();
    testSessionFields();
    testLockOrdering();
    testIcon();
    testInterruptedHide();
    testPendingFocus();
    testLayoutSnapshot();
    testLayoutPublication();
    testDeviceClassification();
    testLetters();
    testRules();
    testRise();
    testSystemKeyboard();
    std::puts("osk policy PASS");
    return 0;
}
