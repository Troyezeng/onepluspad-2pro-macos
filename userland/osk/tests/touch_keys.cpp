// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for touch keyboard and trackpad regions and the reports their fingers send.
#include "../TouchKeys.h"
#include "../TouchPad.h"
using IOHIDUserDeviceRef = struct Pointer *;
static void IOHIDUserDeviceCancel(IOHIDUserDeviceRef);
#include "../PadDevice.h"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <set>
#include <utility>
#include <vector>

enum : unsigned { kA = 0x04, kB = 0x05, kShift = 0xe1, kRightShift = 0xe5, kOption = 0xe2, kCommand = 0xe3 };

static unsigned keyOf(unsigned usage) {
    for (unsigned key = 0; key < kTouchKeyCount; ++key)
        if (kTouchKeys[key].usage == usage) return key;
    assert(!"no such key");
    return 0;
}

static void testLayout() {
    unsigned quarters[kTouchRows] = {}, row = 0;
    std::set<unsigned> usages;
    for (const TouchKey &key : kTouchKeys) {
        assert(key.row == row || key.row == row + 1);  // touch_rect takes a row's keys to be neighbours in the table
        row = key.row;
        quarters[row] += key.quarters;
        assert(usages.insert(key.usage).second);
        assert((key.name == nullptr) == (key.mac != kTouchNoCode));
    }
    for (unsigned sum : quarters) assert(sum == kTouchRowQuarters);

    const float screens[][2] = {{1696, 1200}, {1200, 1696}, {3392, 2400}, {2400, 3392}, {1132, 800}, {800, 1132}};
    for (const auto &screen : screens) {
        const float w = screen[0], h = touch_height(w, screen[1]);
        assert(h > 0 && h <= screen[1] * 0.4f);
        // In portrait there is room for square keys.
        if (w < screen[1]) assert(std::fabs(h / kTouchRows - w * 4 / kTouchRowQuarters) < 0.01f);
        double area = 0;
        for (unsigned a = 0; a < kTouchKeyCount; ++a) {
            const TouchRect r = touch_rect(a, kTouchWhole, w, h);
            assert(r.x >= 0 && r.y >= 0 && r.x + r.w <= w + 0.01f && r.y + r.h <= h + 0.01f);
            area += double(r.w) * r.h;
            assert(touch_hit(r.x + r.w / 2, r.y + r.h / 2, kTouchWhole, w, h) == a);
            for (unsigned b = 0; b < a; ++b) {
                const TouchRect o = touch_rect(b, kTouchWhole, w, h);
                assert(r.x + 0.01f >= o.x + o.w || o.x + 0.01f >= r.x + r.w || r.y + 0.01f >= o.y + o.h || o.y + 0.01f >= r.y + r.h);
            }
        }
        // As much as the keyboard and no overlap: no gap either.
        assert(std::fabs(area / (double(w) * h) - 1) < 1e-4);
        assert(touch_hit(-1, h / 2, kTouchWhole, w, h) == kTouchKeyCount && touch_hit(w / 2, h, kTouchWhole, w, h) == kTouchKeyCount);
    }
}

