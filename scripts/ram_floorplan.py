# A hook for nextpnr (--pre-place): where the block RAMs of the frame's
# memories go, and in which part of the chip some multipliers.
#
# The frame's copy in block RAM (rtl/tile/tile_load.sv) is wide memories of
# 4,096 words: the attributes are 22 block RAMs and 12 more for a second pair of texture coordinates and the alpha, positions 12 and
# triangles 10. Each RAM holds some bits of the word, its output is 6.2 ns
# after the clock, and one register follows it; so that register has to be
# near its RAM. Left alone, the placer put these RAMs where sites were left
# (the attributes in the two lowest rows at the left, the logic that reads
# them 50 tiles away), and one seed of eight met the clock.
#
# The ECP5-85 has four rows of 52 RAM sites, at y = 22, 46, 70 and 82, and its
# multipliers in rows between them. PLAN gives a row the memories that stand
# in it, side by side from the right, each memory's RAMs in the order of their
# bits; KEEP_FREE sites at the right end of the row are left out. Every RAM
# not named is left to the placer.
#
# The texture cache (rtl/shade/rast_cache.sv) is 32 block RAMs of texels and 8 of tags. Left alone they stood in
# three rows, 24 and 48 tiles apart, and the tags anywhere. CACHE gives them the two rows near each other, y = 70 and 82:
# a quarter's texels of the first way in the one, of the second way in the other, at the same columns, and its
# two tag memories beside them. After each quarter a column is left free in both rows, for the small RAMs that the placer places.
# The texture pipe then stands by them, low on the chip, and without more the placer moved other multipliers out of its way, up to
# 70 tiles from their registers (4 of 16 seeds with the two-lookup cache). So KEEP holds two more groups: the span
# multipliers of the shading, and those of the texture pipe's colours (docs/hist/2026-12-22-cache-floorplan.md).
#
# The multipliers of the shading's set-up (rtl/tile/tile_attr.sv) are kept in
# the left half of the two upper rows, y = 10 and 34, where the logic around them stands. Without that one of them could be at
# the other end of the chip, 100 tiles from its registers: 63 to 73 MHz
# (docs/hist/2026-12-22-look-before-shading.md). For a while they had the rows 34 and 58: too far down. Those of Pass 2A's set-up have the
# right part of the same two rows (docs/hist/2026-12-22-two-textures.md).
#
# The RAMs are found by their names in the design. If a memory named here has
# none, the run is stopped: the names have changed, and a placement without
# this is known not to meet the clock.
import os
import re
import sys

KEEP_FREE = 6
PLAN = {
    # Pass 2A's: the depths it tests against, and the depths and tags it hands on.
    0: [r"u_hsr\.g_test\[(\d+)\]\.u_ram\.mem\.0\.(\d+)$",
        r"u_hsr\.g_bank\[(\d+)\]\.u_ram\.mem\.0\.(\d+)$"],
    # What both passes' set-ups read, each through a port of its own, and beside it what only the shading's reads. (With the first two in row 0,
    # where Pass 2A's copies stood when each pass had its own, 3 of 6 seeds failed: docs/hist/2026-12-29-one-copy.md.)
    # Right of them the link's queue, near the bridge that takes its words: left alone it went up to 50 columns away.
    1: [r"u_host\.u_fifo\.mem\.0\.(\d+)$", r"u_load\.u_tri\.mem\.0\.(\d+)$", r"u_load\.u_pos\.mem\.0\.(\d+)$",
        r"u_load\.u_att\.mem\.0\.(\d+)$"],
    # Pass 2A's lists, right of the texture cache. (Left to the placer some went to the other end of the chip when the row's left end was given
    # away: 4 of 16 seeds failed, docs/hist/2026-12-22-two-textures.md.)
    2: [r"u_load\.u_list\.mem\.0\.(\d+)$"],
    # The tile's colours, beside the blending, which always settles there. Left alone one of them went to the upper rows, 50 rows away.
    3: [r"u_blend\.g_half\[(\d+)\]\.u_ram\.mem\.0\.(\d+)$"],
}
FREE = {1: 4, 2: 0, 3: 7}         # another number of sites left free at the right end
# The same from the left. The vertices' second texture coordinates have no room left in row 1: they stand at the free end of the row
# above, which is nearest to the set-up that reads them.
PLAN_LEFT = {
    0: [r"u_load\.u_att2\.mem\.0\.(\d+)$"],
}

