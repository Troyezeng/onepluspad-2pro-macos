// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "../OskPolicy.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace layout_test {
// notify.h. A failed write leaves the previous value readable.
constexpr int NOTIFY_TOKEN_INVALID = -1;
constexpr uint32_t NOTIFY_STATUS_OK = 0, NOTIFY_STATUS_FAILED = 1000000;
static uint64_t published;
static bool failWrite, failRead, advanceAfterRead;

static uint32_t notify_set_state(int, uint64_t state) {
    if (failWrite) return NOTIFY_STATUS_FAILED;
    published = state;
    return NOTIFY_STATUS_OK;
}

static uint32_t notify_get_state(int, uint64_t *state) {
    if (failRead) return NOTIFY_STATUS_FAILED;
    *state = published;
    if (advanceAfterRead) published += kLayoutCount;
    return NOTIFY_STATUS_OK;
}

#include "../OskLayout.h"

// F_GETLK ignores the caller's own locks. Fork after each update so the reader also inherits that notify value.
static void query(int fd, bool expected, uint64_t value) {
    const pid_t owner = getpid(), child = fork();
    assert(child >= 0);
    if (child == 0) {
        uint64_t state = 0;
        const bool ok = erhai_layout_read(0, fd, owner, &state);
        if (ok != expected || (ok && state != value)) {
            std::fprintf(stderr, "layout %llu: expected readable=%d, got %d\n", (unsigned long long)value, expected, ok);
            _exit(EXIT_FAILURE);
        }
        if (erhai_layout_read(0, fd, getpid(), &state)) {
            std::fputs("wrong layout owner accepted\n", stderr);
            _exit(EXIT_FAILURE);
        }
        _exit(EXIT_SUCCESS);
    }
    int status;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS);
}
}  // namespace layout_test

static void testLayoutPublication() {
    using namespace layout_test;
    char path[] = P_tmpdir "/osk-layout-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && unlink(path) == 0);
    const uint64_t first = kLayoutCount + kLayoutSplit, next = first + kLayoutCount;
    const uint64_t changing = next - kLayoutSplit + kLayoutChanging;
    assert(erhai_layout_write(0, &fd, first));
    query(fd, true, first);
    failRead = true;
    query(fd, false, first);
    failRead = false;
    advanceAfterRead = true;  // Another publication fits between the two reads in the child.
    query(fd, false, first);
    advanceAfterRead = false;

    // Same two windows while sliding out. The old split layout must already be unusable.
    failWrite = true;
    assert(!erhai_layout_write(0, &fd, changing));
    assert(published == first && erhai_osk_keys_visible(first, first, 2));
    query(fd, false, first);
    failWrite = false;
    assert(erhai_layout_write(0, &fd, changing));
    query(fd, false, changing);
    failWrite = true;
    assert(!erhai_layout_write(0, &fd, next));
    assert(published == changing);
    query(fd, false, changing);

    failWrite = false;
    assert(erhai_layout_write(0, &fd, next));
    query(fd, true, next);
    assert(!erhai_osk_keys_visible(first, next, 2));
    assert(!erhai_layout_write(NOTIFY_TOKEN_INVALID, &fd, changing + kLayoutCount));
    query(fd, false, next);
    assert(close(fd) == 0);
}