// The halves have every key of the whole between them and only the space bar twice, each as large as every other.
static void testHalves() {
    const float cell = 1200.f / kTouchRowQuarters, h = touch_height(1200, 1200);
    assert(h == 375);
    unsigned both = 0;
    for (unsigned key = 0; key < kTouchKeyCount; ++key) {
        const TouchRect whole = touch_rect(key, kTouchWhole, 1200, h);
        float width = 0;
        unsigned parts = 0;
        for (const TouchPart part : {kTouchLeftHalf, kTouchRightHalf}) {
            const float w = cell * kTouchPartQuarters[part];
            const TouchRect r = touch_rect(key, part, w, h);
            if (!r.w) continue;
            ++parts;
            width += r.w;
            assert(r.x > -0.01f && r.x + r.w < w + 0.01f && r.y == whole.y && r.h == whole.h);
            assert(touch_hit(r.x + r.w / 2, r.y + r.h / 2, part, w, h) == key);
        }
        assert(std::fabs(width - whole.w) < 0.01f);
        both += parts == 2;
        assert(parts == 1 || (parts == 2 && kTouchKeys[key].usage == kTouchSpace));
    }
    assert(both == 1);
    // Left and right edges are straight, the inner ones follow the keys: past them is nothing.
    const float left = cell * kTouchPartQuarters[kTouchLeftHalf], right = cell * kTouchPartQuarters[kTouchRightHalf];
    const unsigned leftOf[] = {0x23, 0x17, 0x0a, 0x05, kTouchSpace}, rightOf[] = {0x24, 0x1c, 0x0b, 0x11, kTouchSpace};
    for (unsigned row = 0; row < kTouchRows; ++row) {
        const float y = h * (row + 0.5f) / kTouchRows;
        assert(kTouchKeys[touch_hit(0, y, kTouchLeftHalf, left, h)].row == row);
        assert(kTouchKeys[touch_hit(right - 1, y, kTouchRightHalf, right, h)].row == row);
        assert(touch_hit(cell * kTouchCut[row] - 1, y, kTouchLeftHalf, left, h) == keyOf(leftOf[row]));
        assert(touch_hit(cell * (kTouchCut[row] - kTouchPartStart[kTouchRightHalf]) + 1, y, kTouchRightHalf, right, h) == keyOf(rightOf[row]));
    }
    assert(touch_hit(left - 1, h * 0.3f, kTouchLeftHalf, left, h) == kTouchKeyCount);
}

// The input bits the descriptor declares, and a usage in them at the place the report has it.
static void testDescriptor() {
    unsigned size = 0, count = 0, input = 0, output = 0;
    for (unsigned i = 0; i < sizeof(kTouchDescriptor);) {
        const uint8_t item = kTouchDescriptor[i], length = item & 3;
        const uint8_t value = length ? kTouchDescriptor[i + 1] : 0;
        if ((item & 0xfc) == 0x74) size = value;
        if ((item & 0xfc) == 0x94) count = value;
        if ((item & 0xfc) == 0x80) input += size * count;
        if ((item & 0xfc) == 0x90) output += size * count;
        i += 1 + length;
    }
    assert(input == 8 * sizeof(TouchReport) && sizeof(TouchReport) == 13 && output == 8);
    for (const TouchKey &key : kTouchKeys)
        assert(key.usage < 8 * sizeof(TouchReport::keys) || (key.usage >= kTouchModifiers && key.usage < kTouchModifiers + 8) ||
               key.usage >= kTouchGlobe);
}

// Fingers on the keys, and the reports they sent.
struct Hands {
    TouchState state = {};
    std::vector<TouchReport> sent;

    void take(TouchReports out) {
        assert(out.count <= 3);
        for (unsigned i = 0; i < out.count; ++i) {
            // A modifier and a key never change together: which came first would be the system's guess.
            const TouchReport before = sent.empty() ? TouchReport{} : sent.back(), &after = out.report[i];
            const bool keys = memcmp(before.keys, after.keys, sizeof(after.keys)) || before.fn != after.fn;
            assert(keys != (before.modifiers != after.modifiers));
            sent.push_back(after);
        }
        assert(sent.empty() || !memcmp(&sent.back(), &state.now, sizeof(state.now)));
    }
    void down(unsigned usage) { take(touch_down(&state, keyOf(usage))); }
    void up(unsigned usage, bool tapped = true) { take(touch_up(&state, keyOf(usage), tapped)); }
    void tap(unsigned usage) { down(usage), up(usage); }
    bool has(unsigned usage) const {
        const TouchReport &r = state.now;
        return usage >= kTouchModifiers ? r.modifiers >> (usage - kTouchModifiers) & 1 : r.keys[usage / 8] >> usage % 8 & 1;
    }
    bool idle() const { return !state.now.modifiers && !state.now.fn && !memcmp(state.now.keys, TouchReport{}.keys, 11); }
};

