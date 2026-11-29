/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Tenstorrent USA, Inc.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <gtest/gtest.h>
#include <stdexcept>
#include <sys/mman.h>
#include <unistd.h>

#include "dmabuf.h"

namespace {

using nixl::ucx::dmabufNote;
using nixl::ucx::dmabufSet;
using nixl::ucx::dmabufUnset;
using nixl::ucx::parseDmabufNote;

TEST(UcxDmabufNote, Parses) {
    const auto note = parseDmabufNote("dmabuf_fd=7,offset=4096");
    ASSERT_TRUE(note);
    EXPECT_EQ(note->fd, 7);
    EXPECT_EQ(note->offset, 4096u);
}

TEST(UcxDmabufNote, IgnoresOtherNotes) {
    EXPECT_FALSE(parseDmabufNote(""));
    EXPECT_FALSE(parseDmabufNote("some other note"));
}

TEST(UcxDmabufNote, RejectsMalformed) {
    for (const auto *note : {"dmabuf_fd=7",
                             "dmabuf_fd=,offset=0",
                             "dmabuf_fd=-1,offset=0",
                             "dmabuf_fd=7,offset=-1",
                             "dmabuf_fd=7,offset=0x10",
                             "dmabuf_fd=7,offset=0,offset=0",
                             "dmabuf_fd=7,size=0"}) {
        EXPECT_THROW((void)parseDmabufNote(note), std::invalid_argument) << note;
    }
}

#ifdef HAVE_UCS_TT_DMABUF

// dmabufSet only asks the fd for its size, so a memory file can stand in for
// a dma-buf, and an address that is never accessed for the one that names it.
class UcxDmabufSet : public ::testing::Test {
protected:
    static constexpr size_t size = 1 << 20;
    static constexpr uintptr_t base = uintptr_t{1} << 40;
    int fd_ = -1;

    void
    SetUp() override {
        fd_ = memfd_create("ucx_dmabuf_test", 0);
        ASSERT_GE(fd_, 0);
        ASSERT_EQ(ftruncate(fd_, size), 0);
    }

    void
    TearDown() override {
        close(fd_);
    }
};

TEST_F(UcxDmabufSet, ReturnsTheAddressOfByteZero) {
    void *const set = dmabufSet(base + 4096, size - 4096, {fd_, 4096});
    EXPECT_EQ(set, reinterpret_cast<void *>(base));
    dmabufUnset(set);
}

TEST_F(UcxDmabufSet, RejectsBadFd) {
    EXPECT_THROW((void)dmabufSet(base, size, {1 << 20, 0}), std::invalid_argument);
}

TEST_F(UcxDmabufSet, RejectsRangePastTheEnd) {
    EXPECT_THROW((void)dmabufSet(base + 4096, size, {fd_, 4096}), std::invalid_argument);
    EXPECT_THROW((void)dmabufSet(base, 1, {fd_, size + 4096}), std::invalid_argument);
}

TEST_F(UcxDmabufSet, RejectsMisalignedAddress) {
    EXPECT_THROW((void)dmabufSet(base + 1, 4096, {fd_, 0}), std::invalid_argument);
}

TEST_F(UcxDmabufSet, RejectsAddressRangeOfAnotherDmabuf) {
    void *const set = dmabufSet(base, size, {fd_, 0});
    const int other_fd = dup(fd_);

    EXPECT_THROW((void)dmabufSet(base, size, {other_fd, 0}), std::invalid_argument);
    // The same dma-buf may back the range any number of times.
    EXPECT_EQ(dmabufSet(base + 4096, 4096, {fd_, 4096}), set);

    dmabufUnset(set);
    dmabufUnset(set);
    void *const other_set = dmabufSet(base, size, {other_fd, 0});
    dmabufUnset(other_set);
    close(other_fd);
}

#else

TEST(UcxDmabufSet, NeedsThePatchedUcx) {
    EXPECT_THROW((void)dmabufSet(4096, 4096, {0, 0}), std::invalid_argument);
}

#endif

} // namespace
