// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <fcntl.h>
#include <unistd.h>
#include "OskPolicy.h"

// notify_set_state can fail while readers still see the last good value. Only a settled publisher holds
// a lock on the empty diagnostic file. fcntl(2) F_SETLK never waits for readers, F_GETLK identifies the owner.
static inline bool erhai_layout_write(int token, int *fd, uint64_t state) {
    if (*fd < 0) return false;
    const bool changing = state % kLayoutCount == kLayoutChanging;
    struct flock lock = {};
    lock.l_whence = SEEK_SET;
    lock.l_type = F_UNLCK;
    if (fcntl(*fd, F_SETLK, &lock) < 0) {
        close(*fd);
        *fd = -1;
        return false;
    }
    if (token == NOTIFY_TOKEN_INVALID || notify_set_state(token, state) != NOTIFY_STATUS_OK) return false;
    lock.l_type = F_WRLCK;
    return changing || fcntl(*fd, F_SETLK, &lock) == 0;
}

static inline bool erhai_layout_read(int token, int fd, pid_t owner, uint64_t *state) {
    if (fd < 0 || token == NOTIFY_TOKEN_INVALID || notify_get_state(token, state) != NOTIFY_STATUS_OK) return false;
    struct flock lock = {};
    lock.l_whence = SEEK_SET;
    lock.l_type = F_RDLCK;
    // Bracket the ownership check in case a new publication acquired the lock after our first read.
    uint64_t confirmed;
    return fcntl(fd, F_GETLK, &lock) == 0 && lock.l_type == F_WRLCK && lock.l_pid == owner &&
           notify_get_state(token, &confirmed) == NOTIFY_STATUS_OK && confirmed == *state;
}