static void testKeys() {
    Hands h;
    // The second key goes down before the first lifts, as in fast typing.
    h.down(kA), h.down(kB);
    assert(h.has(kA) && h.has(kB));
    h.up(kA);
    assert(!h.has(kA) && h.has(kB));
    h.up(kB);
    assert(h.idle() && h.sent.size() == 4);

    // A second finger on a key that is down types it again, and the key is up when both have lifted.
    h.sent.clear();
    h.down(kA), h.down(kA);
    assert(h.sent.size() == 3 && h.has(kA));
    h.up(kA);
    assert(h.has(kA));
    h.up(kA);
    assert(h.idle());

    h.down(kTouchGlobe);
    assert(h.state.now.fn == 1);
    h.up(kTouchGlobe);
    assert(h.idle());
}

static void testTappedModifiers() {
    Hands h;
    // For one key, up to its lift.
    h.tap(kShift);
    assert(h.has(kShift));
    h.down(kA);
    assert(h.has(kShift));
    h.up(kA);
    assert(h.idle());

    // The next key goes down first: without the shift.
    h.tap(kShift), h.down(kA), h.down(kB);
    assert(!h.has(kShift) && h.has(kA) && h.has(kB));
    h.up(kA), h.up(kB);
    assert(h.idle());

    // Two of them for the same key.
    h.tap(kCommand), h.tap(kShift);
    assert(h.has(kCommand) && h.has(kShift));
    h.tap(kA);
    assert(h.idle());

    // Tapped again: not for the next key, and an application that counts presses sees two.
    h.sent.clear();
    h.tap(kShift), h.tap(kShift);
    assert(h.idle() && h.sent.size() == 4);
    for (unsigned i = 0; i < 4; ++i) assert(h.sent[i].modifiers == (i % 2 ? 0 : 2));
    // A tapped one that is then held belongs to the finger.
    h.tap(kShift), h.down(kShift), h.tap(kA), h.tap(kB);
    assert(h.has(kShift));
    h.up(kShift);
    assert(h.idle());

    // The Globe key and caps lock are not the next key.
    h.tap(kShift), h.tap(kTouchGlobe), h.tap(kTouchCapsLock);
    assert(h.has(kShift));
    h.tap(kA);
    assert(h.idle());
}

static void testHeldModifiers() {
    Hands h;
    h.down(kShift), h.tap(kA), h.tap(kB);
    assert(h.has(kShift));
    h.up(kShift);  // short, but a key went down with it
    assert(h.idle());

    h.down(kShift), h.up(kShift, false);
    assert(h.idle());

    // Each shift is its own.
    h.down(kShift), h.down(kRightShift), h.up(kShift, false);
    assert(!h.has(kShift) && h.has(kRightShift));
    h.up(kRightShift, false);
    assert(h.idle());

    // One held, one tapped: the tapped one goes with the key, the held one stays.
    h.down(kOption), h.tap(kShift), h.tap(kA);
    assert(h.has(kOption) && !h.has(kShift));
    h.up(kOption);
    assert(h.idle());
}

static void testRelease() {
    Hands h;
    h.down(kShift), h.down(kA);
    const TouchReport none = {};
    TouchReports out = touch_release(&h.state);
    assert(out.count == 1 && !memcmp(&out.report[0], &none, sizeof(none)) && h.idle());
    // Nothing more to say, also when the fingers that were on the keys lift.
    assert(touch_release(&h.state).count == 0);
    assert(touch_up(&h.state, keyOf(kA), true).count == 0 && touch_up(&h.state, keyOf(kShift), true).count == 0 && h.idle());
}

static void testShortcut() {
    TouchReport out[4];
    touch_shortcut(0x0a, 0x20, out);   // Shift, Command and 3
    Hands h;
    for (const TouchReport &report : out) {
        h.state.now = report;
        h.take({{report}, 1});
        assert(h.has(0x20) == (&report == &out[1]));
        assert((h.has(kShift) && h.has(kCommand)) == (&report != &out[3]));
    }
    assert(h.idle());
}

