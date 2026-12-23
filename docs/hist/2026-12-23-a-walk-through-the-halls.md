# A walk through the halls (2026-12-23)

The scene `halls` as a walk: a loop of 38.2 s through the level, seen by somebody who walks. The scene is `stroll`
(`sim/ref_model/stroll.cpp`), its seed is the frame in 60ths of a second, and it is played as `demo` is: `pvr_ref frames`
writes the frames, `hostlink.py play` puts them into the board's memory once and draws from there.

**The camera.** The body and the head are two things.

- The body goes for a place some way ahead on its path, which makes curves of the corners; it is slower in bends.
- The head is a spring without overshoot. It looks further ahead than the feet go, glances into openings at the side, and
  once a round the walker stops in the hall and looks around.
- The steps move the eyes by about 1.5 units up and down (of a height of 72), once a step, and to the side once in two
  steps, with a little pitch, yaw and roll. Standing, breath and a slow drift take their place.
- Now and then something else (the user's wish): twice a round it runs, at 235 units a second where it walks at 65 to 95, and
  three times it jumps, once out of the run. A jump is a crouch of 0.16 s, a throw under gravity in which the steps stop and
  the direction can hardly change, and knees that take the speed on landing: the eyes go from 72 up to 99 and down to 65.

**The frames.** `halls` has surfaces for every cell. For the walk they are joined into rectangles and runs (`build_joined`):
94 triangles and 3,982 words a frame, so 2,292 frames take 9.1 of the 15.2 million words there are. The price is
single pixels where nothing is drawn, where a long edge meets the ends of short ones: about one
in two frames on average. The background is a grey of the level, not black, to hide them.

**What went wrong.** The first two attempts ended with the machine out of memory. The walker got stuck at a pillar, because it
turned for the next place before it was past; the loop that makes the film waited for the end of the round and kept every
frame; and a check ran that 16 times at once. Now it goes between the pillars, and three minutes without a
round are an error. A glance to the left went to the wrong side as well: `side * (38 + dice % 14)` with `dice` unsigned.

**Also.** `pvr_ref frames` draws several frames at once: the whole walk in 33 s, 8.5 minutes of processor time. The
files are the same byte for byte (`demo`, 40 frames; `stroll`, 30). `play --forward` leaves out the way back.
The 23 frames of `halls` that were kept from before are the same too.

**Not a test.** The scene is a demo (`demo_only` in the list of scenes): `make ref` and `pvr_ref run all` leave it out, and it
is drawn when it is asked for by name. On the board it is not part of the regular runs either (the user's decision):
it is played to measure what it stands for, a level with light maps seen by a moving camera, frame after frame.

**On the board** (83.33 MHz, the bitstream that was loaded): three rounds, 6,876 frames at 59.5 a second, the display's own
rate; 8.6 ms a frame on average, 11.3 the longest; no frame with a wrong count of quads, the first and the last the model's
image at every pixel. Loading takes 62 s.
