# Worklog

One line per completed step, newest last. Add with `scripts/log.sh "..."`.

- 2026-12-20 04:06 — Phase 0: repository started from ../vgafpga (b7e98a7) at the user's word, after docs/handoff.md. Taken: tooling, board files, SDRAM controller and arbiter, video chain, host link, common blocks, their tests and proofs; left: 2D accelerator, rasteriser. rtl/pvr_core.sv = the sibling's core without the drawing units. Scan-out 640x480 one to one with FB_STRIDE 1024 (was 320x240 doubled). Audit (docs/reuse-audit.md): no 133 MHz controller exists, one clock 83.33 MHz kept; no bursts, open row instead; UART carries 78 triangles a 60th of a second. make check: 29 modules linted, 25 tests, 10 proof files pass; make bit 110.1 MHz, 2,526 LUTs, 4 block RAMs; board not touched. docs: plan, lessons, reuse-audit, hist/2026-12-20-bootstrap.md