static void testPadDescriptor() {
    // Decode the input items as a consumer would (HID 1.11, B.2).
    int page = -1, first = -1, last = -1, low = 0, high = 0;
    unsigned depth = 0, inputs = 0, size = 0, count = 0, bits = 0;
    std::vector<int> usages;
    for (size_t i = 0; i < sizeof(kPadDescriptor);) {
        const unsigned item = kPadDescriptor[i++];
        assert(item == 0xc0 || ((item & 3) == 1 && i < sizeof(kPadDescriptor)));
        const int value = item == 0xc0 ? 0 : kPadDescriptor[i++];
        switch (item) {
            case 0x05: page = value; break;
            case 0x09: usages.push_back(value); break;
            case 0x19: first = value; break;
            case 0x29: last = value; break;
            case 0x15: low = int8_t(value); break;
            case 0x25: high = int8_t(value); break;
            case 0x75: size = value; break;
            case 0x95: count = value; break;
            case 0xa1:
                assert(page == 1 && usages.size() == 1);
                if (depth == 0) assert(usages.front() == 2 && value == 1);  // Mouse application
                else assert(depth == 1 && usages.front() == 1 && value == 0);  // Physical pointer
                ++depth;
                usages.clear();
                break;
            case 0xc0:
                assert(depth);
                --depth;
                break;
            case 0x81:
                assert(depth == 2);
                if (inputs == 0) {
                    assert(page == 9 && first == 1 && last == 3 && low == 0 && high == 1);
                    assert(size == 1 && count == 3 && value == 2);
                } else if (inputs == 1) {
                    assert(bits == 3 && size * count == 5 && (value & 1));
                } else {
                    assert(bits == 8 && page == 1 && usages == (std::vector<int>{0x30, 0x31}));
                    assert(low == -127 && high == 127 && size == 8 && count == 2 && value == 6);
                }
                bits += size * count;
                ++inputs;
                usages.clear();
                break;
            default: assert(!"unexpected HID item");
        }
    }
    assert(depth == 0 && inputs == 3 && bits == 24 && sizeof(PadReport) == 3);
}

static void testPadLayout() {
    for (float w : {1200.f, 1696.f}) {
        const float h = touch_height(w, 1200);
        const TouchRect right = touch_rect(keyOf(kTouchRight), kTouchWhole, w, h);
        const TouchRect hide = touch_rect(keyOf(kTouchHide), kTouchWhole, w, h);
        assert(pad_hit(0, 0, w, h) == kPadMove);
        assert(pad_hit(w - 1, right.y - 1, w, h) == kPadMove);
        assert(pad_hit(w / 2 - 1, right.y, w, h) == kPadPrimary);
        assert(pad_hit(w / 2, right.y, w, h) == kPadSecondary);
        assert(pad_hit(right.x - 1, h - 1, w, h) == kPadSecondary);
        assert(pad_hit(right.x, h - 1, w, h) == kPadReturn);
        assert(pad_hit(hide.x, h - 1, w, h) == kPadHide);
        assert(pad_hit(-1, 0, w, h) == kPadNone && pad_hit(w, h - 1, w, h) == kPadNone);
        assert(pad_hit(0, h, w, h) == kPadNone && pad_hit(0, -1, w, h) == kPadNone);
    }
}

struct Pad {
    TouchPad state = {};
    std::vector<std::array<int, 3>> frames;
    size_t failAt = 0;
    static bool send(void *context, PadReport report) {
        Pad &p = *static_cast<Pad *>(context);
        const auto *b = reinterpret_cast<const unsigned char *>(&report);
        assert(!(b[0] & ~3) && b[1] != 0x80 && b[2] != 0x80);
        p.frames.push_back({b[0], int8_t(b[1]), int8_t(b[2])});
        return p.frames.size() != p.failAt;
    }
    PadRole touch(unsigned id, PadPhase phase, PadRole hit = kPadNone, double x = 0, double y = 0) {
        return pad_touch(&state, id, phase, hit, x, y, send, this);
    }
    void move(unsigned id, double x, double y) { assert(touch(id, kPadMoved, kPadMove, x, y) == kPadNone); }
    void check(std::initializer_list<std::array<int, 3>> expected) {
        assert(frames == decltype(frames)(expected));
        frames.clear();
    }
};

