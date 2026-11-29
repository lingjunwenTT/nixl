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

#ifndef NIXL_SRC_PLUGINS_UCX_DMABUF_H
#define NIXL_SRC_PLUGINS_UCX_DMABUF_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace nixl::ucx {

/**
 * Where registered memory lies in the dma-buf that backs it. The caller gives
 * it in the descriptor's metaInfo field as "dmabuf_fd=<fd>,offset=<bytes>":
 * the descriptor's first byte is byte <offset> of the dma-buf <fd>.
 */
struct dmabufLocation {
    int fd;
    size_t offset;
};

/**
 * @return std::nullopt if metaInfo does not start with "dmabuf_fd=".
 * @throws std::invalid_argument if it does and contains an invalid fd or offset.
 */
[[nodiscard]] std::optional<dmabufLocation>
parseDmabufFdAndOffset(std::string_view metaInfo);

/**
 * Tells UCX that the address range of the whole dma-buf is backed by it, so
 * that UCX registers [addr, addr + len) through the dma-buf. The whole dma-buf
 * and not only [addr, addr + len), because UCX registers a wider, page aligned
 * range and merges ranges that share a page.
 *
 * @return The address of byte 0 of the dma-buf, to pass to releaseDmabufRange.
 * @throws std::invalid_argument if [addr, addr + len) is not inside the
 *         dma-buf, the address is misaligned, or the address range already
 *         belongs to another dma-buf.
 */
[[nodiscard]] void *
setDmabufRange(uintptr_t addr, size_t len, const dmabufLocation &location);

/** Drops one registration's reference. UCX forgets the range after the last release. */
void
releaseDmabufRange(void *base) noexcept;

} // namespace nixl::ucx

#endif
