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

#include "dmabuf.h"

#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

#include "absl/strings/numbers.h"
#include "absl/strings/str_format.h"
#include "absl/strings/str_split.h"
#include "absl/strings/strip.h"

#ifdef HAVE_UCS_TT_DMABUF
extern "C" {
#include <ucs/memory/memtype_cache.h>
}
#endif

namespace nixl::ucx {

std::optional<dmabufNote>
parseDmabufNote(std::string_view note) {
    std::string_view rest = note;
    if (!absl::ConsumePrefix(&rest, "dmabuf_fd=")) {
        return std::nullopt;
    }

    const std::vector<std::string_view> fields = absl::StrSplit(rest, ",offset=");
    dmabufNote result;
    if ((fields.size() == 2) && absl::SimpleAtoi(fields[0], &result.fd) && (result.fd >= 0) &&
        absl::SimpleAtoi(fields[1], &result.offset)) {
        return result;
    }
    throw std::invalid_argument("expected \"dmabuf_fd=<fd>,offset=<bytes>\"");
}

void *
dmabufSet(uintptr_t addr, size_t len, const dmabufNote &note) {
#ifdef HAVE_UCS_TT_DMABUF
    const off_t end = lseek(note.fd, 0, SEEK_END);
    if (end < 0) {
        throw std::invalid_argument(
            absl::StrFormat("dmabuf_fd=%d cannot be used: %s", note.fd, strerror(errno)));
    }

    const size_t size = static_cast<size_t>(end);
    if ((note.offset > size) || (len > size - note.offset)) {
        throw std::invalid_argument(
            absl::StrFormat("offset %zu plus length %zu runs past the end of the dma-buf, "
                            "which has %zu bytes",
                            note.offset,
                            len,
                            size));
    }

    // Byte 0 of the dma-buf. The network card can only register an address
    // range that starts at the same place in a page as its dma-buf offset.
    const uintptr_t base = addr - note.offset;
    if ((note.offset > addr) || (base % sysconf(_SC_PAGESIZE) != 0)) {
        throw std::invalid_argument(
            absl::StrFormat("address 0x%zx minus offset %zu must be a multiple of the page size",
                            addr,
                            note.offset));
    }

    switch (ucs_tt_dmabuf_set(reinterpret_cast<void *>(base), size, note.fd)) {
    case 0:
        return reinterpret_cast<void *>(base);
    case -EEXIST:
        throw std::invalid_argument(absl::StrFormat(
            "the address range of dmabuf_fd=%d is already registered with another dma-buf",
            note.fd));
    default:
        throw std::invalid_argument("UCX has no room for another dma-buf address range");
    }
#else
    throw std::invalid_argument(
        "NIXL was built with a UCX that lacks contrib/tt/ucx-patches/0001-tt-dmabuf.patch");
#endif
}

void
dmabufUnset(void *base) noexcept {
#ifdef HAVE_UCS_TT_DMABUF
    ucs_tt_dmabuf_unset(base);
#endif
}

} // namespace nixl::ucx