static void testPadHandoff(bool newFirst) {
    Pad p;
    uintptr_t seen = 0;
    p.touch(1, kPadBegan, kPadPrimary);
    p.touch(2, kPadBegan, kPadMove, 10, 10);
    p.move(2, 14, 8);
    // Two callbacks for one event. An unordered set can present either finger first.
    PadPhase changes[] = {kPadEnded, kPadBegan};
    if (newFirst) std::swap(changes[0], changes[1]);
    for (unsigned i = 0; i < 2; ++i) {
        const bool fresh = pad_event(&seen, 42);
        assert(fresh == (i == 0));
        if (!fresh) continue;
        for (PadPhase phase : kPadOrder) {
            for (PadPhase change : changes) {
                if (change != phase) continue;
                if (phase == kPadEnded) p.touch(2, phase);
                else p.touch(3, phase, kPadMove, 900, 100);
            }
        }
    }
    assert(pad_event(&seen, 43));
    // Replay a stream of distinct event identifiers with a callback for each phase.
    for (unsigned event = 1; event < 1000; ++event) {
        assert(pad_event(&seen, event));
        for (unsigned copy = 0; copy < sizeof(kPadOrder) / sizeof(*kPadOrder); ++copy)
            assert(!pad_event(&seen, event));
    }
    p.touch(4, kPadBegan, kPadMove);
    p.move(4, 12, 20);
    p.move(2, 10, 12);
    p.move(3, 897, 101);
    p.touch(3, kPadCancelled);
    p.touch(1, kPadEnded);
    p.check({{1, 0, 0}, {1, 4, -2}, {1, -3, 1}, {0, 0, 0}});
}

static void testPadButtons() {
    Pad p;
    p.touch(1, kPadBegan, kPadSecondary);
    p.touch(1, kPadEnded);
    p.check({{2, 0, 0}, {0, 0, 0}});
    p.touch(1, kPadBegan, kPadPrimary);
    p.touch(2, kPadBegan, kPadSecondary);
    p.touch(2, kPadCancelled);
    p.touch(1, kPadEnded);
    p.check({{1, 0, 0}, {3, 0, 0}, {1, 0, 0}, {0, 0, 0}});
}

static void testPadMovement() {
    for (int sign : {-1, 1}) {
        for (int dx : {127, 128, 300}) {
            const int dy = dx == 300 ? -260 : -dx;
            Pad p;
            p.touch(1, kPadBegan, kPadPrimary);
            p.check({{1, 0, 0}});
            p.touch(2, kPadBegan, kPadMove, 400, 300);
            p.move(2, 400 + sign * dx, 300 + sign * dy);
            int sumX = 0, sumY = 0;
            for (auto r : p.frames) {
                assert(r[0] == 1 && (r[1] || r[2]));
                sumX += r[1];
                sumY += r[2];
            }
            assert(sumX == dx * sign && sumY == dy * sign);
        }
    }
    Pad p;
    p.touch(1, kPadBegan, kPadMove, 5, 5);
    for (int i = 1; i <= 4; ++i) p.move(1, 5 + i * .25, 5 - i * .25);
    p.check({{0, 1, -1}});
}

