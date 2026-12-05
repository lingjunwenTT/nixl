# SPDX-FileCopyrightText: Copyright (c) 2026 Tenstorrent USA, Inc.
# SPDX-License-Identifier: Apache-2.0
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Tenstorrent card memory to card memory over RDMA, through the Python API.

Needs the packages from contrib/tt/build-tt-wheel.sh, a tt-metal with
ttnn._ttnn.operations.experimental.DramBankDmabuf, Blackhole cards 0 and 1,
and an RDMA network card (pick it with UCX_NET_DEVICES). See
contrib/tt/README.md.

The test overwrites a scratch range of DRAM bank 0 on both cards. It checks
what RDMA did by reading the cards through ttnn, a path that does not involve
the network card.
"""

import os

import numpy as np
import pytest

ttnn = pytest.importorskip("ttnn")

from nixl._api import nixl_agent, nixl_agent_config  # noqa: E402
from nixl._bindings import nixlBackendError  # noqa: E402

CARDS = (0, 1)
BANK = 0
OFFSET = 0x10000000  # where the scratch range starts in the bank
LENGTH = 2 << 20
GUARD = 4096  # bytes on each side of the range that a transfer must not change

pytestmark = pytest.mark.skipif(
    not all(os.path.exists(f"/dev/tenstorrent/{card}") for card in CARDS),
    reason=f"needs Tenstorrent cards {CARDS}",
)


class Card:
    """DRAM bank 0 of one card: its dma-buf, an agent that registered the
    scratch range, and access through ttnn to check transfers."""

    def __init__(self, device_id):
        self.device_id = device_id
        entry = ttnn.cluster.get_dram_bank_table(device_id)[BANK]
        self.core = (entry["noc_x"], entry["noc_y"])
        self.bank = ttnn._ttnn.operations.experimental.DramBankDmabuf(device_id, BANK)

        self.agent = nixl_agent(f"card{device_id}", nixl_agent_config(backends=[]))
        self.agent.create_backend("UCX", {"dmabuf_memory": "true"})
        self.registered = self.agent.register_memory(
            [self.desc(OFFSET, LENGTH)], "VRAM"
        )

    def desc(self, offset, length):
        """A registration descriptor for [offset, offset + length) of the bank."""
        note = f"dmabuf_fd={self.bank.fd},offset={offset}"
        return (self.bank.address + offset, length, 0, note)

    def write(self, offset, data):
        # The strict-ordering write: the host CPU does not hold these bytes back in a buffer.
        ttnn.cluster.write_to_core_immediate(
            self.device_id, *self.core, offset, data.tobytes()
        )

    def read(self, offset, length):
        data = ttnn.cluster.read_from_core(self.device_id, *self.core, offset, length)
        return np.frombuffer(data, dtype=np.uint8)

    def close(self):
        self.agent.deregister_memory(self.registered)
        self.bank.close()


@pytest.fixture(scope="module")
def cards():
    devices = ttnn.CreateDevices(list(CARDS))
    try:
        a, b = (Card(device_id) for device_id in CARDS)
        a.agent.add_remote_agent(b.agent.get_agent_metadata())
        b.agent.add_remote_agent(a.agent.get_agent_metadata())
        yield a, b
        a.close()
        b.close()
    finally:
        ttnn.CloseDevices(devices)


def transfer(local, operation, remote, offset=OFFSET, length=LENGTH):
    """Run one transfer on local's agent between the same range of both cards."""
    agent = local.agent
    local_descs = agent.get_xfer_descs([local.desc(offset, length)[:3]], "VRAM")
    remote_descs = agent.get_xfer_descs([remote.desc(offset, length)[:3]], "VRAM")
    handle = agent.initialize_xfer(
        operation, local_descs, remote_descs, remote.agent.name
    )

    state = agent.transfer(handle)
    while state == "PROC":
        state = agent.check_xfer_state(handle)
    agent.release_xfer_handle(handle)
    assert state == "DONE"


@pytest.mark.parametrize("operation", ["WRITE", "READ"])
def test_card_to_card(cards, operation):
    """The bytes arrive, and the bytes next to them stay as they were."""
    source, target = cards
    pattern = np.random.default_rng(0).integers(0, 256, LENGTH, dtype=np.uint8)
    before = np.full(GUARD + LENGTH + GUARD, 0x5A, dtype=np.uint8)
    source.write(OFFSET, pattern)
    target.write(OFFSET - GUARD, before)

    if operation == "WRITE":
        transfer(source, "WRITE", target)
    else:
        transfer(target, "READ", source)

    after = target.read(OFFSET - GUARD, len(before))
    assert np.array_equal(after[GUARD:-GUARD], pattern)
    assert np.array_equal(after[:GUARD], before[:GUARD])
    assert np.array_equal(after[-GUARD:], before[-GUARD:])


def test_no_stale_data(cards):
    """10,000 times: new bytes on one card are the bytes read on the other.

    64 bytes each time, a size UCX would copy with the CPU if it were allowed
    to, which would stop the process.
    """
    source, target = cards
    for i in range(10_000):
        pattern = np.full(8, i, dtype=np.uint64).view(np.uint8)
        source.write(OFFSET, pattern)
        transfer(target, "READ", source, length=64)
        assert np.array_equal(target.read(OFFSET, 64), pattern), f"round {i}"


def test_registration_errors(cards):
    card, other = cards
    fd, address, size = card.bank.fd, card.bank.address, card.bank.size
    bad_descs = {
        "malformed note": (address, 4096, 0, f"dmabuf_fd={fd}"),
        "bad fd": (address, 4096, 0, "dmabuf_fd=1000000,offset=0"),
        "past the end of the dma-buf": card.desc(size - 4096, 8192),
        "misaligned address": (address + 1, 4096, 0, f"dmabuf_fd={fd},offset=0"),
        "address range of another dma-buf": (
            address,
            4096,
            0,
            f"dmabuf_fd={other.bank.fd},offset=0",
        ),
    }
    for what, desc in bad_descs.items():
        with pytest.raises(nixlBackendError):
            card.agent.register_memory([desc], "VRAM")
            pytest.fail(f"NIXL registered a descriptor with: {what}")

    # Card memory registered as host memory
    with pytest.raises(nixlBackendError):
        card.agent.register_memory([card.desc(OFFSET, LENGTH)], "DRAM")

    # A backend that was not created with dmabuf_memory=true
    plain = nixl_agent("plain", nixl_agent_config(backends=["UCX"]))
    with pytest.raises(nixlBackendError):
        plain.register_memory([card.desc(OFFSET, LENGTH)], "VRAM")
