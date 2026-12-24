// Licensed to the Apache Software Foundation (ASF) under one
// or more contributor license agreements.  See the NOTICE file
// distributed with this work for additional information
// regarding copyright ownership.  The ASF licenses this file
// to you under the Apache License, Version 2.0 (the
// "License"); you may not use this file except in compliance
// with the License.  You may obtain a copy of the License at
//
//   http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing,
// software distributed under the License is distributed on an
// "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
// KIND, either express or implied.  See the License for the
// specific language governing permissions and limitations
// under the License.

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include <gflags/gflags.h>
#include <gtest/gtest.h>

#include "bthread/bthread.h"
#include "butil/fd_guard.h"

namespace {

/** One of bthread_fsync() and bthread_fdatasync(). */
using SyncFn = int (*)(int fd);

/** A sync call to make on a bthread, and its result. */
struct SyncCall {
    SyncFn fn;   ///< The function to call.
    int fd;      ///< Its argument.
    int result;  ///< What it returned.
};

/**
 * @brief Calls a sync function on a bthread.
 * @param fn The function.
 * @param fd Its argument.
 * @return What it returned.
 */
int CallOnBthread(SyncFn fn, int fd) {
    SyncCall call = {fn, fd, 0};
    bthread_t tid;
    EXPECT_EQ(0, bthread_start_background(
                     &tid, nullptr,
                     [](void* arg) -> void* {
                         SyncCall* call = static_cast<SyncCall*>(arg);
                         call->result = call->fn(call->fd);
                         return nullptr;
                     },
                     &call));
    EXPECT_EQ(0, bthread_join(tid, nullptr));
    return call.result;
}

/** The two functions under test. */
const SyncFn kSyncFns[] = {bthread_fsync, bthread_fdatasync};

/** Tests of bthread_fsync() and bthread_fdatasync(). */
class BthreadFsyncTest : public testing::Test {
protected:
    void SetUp() override {
#ifdef IO_URING_ENABLED
        // Only builds with io_uring have this flag. The workers read it when
        // they start, so it is set before the first bthread.
        ASSERT_FALSE(
            GFLAGS_NS::SetCommandLineOption("use_io_uring", "true").empty());
#endif
        char path[] = "bthread_fsync_unittest.XXXXXX";
        _file.reset(mkstemp(path));
        ASSERT_GE(_file, 0);
        ASSERT_EQ(0, unlink(path));
        ASSERT_EQ(5, write(_file, "hello", 5));
    }

    butil::fd_guard _file;  ///< A file with unsynced data.
};

TEST_F(BthreadFsyncTest, outside_a_worker_nothing_is_submitted) {
    for (const SyncFn fn : kSyncFns) {
        ASSERT_EQ(-1, fn(_file));
    }
}

#ifdef IO_URING_ENABLED

TEST_F(BthreadFsyncTest, syncs_a_file) {
    for (const SyncFn fn : kSyncFns) {
        ASSERT_EQ(0, CallOnBthread(fn, _file));
    }
}

TEST_F(BthreadFsyncTest, reports_the_error_of_the_ring) {
    int fds[2];
    ASSERT_EQ(0, pipe(fds));
    butil::fd_guard reader(fds[0]);
    butil::fd_guard writer(fds[1]);
    for (const SyncFn fn : kSyncFns) {
        // A pipe cannot be synced.
        ASSERT_EQ(-EINVAL, CallOnBthread(fn, writer));
    }
}

#else

TEST_F(BthreadFsyncTest, without_io_uring_nothing_is_submitted) {
    for (const SyncFn fn : kSyncFns) {
        ASSERT_EQ(-1, CallOnBthread(fn, _file));
    }
}

#endif  // IO_URING_ENABLED

}  // namespace