static void testPadCancel() {
    Pad p;
    p.touch(1, kPadBegan, kPadPrimary);
    p.touch(2, kPadBegan, kPadMove);
    p.move(2, .75, .75);
    p.touch(0, pad_phase(kPadCancelled, false));
    p.check({{1, 0, 0}, {0, 0, 0}});
    p.touch(0, kPadCancelAll);
    p.move(2, 2, 2);
    p.touch(1, kPadEnded);
    p.touch(2, kPadBegan, kPadMove, 10, 10);
    p.move(2, 10.5, 10.5);
    p.touch(2, kPadEnded);
    for (const auto role : {kPadReturn, kPadHide}) {
        p.touch(1, kPadBegan, role);
        assert(p.touch(1, kPadCancelled, role) == kPadNone);
        assert(p.touch(1, kPadEnded, role) == kPadNone);
        p.touch(1, kPadBegan, role);
        assert(p.touch(1, kPadEnded, kPadMove) == kPadNone);
        p.touch(1, kPadBegan, role);
        assert(p.touch(1, pad_phase(kPadEnded, false), role) == role);
    }
    p.check({});
}

static void testPadSingleCancellation() {
    Pad p;
    for (const auto control : {kPadReturn, kPadHide}) {
        p.touch(1, kPadBegan, kPadPrimary);
        p.touch(2, kPadBegan, kPadMove, 1, 1);
        p.touch(3, kPadBegan, control);
        p.move(2, 1.75, .25);
        assert(p.touch(2, pad_phase(kPadCancelled, true)) == kPadNone);
        // Cancellation wins over an end of the same control in the same event.
        for (PadPhase phase : kPadOrder) {
            if (phase == kPadEnded || phase == kPadCancelled)
                assert(p.touch(3, pad_phase(phase, true), control) == kPadNone);
        }
        p.touch(4, kPadBegan, kPadMove, 600, 100);
        p.move(2, 0, 0);
        p.move(4, 600.5, 99.5);
        p.check({{1, 0, 0}});
        p.move(4, 601, 99);
        assert(p.touch(4, kPadEnded, control) == kPadNone);
        p.touch(1, kPadCancelled);
        p.touch(1, kPadEnded);
        p.check({{1, 1, -1}, {0, 0, 0}});
    }

    p.touch(1, kPadBegan, kPadPrimary);
    p.touch(2, kPadBegan, kPadSecondary);
    p.touch(3, kPadBegan, kPadReturn);
    p.touch(4, kPadBegan, kPadHide);
    p.touch(1, pad_phase(kPadCancelled, false));
    assert(p.touch(3, kPadEnded, kPadReturn) == kPadNone);
    assert(p.touch(4, kPadEnded, kPadHide) == kPadNone);
    p.touch(0, kPadCancelAll);
    p.check({{1, 0, 0}, {3, 0, 0}, {0, 0, 0}});
}

static void testPadErrors() {
    Pad p;
    p.touch(1, kPadBegan, kPadPrimary);
    p.touch(2, kPadBegan, kPadMove);
    p.failAt = 2;
    assert(p.touch(2, kPadMoved, kPadMove, 300, 0) == kPadError);
    p.check({{1, 0, 0}, {1, 127, 0}});
    p.failAt = 1;
    assert(p.touch(0, kPadCancelAll) == kPadError);
    assert(p.touch(0, kPadCancelAll) == kPadNone);
    p.check({{0, 0, 0}});
    assert(p.touch(1, kPadBegan, kPadSecondary) == kPadError);
    assert(p.touch(0, kPadCancelAll) == kPadNone);
    p.check({{2, 0, 0}, {0, 0, 0}});

    // A failed partial release leaves the other button down. A failed zero is never retried.
    p.failAt = 3;
    p.touch(1, kPadBegan, kPadPrimary);
    p.touch(2, kPadBegan, kPadSecondary);
    assert(p.touch(1, kPadCancelled) == kPadError);
    assert(p.touch(0, kPadCancelAll) == kPadNone);
    p.touch(2, kPadEnded);
    p.check({{1, 0, 0}, {3, 0, 0}, {2, 0, 0}, {0, 0, 0}});
    p.failAt = 2;
    p.touch(1, kPadBegan, kPadPrimary);
    assert(p.touch(1, kPadEnded) == kPadError);
    p.touch(0, kPadCancelAll);
    p.check({{1, 0, 0}, {0, 0, 0}});

    // Fail the second packet of a three-packet move. Only the release can follow.
    p.failAt = 3;
    p.touch(1, kPadBegan, kPadPrimary);
    p.touch(2, kPadBegan, kPadMove);
    assert(p.touch(2, kPadMoved, kPadMove, 300, -260) == kPadError);
    p.touch(0, kPadCancelAll);
    p.check({{1, 0, 0}, {1, 127, -127}, {1, 127, -127}, {0, 0, 0}});
}

