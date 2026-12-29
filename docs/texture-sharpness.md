# Sharper textures: notes for later

The user asked on 2026-12-29 why textures look smooth and not sharper, and put the work off. This is what is known. Measured on the reference model, with the start of
Quake 2's `demo1` and two more views (`sw/host/quake.py`); nothing of it on the board.

## Three causes

| | Cause | Whose | Worth |
| --- | --- | --- | --- |
| 1 | The textures are small: 64 x 64 mostly, 256 x 128 the largest. Near by, a texel covers many pixels and the filter blends between them | the game's | the most of it: at the start 42% of the pixels have the full texture already, and nothing here makes them sharper |
| 2 | **The MIP level is 0.41 too high with trilinear filtering** | ours | below |
| 3 | The level goes by the direction in which the texture is squeezed most, so a floor seen at a low angle is blurred across as well | every card without anisotropic filtering, those of the time too | not measured |

## The MIP level

`indexed.cpp`, `MIP_CONSTANT`, and in the RTL as in the model: the logarithm of the texels a pixel's step crosses, plus 0.5 (less 0.086 for the logarithm's table). The half rounds to the
nearest level. Trilinear filtering blends two levels and has nothing to round, and there the half only makes every texture blurrier. OpenGL adds it for the nearest level only. It is so in every scene, `lagoon`
too, and by its pictures in the sibling as well.

A LOD bias of -7/16 takes it back. The material has the field; `gl.py` has the setting (`GL.lod_bias`, 0 now).

| | pixels with the full texture: now | with -7/16 | texture blocks: now | with -7/16 |
| --- | --- | --- | --- | --- |
| the start | 42% | 56% | 2,596 | 3,479 |
| the most polygons | 10% | 23% | 1,713 | 2,227 |
| glass | 33% | 53% | 2,916 | 3,400 |
| a wall close by | | | 1,219 | 1,196 |

By eye it is a little: the grain of a floor some way off. `sim/cocotb/test_gl.py` has a test that measures the level, with both settings.

## What the game does itself

Its default is `GL_LINEAR_MIPMAP_NEAREST` (`gl_rmain.c`, `gl_texturemode`): bilinear in the nearest level, no blending of two. For that the half in the constant is right, and there is nothing to repair. The demo here is drawn with trilinear filtering, by our
choice. So a third way beside those below: without it, as the game. Sharper, one level's blocks and not two, and a line on floors where the level changes. Not looked at yet.

## What to do, in this order

1. Look at -7/16 on the board, moving: sharper textures can shimmer. And take the drawing time with it.
2. If it stays: where? In the material's bias, by whoever makes the frame (`gl.py`, `gpu.cpp`, the scenes): no new bitstream. Or in `tile_attr`, no half where the material is trilinear: then the bias means what it does in OpenGL,
   and every golden image with trilinear filtering changes.
3. Anisotropic filtering, for floors: several lookups along the longer direction. The lookups are what shading waits for already (`tricks.md`, last list), so it costs time where it is seen. Count it in the model first.
4. Not worth it: larger textures than the game has; a sharper filter for enlarged ones is another look, not a repair.
