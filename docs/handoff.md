# HANDOFF: PVR-TBDR (640×480 @ 60 Hz FPGA Tile-Based Deferred Renderer)

The document this project started from, kept as it was given on 2026-12-20. Where the project
has since decided otherwise, `plan.md` says so; this file is not edited to follow.

## 1. Mission & Architectural Summary
Build a pure **PowerVR-style Tile-Based Deferred Renderer (PVR-TBDR)** for standard triangles targeting **640×480 @ 60 Hz (RGB565)** on the **Radiona ULX3S (Lattice ECP5-85F)**, with clean horizontal scaling to **DE10-Nano + MiSTer SDRAM** and **Kria KV260**.

* **Core Design Principle:** Asymmetric compute allocation.
  * **Pass 2A (HSR):** Wide **2×2 quad walker (4 px/clk)** using pure integer adders and 4-way banked on-chip BRAM. Eliminates 100% of opaque shading overdraw.
  * **Pass 2B (Deferred Shading):** Narrow **1 px/clk** perspective-correct bilinear TMU + Gouraud/blend pipeline running only on winning visible pixels.
* **Tile Grid:** 32×32 pixel tiles → 20×15 = 300 tiles/frame (1,024 px/tile).
* **Clocking:** **66.5 MHz** GPU core (1:2 ratio with **133 MHz** 16-bit SDR SDRAM controller) → **~1.11M cycles/frame (~3,694 cycles/tile)**.

---

## 2. Reusable Infrastructure (Sibling Voodoo Rasterizer Repo)
A previously built Voodoo-like FPGA rasterizer exists at a sibling directory (e.g., `../voodoo-fpga/`). **Do not rewrite working board bring-up.** Audit and reuse/adapt the following blocks first:

* **SDRAM Controller:** 133 MHz 16-bit SDR SDRAM controller + arbiter (verify burst length / sequential 64-byte row write support).
* **Video Output:** 640×480 @ 60 Hz TMDS/DVI transmitter + double-buffered scanout line buffer + tuned PLLs.
* **Host Submission Channel:** UART/SPI command loader for uploading Parameter Buffer (PB) geometry and textures from host/ESP32.
* **Tooling Environment:** Repo-local transient setup (`uv` for Python/cocotb + pinned `.tools/oss-cad-suite` for `yosys`, `nextpnr-ecp5`, `verilator`, `sby`, `openFPGALoader`). Keep `.venv/bin` ahead of `.tools/oss-cad-suite/bin` in `PATH`.

---

## 3. Pipeline Specification

All stages connect via decoupled `valid/ready` stream interfaces.

### Pass 1: Binner (Tile Accelerator)
* **Host/CPU Offload:** Vertex transform, clipping, screen-space AABB, and edge/gradient setup happen on host/ESP32; written into SDRAM **Parameter Buffer (PB)** (64 B/tri, up to 4,096 tris/frame → 12-bit `tri_id`).
* **Hardware Binning:** Compute overlapping 32×32 tiles via `AABB >> 5`. Append `tri_id` to per-tile lists in SDRAM (either fixed static bins or 32-entry bump-allocated chunks). Maintain two bins per tile: **Opaque** and **Translucent**.

### Pass 2A: Wide Hidden Surface Removal (4 px/clk)
* Clear `BRAM_Z` (`0xFFFF`) and `BRAM_Tag` (`0xFFF`) in 256 cycles (4-wide).
* Stream only `(X, Y, Z)` / edge setup for the tile's Opaque `tri_id` list.
* Step in **2×2 quads** (4-way banked BRAM by `{x[0], y[0]}`). On coverage + Z-pass, update `BRAM_Z` and write `tri_id` into `BRAM_Tag`.
* **Cycle Budget:** ~1,125 cycles/tile at 3× overdraw. Zero DSPs, zero texture fetches.

### Pass 2B: Narrow Deferred Shading + Translucent Pass (1 px/clk)
* **Opaque Shading:** Runs on exactly 1,024 pixels/tile (~1,200 cycles/tile incl. ~15% L1 texture miss stalls).
  * *Strategy to benchmark in C++ oracle:* **Option A** (re-walk visible triangles gated by a per-tile visibility bitmask) vs. **Option B** (linear `BRAM_Tag` scan backed by a 64-entry Attribute Cache).
* **Translucent Pass:** After opaque shading populates `BRAM_Color` and `BRAM_Z`, rasterize the tile's Translucent bin in immediate mode directly against on-chip BRAM (0 external Z/Color traffic).

### Pass 2C: Overlapped Burst Flush
* `BRAM_Color` is double-buffered (2 KiB render + 2 KiB flush).
* While Tile N+1 executes Pass 2A/2B, Tile N bursts 32 rows × 64 bytes sequentially to the SDRAM framebuffer.

---

## 4. Numeric Formats & ULX3S Resource Budgets

