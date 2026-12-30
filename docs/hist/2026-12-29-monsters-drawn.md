# Monsters, things and the gun in the Quake demo (2026-12-29)

The level had nobody in it. Now what stands there at the level's start is drawn, and a crosshair, or the gun in the player's hand. On the PC only: no change in the frame's format or the gateware. On the board since the same day.

    python sw/host/quake.py PAK                                        # fly: medium, as the game's default
    python sw/host/quake.py PAK --skill hard                           # more monsters
    python sw/host/quake.py PAK --gun                                  # the gun, and no crosshair
    python sw/host/quake.py PAK --empty                                # as before: nobody, no gun, no crosshair
    python sw/host/quake.py PAK --model --skill hard --map demo3 --at 1984 912 -442 --yaw 177 --pitch -4 --out build/view.png

## In short: how often is a frame too large?

This was the question behind it: are 4,096 vertices enough, or is 6,144 worth a new bitstream? Where a frame is too large, the farthest models are left out, and that is counted.

| | frames | with models left out | the most vertices that one would have needed |
| --- | --- | --- | --- |
| random views, medium | 22,872 | 1 | 4,158 |
| random views, hard | 22,358 | 2 | 4,171 |
| walks, medium | 22,384 | 2 | 4,327 |
| walks, hard | 22,210 | 3 | 4,532 |

**In 8 of 89,824 frames, all in `demo1`; at most 0.04% of any row of one level.** So for a level where everybody stands still, 4,096 vertices are enough, and a new bitstream is not worth it. Places that were looked for on purpose are worse: at 94 524 -102 in `demo1`, on hard, 5 of 9 models are left out.
A fight is another matter: 2 to 5% of the views, by the estimate in `2026-12-29-monsters-counted.md`. That question comes back when monsters move and shoot.

This is with the gun. **Without it, with the crosshair that is there by default now, it is half of that**: in `demo1`, the only level where it happens, 4 of 38,786 frames and not 8 of 34,824 (the same kinds of view, counted again).

*Counted*, on the PC. Random views: from where things stand, any direction, up to 15 degrees up or down. Walks: from such places at that height, forward with turns, 320 units a second, a frame every 0.12 s. They are made by a rule, not played, and it is three levels.

**The most geometry in a frame**, from 19 places that were found by going uphill, and 40 views about each; on hard, with the crosshair:

| | vertices | triangles | kB |
| --- | --- | --- | --- |
| the most that a view needs: `demo1`, flying at 124 550 0 | 5,026 | 4,069 | |
| what is drawn of it: 10 models left out | 4,059 | 3,167 | 133.5 |
| the most in `demo2` and `demo3` | 4,287 and 4,314 | 3,274 and 3,352 | |
| the most that was drawn: `demo3` | 4,096 | 3,624 | 138.9 |
| limit | 4,096 | 4,095 | |

So at such places models are left out in all three levels, 2 to 10 of them.

## What there is

- `sw/host/md2.py` reads the game's models: points in each pose, triangles, places in the skin.
- `sw/host/things.py`: what stands where, which of it to draw, and its triangles. By the rules of the game's published source, and by the time alone, so the same time is the same picture on the board and on the model.
- `gl.py` has `glDepthRange`: the gun gets the front three tenths of the depths, as in the game, and does not go into walls. It takes no material.
- `quake.py` draws it, leaves the farthest out if it must, and says how often: in the window, after a flight, in `--bench` and `--survey`.

| | How |
| --- | --- |
| Who is there | by the skill's flags. What waits for a trigger is not there, nor are the three ships of `demo1` (named as not known) |
| Where | fallen to the floor, or onto a part that can move or break if one is below |
| Poses | those of standing, ten a second, blended between two; each monster begins at another one. No fidgets by chance: that is the game's logic |
| Weapons, armor, keys | turn by 100 degrees a second |
| Light | that of the floor straight below, so it flickers with it; brighter on the side to the light, 0.7 to 2 times; things glow; the gun has a least light |
| The crosshair | two bars of 12 x 2 pixels in front of all: 8 vertices, 4 triangles. Instead of the gun, at the user's wish (2026-12-29) |
| The gun, `--gun` | the blaster, at rest: 145 vertices, 140 triangles, 5.2 kB and 0.6 ms of the PC in every frame |

**One thing is not as in the game.** The direction of a surface is worked out from its triangles: the game has it in the file, as a number in a table of 162 that is a part of its source under the GPL, and this repository is under MIT. The brightness is so 0.04 to 0.07 off on average, and 0.11 to 0.24 at 95%, of 0.7 to 2.

