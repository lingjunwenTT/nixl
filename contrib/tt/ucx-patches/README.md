# UCX patches for Tenstorrent card memory

Apply to the UCX 1.23.0 release (`patch -p1` in the UCX source folder) before
building UCX. `contrib/tt/build-tt-wheel.sh` does this.

## 0001-tt-dmabuf.patch

An RDMA network card registers host memory by its address. Memory on a
Tenstorrent card has no host address; the network card registers it through a
dma-buf, a file descriptor from the card's driver that stands for the memory.
UCX registers memory by address and has no public way for a program to supply
a dma-buf for an address range, so this patch adds one:

- `ucs_tt_dmabuf_set(va, length, fd)` tells UCX that an address range is backed
  by a dma-buf, and `ucs_tt_dmabuf_unset(va)` removes it. Setting the same
  range again adds a reference. A range that overlaps one set with another
  dma-buf is refused.
- UCX's InfiniBand registration looks the range up and, if found, uses
  `ibv_reg_dmabuf_mr` instead of `ibv_reg_mr`.

The table holds 1024 ranges. A Blackhole card needs 8, one per DRAM bank.