### Fixed-Point / DSP Strategy (ECP5-85F)
* **Edge Functions & Linear Interp:** 24–32 bit integer / Q16.16 fixed-point (pure CCU2C carry chains, 1 cycle, 0 DSPs).
* **Perspective Divide (`1/W`) & `U, V` Recovery:** 18-bit fixed-point or FP24 (2 KiB reciprocal LUT + 1 Newton-Raphson step → 1 `MULT18X18D` DSP per multiply).
* **Bilinear TMU & Color Blend:** 9–12 bit fixed-point (packs two 9×9 multiplies per ECP5 DSP).
* **Textures:** 4×4 block-linear (tiled) swizzling, 4-way `{u[0], v[0]}` banked L1 cache (32 B / 16-beat SDRAM burst per miss).

### On-Chip BRAM Budget (208 × 18 Kb EBRs = 416 KiB)
| Block | Logical Size | Physical EBRs | Notes |
| :--- | :--- | :--- | :--- |
| `BRAM_Z` (16-bit) | 2 KiB | 4 EBRs | 4-way `{x[0], y[0]}` banked for 2×2 HSR |
| `BRAM_Tag` (12-bit) | 1.5 KiB | 4 EBRs | 4-way `{x[0], y[0]}` banked |
| `BRAM_Color` (RGB565) | 4 KiB | 2 EBRs | Double-buffered (render + flush) |
| L1 Texture Cache (Data + Tags) | 64 KiB + 8 KiB | 36 EBRs | 4-way `{u[0], v[0]}` banked, 4×4 tiles |
| Triangle Attribute Cache | 4 KiB | 2 EBRs | 64 entries × 64 B |
| `1/W` Reciprocal LUT | 2 KiB | 1 EBR | Newton-Raphson seed |
| HDMI Scanout + Cmd/SDRAM FIFOs | 20 KiB | 10 EBRs | Line buffers + burst FIFOs |
| **Total** | **~105.5 KiB** | **59 / 208 (28%)** | ~298 KiB free |

### Compute & External SDRAM Bandwidth (640×480 @ 60 Hz)
* **Logic / DSP:** ~23K / 84K 4-LUTs (27%), ~18–28 / 156 DSPs (15%).
* **SDRAM Demand (~120–180 MB/s sustained available):**
  * HDMI Scanout (RGB565): **36.9 MB/s**
  * Tile Color Burst Flush (write-only, 1×): **36.9 MB/s**
  * External Z-Buffer Traffic: **0 MB/s**
  * Parameter Buffer + Tile Bins (~4K tris): **~20–25 MB/s**
  * Texture Cache Misses (94–96% hit rate): **~25–35 MB/s**
  * **Total:** **~119–134 MB/s**

---

## 5. Multi-Board Scaling Target
Scale horizontally by instantiating N independent Tile Cores striped by `tile_idx % N`:
* **ULX3S (ECP5-85F):** 1 Core (4-wide HSR + 1-wide Shader @ 66.5 MHz), unified SDR SDRAM → 640×480 @ 60 Hz RGB565.
* **DE10-Nano + MiSTer SDRAM:** 2 Cores @ 100–125 MHz, DDR3 (PB + FB) + MiSTer SDR (dedicated Textures) → 640×480 @ 60 Hz RGBA8888 / trilinear / 2×2 MSAA.
* **Kria KV260 (K26):** 4–8 Cores @ 250 MHz, 4× AXI HP DDR4 + 2.25 MiB UltraRAM (on-chip PB + L2 Texture Cache) → 1080p @ 60 Hz.

---

## 6. Verification & Jumpstart Plan

1. **Phase 0 — Sibling Repo Audit & Repo Scaffold:**
   * Copy/link transient tooling (`scripts/bootstrap.sh`, `pyproject.toml`, `Makefile`) and verified SDRAM + HDMI + UART boilerplate from the sibling Voodoo repo.
2. **Phase 1 — Bit-Exact C++20 Oracle (`sim/ref_model/`):**
   * Build untimed hardware-shaped stages (`ac_int` / `Reg<T>` / `Stream<T>`) for Binner, 2×2 HSR, Deferred Shader, and 4×4 Block-Linear Texture Cache.
   * Measure: peak tris/tile (bin sizing), Option A vs. Option B attribute fetch traffic, and 32 KiB vs. 64 KiB L1 miss bytes/frame.
3. **Phase 2 — RTL Core & Unit Verification (Verilator + SymbiYosys):**
   * Implement Pass 1, Pass 2A, Pass 2B, Pass 2C as separate `valid/ready` SystemVerilog modules.
   * **Verilator:** Bit-exact framebuffer diff against C++20 oracle.
   * **SymbiYosys (`sby`):** Formally verify `valid/ready` skid buffers, tile-bin chunk overflow handling, cache miss FSM, and SDRAM arbiter non-starvation (HDMI priority).
4. **Phase 3 — ULX3S Hardware Bring-Up:**
   * Synthesize (`yosys` + `nextpnr-ecp5`), verify 66.5 MHz / 133 MHz timing closure, and stream test scenes over UART/SPI to live 640×480 HDMI output.