// Stub only the platform calls. Use the keyboard's disconnect path, including the device slot.
struct Pointer {
    Pad pad;
    IOHIDUserDeviceRef current = this;
    unsigned clears = 0, cancels = 0;
    static void clear(void *context) {
        Pointer &p = *static_cast<Pointer *>(context);
        assert(!p.current && !p.pad.state.buttons);
        for (auto owner : p.pad.state.owner) assert(!owner);
        assert(!p.pad.state.x && !p.pad.state.y);
        ++p.clears;
    }
    bool disconnect() { return pad_disconnect(&current, &pad.state, clear, this); }
};

static bool sendPad(void *context, PadReport report) {
    PadOutput &out = *static_cast<PadOutput *>(context);
    Pointer &p = *out.device;
    assert(!p.current && !p.clears && !p.cancels);
    assert(!p.pad.frames.empty() && out.before == p.pad.frames.back()[0] && !out.revoked);
    return Pad::send(&p.pad, report);
}

static void IOHIDUserDeviceCancel(IOHIDUserDeviceRef device) {
    assert(device && !device->current && device->clears == 1);
    ++device->cancels;
}

static void testPadDisconnect() {
    Pointer idle;
    assert(idle.disconnect());
    assert(idle.clears == 1 && idle.cancels == 1);
    idle.pad.check({});

    for (bool failRelease : {false, true}) {
        // With both buttons held, the other bit can still trigger a release if one is cleared too early.
        for (auto [button, mask] : {std::pair{kPadPrimary, 1}, std::pair{kPadSecondary, 2}}) {
            Pointer p;
            p.pad.touch(1, kPadBegan, button);
            if (failRelease) p.pad.failAt = 2;
            assert(p.disconnect() == !failRelease);
            assert(p.clears == 1 && p.cancels == 1);
            p.pad.check({{mask, 0, 0}, {0, 0, 0}});
        }

        Pointer p;
        p.pad.touch(1, kPadBegan, kPadPrimary);
        p.pad.touch(2, kPadBegan, kPadSecondary);
        p.pad.touch(3, kPadBegan, kPadMove, 1, 1);
        p.pad.move(3, 1.75, 1.25);
        if (failRelease) p.pad.failAt = 3;
        assert(p.disconnect() == !failRelease);
        assert(p.clears == 1 && p.cancels == 1);
        assert(p.disconnect());
        assert(p.clears == 2 && p.cancels == 1);
        p.pad.check({{1, 0, 0}, {3, 0, 0}, {0, 0, 0}});
    }

    // The lift already tried to release. Disconnect must cancel without retrying that failed zero.
    Pointer p;
    p.pad.touch(1, kPadBegan, kPadPrimary);
    p.pad.failAt = 2;
    assert(p.pad.touch(1, kPadEnded) == kPadError);
    assert(p.disconnect());
    assert(p.cancels == 1);
    p.pad.check({{1, 0, 0}, {0, 0, 0}});
}

int main() {
    testPadDescriptor();
    testPadLayout();
    testPadHandoff(false);
    testPadHandoff(true);
    testPadButtons();
    testPadMovement();
    testPadCancel();
    testPadSingleCancellation();
    testPadErrors();
    testPadDisconnect();
    testLayout();
    testHalves();
    testDescriptor();
    testKeys();
    testTappedModifiers();
    testHeldModifiers();
    testRelease();
    testShortcut();
    std::puts("touch keys PASS");
    return 0;
}