# The texture cache's first column, counted from the left, and the columns of a quarter: four of texels, one of tags, one free.
CACHE_AT = int(os.environ.get("CACHE_AT", "14"))
CACHE_PITCH = 6
CACHE_WORDS = r"u_cache\.g_quarter\[(\d+)\]\.g_way\[(\d+)\]\.u_words\.g_block\[(\d+)\]\.(?:g_ram\.)?u_ram\.mem\.0\.0$"
CACHE_TAGS = r"u_cache\.g_quarter\[(\d+)\]\.g_way\[(\d+)\]\.u_tags\.mem\.0\.0$"

# The multipliers whose names match stay within x0, y0 to x1, y1. The sides are moved in to the outermost rows and columns of
# multipliers there: with a side between two rows nextpnr can hang. Its refinement lets a swap push a cell out of its region, then
# looks for a new site around the nearest point of the region, a few tiles each way, for as long as it takes; so at that point there has to be one
# (docs/hist/2026-12-22-two-levels-a-clock.md).
KEEP = [("attr", r"u_shade\.u_attr\.", (0, 0, 60, 36)),
        ("setup", r"u_hsr\.u_setup\.", (44, 0, 112, 36)),
        ("span", r"u_shade\.s_[xy][lh]\[", (0, 0, 72, 60)),
        ("texel", r"u_pipe\.(?:share_36|u_over|u_wait_out|u_wait_weight)", (36, 24, 84, 60))]

rows = {}
for bel in ctx.getBels():
    if ctx.getBelType(bel) == "DP16KD":
        loc = ctx.getBelLocation(bel)
        rows.setdefault(loc.y, []).append((loc.x, bel))
ys = sorted(rows)
for y in ys:
    rows[y] = [bel for _x, bel in sorted(rows[y], reverse=True)]    # from the right

rams = [(name, cell) for name, cell in ctx.cells if cell.type == "DP16KD"]
placed, missing = 0, []
for row, patterns, left in [(*e, False) for e in PLAN.items()] + [(*e, True) for e in PLAN_LEFT.items()]:
    at = 0 if left else FREE.get(row, KEEP_FREE)
    for pattern in patterns:
        found = []
        for name, cell in rams:
            m = re.search(pattern, name)
            if m:
                found.append((tuple(int(g) for g in m.groups()), cell))
        if not found:
            missing.append(pattern)
        for _number, cell in sorted(found, key=lambda e: e[0]):
            cell.setAttr("BEL", rows[ys[row]][-1 - at if left else at])
            at += 1
            placed += 1
if CACHE_AT >= 0:
    for pattern, last in ((CACHE_WORDS, None), (CACHE_TAGS, 4)):
        found = [(m, cell) for name, cell in rams for m in [re.search(pattern, name)] if m]
        if not found:
            missing.append(pattern)
        for m, cell in found:
            column = CACHE_AT + CACHE_PITCH * int(m.group(1)) + (int(m.group(3)) if last is None else last)
            cell.setAttr("BEL", rows[ys[2 + int(m.group(2))]][-1 - column])      # rows are from the right
            placed += 1
kept = 0
mults = [ctx.getBelLocation(bel) for bel in ctx.getBels() if ctx.getBelType(bel) == "MULT18X18D"]
for region, pattern, (x0, y0, x1, y1) in KEEP:
    across = [at.x for at in mults if x0 <= at.x <= x1]
    down = [at.y for at in mults if y0 <= at.y <= y1]
    box = (min(across), min(down), max(across), max(down))
    found = [name for name, cell in ctx.cells if cell.type == "MULT18X18D" and re.search(pattern, name)]
    if not found:
        missing.append(pattern)
    ctx.createRectangularRegion(region, *box)
    for name in found:
        ctx.constrainCellToRegion(name, region)
        kept += 1
print(f"ram_floorplan: {placed} block RAMs given their sites, {kept} multipliers a part of the chip")
if missing:
    print("ram_floorplan: nothing found by name for " + ", ".join(missing), file=sys.stderr)
    sys.stdout.flush()
    sys.stderr.flush()
    os._exit(1)
