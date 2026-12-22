# The texture cache's tag comparison: four answers first, one decision later

2026-12-22. After `2026-12-22-two-way-cache.md`: 15 of 16 seeds, the slow path in the cache in half of them, 80.74 MHz the worst. The user: speed it up.

## What was slow

In one clock: eight tags compared (four quarters, two ways), "is every one that is needed there", and what a miss stops, the lookups behind it (`v1`, `v2`) and `lk_hit`,
`lk_miss`. Ten cells, three quarters of the time wire.

## What there is now

Each quarter compares for itself, and its answer goes into a register (`ok3`). `lk_hit` and `lk_miss` are made of the four behind the registers, in the clock in which they
were given before, now from a cell or two and not from a register. **No clock more:** the lookups behind a miss are stopped a stage later, and that is still before
they are answered. The first quarter that misses is also chosen from `ok3`, so the registers for the block wanted are gone and one for the lookup's blocks has come.

2 LUT4 and 20 registers more.

## Checks

- 45 frames the model's images; the 42 there were before the scene `halls`, and `halls` 1 and 28, take the same to the clock.
- The proof (`formal/rast_cache.sby`), all tests, lint pass. In the proof "a miss leaves no lookup behind it" is now "is answered three clocks later unless a miss stops it".
- Deliberate faults: 25 of 25 caught by the proof or the unit test, 7 of them new, in what changed.

## Clock

16 seeds each, worst / middle / best in MHz:

| | meet 83.33 | |
| --- | --- | --- |
| before (0d3fb08) | 15 of 16 | 80.74 / 88.95 / 94.98 |
| now | 16 of 16 | 86.40 / 91.02 / 94.90 |

The worst is now `qd_valid` in the hidden-surface unit (86.4), 3.1 MHz to spare. Placed from exactly the source that is committed. Not on the board.