## Which are drawn

The game sends what the level's table lets through. More than half of that is behind walls. So 48 lines go from the eye to each model that is in view, and one that no line reaches is left out. Three things were wrong at first, each found by comparing pictures with and without the lines:

- **Very close to a corner, whole monsters were missing**, up to 13,734 pixels. The near plane cuts the wall's front away there, and rock has no inside that would be drawn: the picture shows what is behind. So the lines begin at the near plane, and if that is in rock, only rock that is entered *after* that counts.
- **Boxes were missing where only the middle of a side showed.** All lines went to the points that are farthest out, and a box has eight. More lines, 96, found nothing more. Now they go to points spread over the surface.
- 24 lines still missed a few pixels in one of 190 views. With 48, five of those nine views were whole.

What is left: in 1,024 new views and steps of walks, two differ, by 2 pixels each. Three of the places from before still lose 1, 5 and 10 pixels; 72 lines would cure one of them. (One more known place differs by 169, and there it is right to leave the soldier out: he shows through 190 units of rock, behind a wall that the level's table says cannot be seen.)

## What it takes

*Counted*, on the PC, in random views as above, on hard; nothing sent to a board:

| ms a frame on the PC | in the middle | 95% |
| --- | --- | --- |
| the level alone | 2.5 to 2.6 | 3.7 to 4.5 |
| with models and gun | 4.5 to 4.9 | 7.8 to 9.2 |
| with models and no gun | 0.6 less | |
| of that, choosing them | 1.2 to 1.3 | 2.6 to 3.7 |

In a frame there is one model in the middle, and 6 at 95%.

## On the board

The same day, with the bitstream as it was.

- **`--compare`: the model's picture, every pixel**, at six places and moments on all three levels, on medium and hard, two of them with the gun, one overlapped. No byte lost.
- **`--bench 50`**, 300 frames each, on hard; `demo1` three times in turn, `demo3` once:

| | frames a second, one at a time | one refresh after the one before | overlapped |
| --- | --- | --- | --- |
| `demo1`, `--empty` | 53.0, 54.3, 53.9 | 89 to 93% | 59.7 |
| `demo1`, monsters and crosshair | 48.8, 48.8, 48.9 | 84 to 85% | 59.4 to 59.7 |
| `demo1`, monsters and `--gun` | 48.7, 49.3, 50.3 | 86 to 90% | 59.3 to 59.7 |
| `demo3`, `--empty` | 54.0 | 92% | 59.5 |
| `demo3`, monsters and crosshair | 52.8 | 94% | 59.4 |

**Overlapped, monsters cost no frames; one at a time about 5 a second in `demo1` and 1 in `demo3`.** The board draws 9.7 ms at 95% and not 8.5, 10.3 at most. The PC takes 1.5 ms more to choose what to draw, in the middle, and 2.5 to 3.5 more at 95%.
From keys to screen, one at a time, it is 27 ms in the middle in `demo1` and not 16: more frames come too late for the next refresh. Overlapped 49 as before.

**The crosshair gives no more frames than the gun**: the difference is no larger than that from run to run. What it saves is vertices.
No model was left out in these 6,600 frames (a third of them had none to leave out).

## How it was checked

- **Against the count**: at its four fullest places the numbers are within 3%. Each difference is explained: in the same pose 279 of 336 things have exactly as many triangles, and the other 57 lie about, where the count had given them a direction by chance. They stand where the count had them, but for a key on a door, which is right.
- **The light** of all 336 things, against the file read anew: the sample that the game takes, within 2 of 255 (faces are joined where their light agrees within 4). At first it was blended between the four samples about the place; one is less code, takes as long, and is what the game does.
- **The whole program** with real levels, through the bytes of the FT232H to a stand-in board that has the model for a renderer: every pixel, at four places on three levels.
- **`--empty` is what was there before**: the same picture and the same counts as the last commit's, at three places and moments.
- `sim/cocotb/test_things.py`, 30 tests, with models that are boxes made there; more in `test_gl.py` and `test_liveboard.py`. 78 planted faults: 66 were found at once, one ended in an endless loop, one only makes it slower. For the other ten there are checks now, and all are found. One test found a fault that was not planted: the crosshair was the nearest vertex at first, all texture coordinates are scaled by that one, and a few pixels of the monster changed. It is far away now, but for its depth.
- Pictures on the model: monsters stand on the floor with the right skins, the gun is at the lower right. They are of the game's data and are not kept here.
