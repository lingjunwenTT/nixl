# NIXL for Tenstorrent cards

This branch lets the UCX backend transfer data directly to and from the memory
on a Tenstorrent Blackhole card: an RDMA network card reads and writes the
card's memory, and the data never passes through host memory. It is NIXL 1.5.0
plus a small change to the UCX plugin and a patch to UCX itself. It exchanges
transfers with an unmodified NIXL 1.5.0.

## How card memory is described

The card's driver (tt-kmd 2.10.0 or newer) exports card memory as a dma-buf, a
file descriptor that a network card can register. NIXL identifies memory by an
address, and card memory has none, so the caller also reserves an address range
as large as the dma-buf, with no access rights, to name it. tt-metal does both:
`ttnn.cluster.export_dram_bank_dmabuf(device_id, bank_id)` returns `fd`,
`address` and `size` for one DRAM bank.

Create the UCX backend with the parameter `dmabuf_memory=true`, and register
memory as `DRAM_SEG` (`"DRAM"` in Python) with a note that says where it lies
in the dma-buf:

```python
agent.create_backend("UCX", {"dmabuf_memory": "true"})
note = f"dmabuf_fd={fd},offset={offset}"
descs = agent.get_reg_descs([(address + offset, length, 0, note)], "DRAM")
agent.register_memory(descs)
```

From then on `address + offset` is used like any other registered address, by
this agent and by remote agents. Keep `fd` open and the address range reserved
until the memory is deregistered.

The CPU cannot read or write this memory: touching the address range stops the
process. `dmabuf_memory=true` therefore sets `UCX_TLS=rc`,
`UCX_ZCOPY_THRESH=0` and `UCX_RC_TX_INLINE_RESP=0`, so that UCX only uses RDMA
transports and, for every size, only transfers the network card does by
itself. There is no TCP fallback. Without the parameter, a note with
`dmabuf_fd=` is refused. A `UCX_*` environment variable or the backend's
`engine_config` parameter that changes one of these three settings can bring
the CPU copies back.

## Build

    contrib/tt/build-tt-wheel.sh

This downloads UCX 1.23.0, applies `contrib/tt/ucx-patches`, builds it, builds
NIXL against it, and writes two Python packages to `dist/`:

- `nixl_tt`: NIXL with the patched UCX inside it.
- `nixl`: a small package that makes `import nixl` load `nixl_tt`.

Set `PYTHON` to the Python version to build for, for example `PYTHON=3.12`.
Install both:

    pip install dist/nixl_tt-*.whl dist/nixl-*.whl

The RDMA libraries (`libibverbs` and the network card's provider) are not in
the package; the machine's own are used.

## Run

Pick the network card with UCX's usual variable, for example:

    UCX_NET_DEVICES=bnxt_re0:1

## Test

- Anywhere: the `UcxDmabuf*` tests in the `gtest` binary of a NIXL build tree.
- On two Blackhole cards, from the installed packages and a tt-metal that has
  `export_dram_bank_dmabuf`: `pytest test/python/test_tt_dmabuf.py`. It
  overwrites part of DRAM bank 0 on cards 0 and 1, so nothing else may be
  using them.

## Limits

- A NIXL built against a UCX without the patch refuses a `dmabuf_fd=` note.
- The patch is for UCX 1.23.0. Another UCX version needs it checked again.
- Tested with both agents on one machine. Transfers between two machines have
  not been tried.
- `import nixl` picks `nixl_tt` ahead of other NIXL builds installed in the
  same environment, except when a CUDA build of PyTorch is installed there.
