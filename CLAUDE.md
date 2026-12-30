# NovaMesa — notes for Claude

Software OpenGL for Amiga 68k RTG, based on Mesa 4.1 with a thin Picasso96
driver. Practical target is PiStorm 4 (Emu68), which runs on one Pi core, so
per-pixel cost in the software rasteriser is what limits frame rate.

The owner cross-compiles with gcc 13 from Eclipse CDT (there is no Makefile in
the repo) using:

    -O2 -m68060 -mhard-float -noixemul -fno-strict-aliasing
    -fno-optimize-sibling-calls -fmessage-length=0 -trigraphs -Wno-trigraphs

and `-noixemul -m68060 -mhard-float` for the linker.

## Building for the FPU

**NovaMesa needs the FPU since its eleventh round** (the owner's decision, 30
December 2026: hardware float only from now on). The Amiga gcc, unlike other
m68k gccs and unlike gcc 3.4, does not use it for `-m68060` alone; `mmath.h`
stops such a build with an `#error`.

**Everything in one program has to be the same kind**, the static libraries and
the compiler's maths library included. A software float function returns its
result in d0, an FPU one in fp0. Mixed, it links without a word and functions
return garbage: with `-mhard-float` on the compiler only, 28 of 29 maths
functions were wrong under vamos. (On a real Amiga some come out right by luck,
because `mathieeedoub*.library` happens to leave the result in fp0.) In Eclipse
the two sets of flags are on two pages, "Cross GCC Compiler" and "Cross GCC
Linker", both under "Miscellaneous".

- `test/floatcheck/floatcheck.sh` builds a small program each way, says which
  maths library the linker really took and whether it fits, and the two programs
  say `ok` or `WRONG` per function on the Amiga. Do not go by gcc's
  `-print-file-name=libm.a`, it names another library than the linker uses.
- `test/floatcheck/libcheck.sh [folder]` lists which libraries are software
  float. The owner's, 27 December 2026: SDL2 with its Mixer and Image,
  SDL_mixer 1.2, SDL-RTG and libpng were; libvorbis, vorbisfile and vorbisenc
  were FPU builds already; libogg, libz, libfreetype and SDL_image 1.2 have no
  float maths.
- The owner has two machines. The toolchain of the laptop (GNU nm 2.39) is not
  the one these sessions use (the DOSBox release, nm 2.46), but
  `floatcheck.sh` found both links right on it. The main build PC, where the
  releases are made, has not been checked.
- Inline assembler that calls out has to list `fp0` and `fp1` as clobbered; gcc
  keeps values there. AmiQuake's and AmiQuake2's do.
- The FPU maths library uses `fsin`, `fetox`, `flogn` and the like. The 68060
  traps on those (68060.library emulates them); Emu68 has them.
- `src/amiga/softfloat.c` is not used here any more; in an FPU build it is an
  empty object. It is kept for the owner's other programs, see "softfloat.c"
  near the end.

## Ground rules

- **Performance work must be general.** Fast paths are chosen from OpenGL state
  only, never from knowledge of a particular application. Anything a fast path
  does not fully handle must fall through to the original Mesa code.
- **Fixed point in the pixel loops, floats around them.** A pixel needs
  integers in the end, and the 68k FPU has no SIMD. Set-up is cheaper in floats,
  but count what it takes: on the Pi's Cortex-A72 a float add or multiply has
  about 4 cycles of latency, a divide up to 18, getting from an integer register
  to a float one or back about 8. The model charges all of them, divides apart,
  like a `move`; its second figure, "with a dear FPU", goes to the other extreme.
  A change should win in both (eleventh round).
- **C first, assembler only on evidence.** On Emu68 the 68k code is translated
  to ARM, and the 68k FPU has no SIMD, so hand-written 68k assembly rarely
  beats gcc -O2. Only consider it for one specific loop that a profile shows is
  hot *and* whose gcc output is clearly poor. Look first for branches Emu68
  guesses wrong: each costs about as much as 40 instructions, and they are
  usually fixable in C (sixth round, `test/emu68model/`).
- Changes are marked with a `NOVA:` comment explaining why, matching the
  existing convention.
- Line endings are mixed. `src/amiga/amiga_mesa_display.c` is CRLF, most of
  Mesa is LF. Preserve whatever the file already uses.
- The code base predates strict aliasing. Build with `-fno-strict-aliasing`;
  new code should pun through unions (`fi_type`) anyway.

## Layout

- `src/amiga/` — the driver. `amiga_mesa.c` creates the context;
  `amiga_mesa_display.c` holds the span read/write functions, clear and swap.
  The back buffer is ARGB32 in fast RAM, flipped via a row-pointer table, and
  copied to the window with `p96WritePixelArray`.
- `src/swrast/` — the rasteriser. `s_triangle.c` holds the triangle functions
  and `_swrast_choose_triangle`; `s_tritemp.h` is the scan-conversion template
  they are all built from; `s_span.c` is the generic per-span pipeline;
  `s_texture.c` the generic samplers and texture env; `s_blend.c` blending.
  `_swrast_setup_triangle()` in `s_triangle.c` works out the shape and the depth
  of every triangle, for all triangle functions (eleventh round).
- `src/tnl/`, `src/math/`, `src/array_cache/`, `src/swrast_setup/` — vertex
  pipeline: immediate mode, transform, clip, and building rasteriser vertices.
- `src/mmath.h` — conversions, and the macros for branches and loops that Emu68
  would guess wrong (`NOVA_LIKELY`, `NOVA_LOOP_BACK`, `NOVA_LOOP_TO`).
- `test/hostbench/` — host/qemu benchmark, see below. `setup.sh` installs what
  the tests need, `amiga.sh` runs the benchmark with the owner's compiler,
  `depth.c` checks that all triangle functions give the same depths.
- `test/emu68model/` — Musashi with a model of Emu68's JIT: runs the m68k
  builds of the benchmarks and of FitzQuake and counts instructions and
  wrongly guessed branches, per function and per source line. See its
  `README.md` and the sixth round below.
- `test/hostbench/exact/` — scores pictures against exact texel positions.
- `test/floatcheck/` — for the owner: is a build, or a library, software float
  or FPU, and does it all fit together?

## How rendering paths are chosen

`_swrast_choose_triangle` (end of `s_triangle.c`) picks one triangle function
whenever relevant state changes. Roughly, fastest to slowest:

| Function | Selected when | Inner loop |
|---|---|---|
| `simple_textured_triangle`, `simple_z_textured_triangle` | one RGB texture, NEAREST, REPLACE/DECAL, `GL_FASTEST`, depth func LESS, nothing else enabled | integer, writes directly |
| `affine_textured_triangle` | one RGB/RGBA texture, min filter == mag filter, `GL_FASTEST` | integer, no perspective correction |
| `persp_textured_triangle` | as above with `GL_NICEST`, or filter is `*_MIPMAP_NEAREST` | integer, perspective divide every 16 pixels |
| `dualtex_world_triangle` (NOVA) | the plainest case of the next row, see the eighth round | integer, one divide every 16 pixels for both units, straight into the back buffer |
| `dualtex_triangle` (NOVA) | exactly units 0 and 1, q = 1, see below | integer, divide every 16 pixels; a magnified bilinear unit 1 is stepped, not filtered per pixel |
| `general_textured_triangle`, `multitextured_triangle` | everything else | float per pixel, texels via function pointers |

Conditions shared by the single-texture fast paths: unit 0 only, 2D,
`GL_REPEAT` both ways, no border, `MESA_FORMAT_RGB` or `RGBA`, env mode not
`GL_COMBINE`, single colour (no separate specular).

`dualtex_triangle` needs either of these, with both textures `GL_REPEAT`, no
border, filter NEAREST, LINEAR or the matching `*_MIPMAP_NEAREST`, default LOD
bias and clamps:

- texture times lightmap: unit 0 `GL_REPLACE` with an RGB or RGBA texture;
  unit 1 an RGB texture with `GL_MODULATE`, or `GL_COMBINE` set to
  MODULATE(PREVIOUS, TEXTURE) with RGB scale 1, 2 or 4;
- decal: unit 1 an RGBA texture with `GL_DECAL`; unit 0 `GL_REPLACE`,
  `GL_MODULATE`, or `GL_COMBINE` set to TEXTURE * PRIMARY_COLOR with RGB scale
  1, 2 or 4.

Things that push an application onto the slow general path:

- trilinear filtering (`*_MIPMAP_LINEAR`), or min and mag filters that disagree
- `GL_COMBINE` on a single unit other than modulate with an RGB scale (fifth
  round), three or more units, ADD/BLEND on unit 1, DECAL on unit 1 with an
  RGB texture
- wrap modes other than `GL_REPEAT`, texture borders, non-RGB/RGBA formats
- blend functions other than the special-cased ones in
  `_swrast_choose_blend_func` (the rest use float `blend_general`)

To see which function a given state selects, build the benchmark with
`-DDEBUG`; `_mesa_triFuncName` holds the name.

## What has been optimised so far

On branch `claude/fitzquake-68k-perf-review-w00266`:

1. `mmath.h` — `USE_IEEE` enabled for m68k. Before, `LOG2()` was a libm
   `log()` per mipmapped pixel, `IFLOOR`/`ICEIL` were round+compare+branch, and
   `IS_INF_OR_NAN` was a `finite()` call per triangle. `LOG2` now puns through
   a union.
2. Driver — RGBA<->ARGB32 span conversion is one 32-bit load, rotate, store
   (gcc emitted 14 instructions per pixel for the byte-wise form). No software
   alpha plane: the ARGB back buffer already carries alpha.
3. `dualtex_triangle` — the integer two-unit path described above.
4. `fast_persp_span` — 16-pixel subdivision reusing the affine inner loop
   (`affine_fill`), plus `*_MIPMAP_NEAREST` with the level chosen per sub-span.
5. `span_zreject_ok` / `span_hidden` — affine, perspective and dualtex spans
   that fail the depth test everywhere are dropped before texturing. Only for
   the 16-bit software depth buffer, LESS/LEQUAL, no stencil, no clip bit.
6. `blend_modulate2x` — integer blend for `(GL_DST_COLOR, GL_SRC_COLOR)`.
7. Generic span — texcoords interpolated after the depth test when alpha test
   is off; `compute_lambda` uses two divides instead of four.
8. `MAX_TEXTURE_UNITS` reduced from 8 to 4.

Measured with the benchmark, default lightmapped state: 17.7 ms -> about 5 ms
per frame native x86-64 at 640x480; 356 ms -> about 34 ms as m68k code under
qemu at 320x240. qemu emulates the FPU in software and so overstates float
cost; Emu68 should land between those two ratios. The owner measured
FitzQuake `timedemo` in FS-UAE going from about 10 to 26.3 FPS with this
round; nothing has been measured on a real PiStorm yet.

Known visual differences from stock: the subdivided perspective paths place
texels within a quarter of a pixel of the exact position (sixth round; it was
up to several pixels on surfaces seen close up at a glancing angle) and can
pick another mip level at sub-span boundaries; bilinear in the dualtex path
uses 8-bit weights; the new blend differs by at most 2/255.

Only `GL_REPLACE` on unit 0 has been exercised by the benchmark. Other env
modes run through the original affine inner loop, unchanged but unrendered in
testing.

## Benchmark and verification

`test/hostbench/` builds the whole library against a stub Picasso96 header and
renders a corridor of lightmapped quads under several state combinations
(filter mode x perspective hint x multitexture / two-pass / texture-only).

    cd test/hostbench
    ./build.sh                                              # native
    CFLAGS=-DDEBUG TAG=debug ./build.sh                     # prints triangle function names
    CC="m68k-linux-gnu-gcc -m68040" LDFLAGS=-static TAG=m68k ./build.sh
    out/bench 640 480 30                                    # fill-rate bound corridor
    out/geom 640 480 30                                     # geometry-bound workloads
    out/lines; out/depth                                    # tests, see their first lines
    ./btest.sh out/bench_a out/bench_b                      # 1152 states, same pixels?
    ./amiga.sh                                              # the owner's compiler, under vamos
    qemu-m68k-static out/bench_m68k 320 240 2 /tmp/shot     # also dumps PPMs
    python3 cmp.py before.ppm after.ppm                     # % differing pixels

On Ubuntu the cross tools are `gcc-m68k-linux-gnu` and `qemu-user-static`.

Use it this way:

- `build.sh` deletes each object before compiling it, so a source file that
  fails to compile fails the link. (It used to link the previous object and
  report success.)
- In a fresh container run `setup.sh` first: cross compiler, qemu, vamos, the
  Emu68 model, the shareware data for FitzQuake and the Amiga toolchain (that
  one needs NovaCoderX/DOSBox attached to the session).
- PC, m68k-linux and Amiga builds draw the same pixels (`amiga.sh` compares the
  three): test builds on a PC round halves to even, as the 68k does.
- Not everything can be byte-identical any more; `cmpdir.py <dir> <dir>` says how
  much two sets of images differ and whether there are gaps between triangles.
- The m68k build is big-endian and is the check that pixel packing and
  float-bit tricks are correct. Dump PPMs before and after a change and diff
  them. Behaviour-neutral changes should be byte-identical.
- Native timings understate, and qemu timings overstate, the cost of float
  code. Trust the direction, not the ratio. Pin to one core (`taskset`) and
  repeat; run-to-run noise under qemu is around 10-15%.
- `valgrind --tool=callgrind` on a `-g` native build gives a usable
  instruction-count profile.
- `bench` is fill-rate bound and Quake-shaped; `geom` covers many small
  triangles, lit and untextured geometry, lines and 2D. Run both: a change
  must not make either slower.

## Second round: small triangles and geometry (done)

`test/hostbench/geom.c` was added for geometry-bound workloads: gears (display
lists, lit), 24 tessellated spheres (textured with colour per vertex; GL lit;
flat), 4000 additive 2D lines, 3000 blended textured 2D quads.

What profiling it showed:

- **The vertex pipeline is not the problem.** Immediate mode, transform, clip
  test, lighting and vertex emit together were under 10% of instructions in
  every workload. No work was done there.
- **Triangle setup** (`s_tritemp.h`) was 30-35% for small triangles, with no
  hot line: it is dozens of float->fixed conversions and gradient products
  spread evenly.
- **The generic span pipeline** was another third: with about 1.4 spans per
  triangle, the fixed overhead of `_mesa_write_rgba_span` (mask fill, colour
  and Z arrays, separate depth pass, driver call) dominates the pixels.
- Small textured triangles additionally paid two float divides per span in
  the perspective path.

What was done about it:

1. `IROUND` on m68k is a single `fmove.l` (inline asm in `mmath.h`) instead of
   test + branch + add + `fintrz`. `FloatToFixed` uses it everywhere. Relies on
   the default round-to-nearest FPCR mode.
2. The driver supplies its own untextured triangle functions
   (`amesa_choose_triangle` in `amiga_mesa_display.c`): flat and smooth, with
   depth LESS, LEQUAL or no depth test, writing ARGB32 and Z directly. Chosen
   only when `_RasterMask` is exactly `DEPTH_BIT` or 0; everything else defers
   to `_swrast_choose_triangle`. Output is bit-identical to swrast's.
   Gotcha: test `ctx->Color._DrawDestMask == BACK_LEFT_BIT`, not
   `Color.DrawBuffer`, which is `GL_BACK` by default.
3. `persp_textured_triangle` is now a front end. If 1/w is the same at all
   three vertices (any orthographic/2D drawing), or varies so little that the
   affine error is under about half a pixel
   (`(wMax - wMin) * extent < 2 * wMin`), it calls
   `affine_mip_textured_triangle`, whose spans use no floating point; the mip
   level is chosen once per triangle. Otherwise `persp_textured_triangle_full`.
4. `fast_persp_span` does a span in one run when q does not change along it.

Measured as m68k code under qemu, 320x240: gears 7.1 -> 4.8 ms, textured
spheres 160 -> 110, lit spheres 81 -> 67, flat spheres 54 -> 45, blended 2D
quads 205 -> 93. Lines unchanged. The untextured results are bit-identical;
the textured ones differ in under 1% of pixels.

## Third round: lines, points, per-vertex colour (done)

Prompted by looking at G-WARS, which is nothing like Quake: 2D, no depth test,
no blending, no textures; thousands of width-1 `GL_LINES` and `GL_POINTS` per
frame via `glVertex2i` with one `glColor3fv` per primitive, default (smooth)
shade model. Two workloads modelled on it were added to `geom`: "2D plain
lines + points" and "3D wireframe, depth tested".

1. **Direct lines** in the driver (`amesa_choose_line`): flat and smooth,
   width 1, unstippled, untextured, with depth LESS/LEQUAL or none, plotted
   straight into the buffer via `s_linetemp.h`. A "smooth" line whose two
   vertex colours are equal is drawn by the flat function.
   Do not use `CLIP_HACK`: it moves the end point of a line clipped at the
   right/top edge and so shifts the whole line. Instead any line with an end
   point on `x == width` or `y == height` is passed to swrast's own function,
   saved in `a_ctx->swrast_line` when the line function is chosen (since the
   seventh round, only if it would plot outside the buffer).
2. **Direct size-1 points** (`amesa_choose_point`), bounds-checked for the
   same edge case.
3. `amesa_direct_mode()` is the shared "is the state simple enough" test for
   the driver's triangle, line and point functions.
4. **Float colour -> byte conversion** (`trans_4_GLfloat_4ub_raw` and the
   3-component one in `math/m_translate.c`) is hand-written: if a vertex's
   colour has the same bit pattern as the previous vertex's, the previous
   result is copied. This was 11% of the plain-lines workload.
5. **Triangle setup** (`s_tritemp.h`, `smoothRGBA`): with smooth shading and
   three equal vertex colours the colour gradients are skipped. `smoothBias`
   keeps the result bit-identical to the smooth path.
6. `triangle_is_near_affine()` factored out of the perspective front end.

Everything in this round is **byte-identical** to the previous output, in
both benchmarks, natively and as m68k code.

Native instruction counts (deterministic, init excluded): plain 2D lines and
points 31.7M -> 15.6M, depth-tested wireframe 18.5M -> 13.1M, lit spheres
-4%, blended 2D quads -2%. Textured spheres with a different colour at every
vertex got 1.5% *slower* (the extra colour compares buy nothing there). Under
qemu the wall-clock gains are much smaller (about 5-10%) because its software
FPU makes the per-vertex float work dominate lines.

Tried and reverted: applying the near-affine test to `dualtex_span` (whole
span in one run). No measurable gain in the corridor and it changed about 1%
of pixels, so it was not kept.

Measuring: wall-clock under qemu on a shared machine was too noisy this round
(the same binary varied by 30%). Use
`valgrind --tool=callgrind --callgrind-out-file=/dev/null <bench>` and read
the "Collected" instruction count for regressions, subtracting an init-only
run (`ONLY=99`), and take the best of several qemu runs for float-heavy
direction.

## Fourth round: four candidates evaluated

The owner picked four of the remaining ideas to try and keep only if they
proved worth it. One was implemented; three were measured and declined. The
measurements are recorded so they are not repeated.

**Blended primitives -- implemented.** swrast blended by reading the
destination span into a temporary through the driver, blending array against
array, and writing back: three passes and two pixel-format conversions. There
are now two optional hooks in `struct swrast_device_driver` (`swrast.h`),
`BlendRGBASpan` and `BlendRGBAPixels`, called from `driver_blend_span()` in
`s_span.c` for both the plain and the textured span writers. The driver
(`blend_rgba_span` / `blend_rgba_pixels` in `amiga_mesa_display.c`) blends
against the ARGB32 words in one loop for the modes swrast special-cases:
transparency, add, modulate and 2x modulate. Any other mode returns GL_FALSE
and swrast does it the old way. The formulas are copied from `s_blend.c`, so
the output is byte-identical. Native instruction counts: additive lines -21%,
blended textured quads -17%, two-pass lightmapped corridor -9%. About -5% and
-11% wall-clock for the first two under qemu.

Also: the driver lines' edge check moved into `s_linetemp.h`'s `SETUP_CODE`,
where the integer end points already exist, saving four float->int
conversions per line.

**Vertex pipeline fast path -- declined.** For the 2D lines-and-points
workload the whole vertex side (immediate API, fixup, transform, clip test,
building `SWvertex`) is about 30% of native instructions, roughly 180 per
vertex, spread across six stages at 10-30 each with no hot spot. Under qemu's
software FPU it is about half the frame. A fast path would mean a second
vertex pipeline for simple state and at best halve that 30%.

**Triangle setup in fixed point / early cull -- declined.** An experiment
culling on the unsnapped float area before the fixed-point conversions saved
1.5-4.5% of instructions on the sphere workloads but changed a few silhouette
pixels (the area sign of sub-pixel slivers can differ after snapping); making
it exact needs a conservative margin that costs most of the gain. Fixed-point
colour gradients need 64-bit products to be safe on sliver triangles (which
`-m68060` turns into library calls), lose bit-exactness, and target at most
about 5% on smooth-shaded small triangles.

**State validation on glBindTexture -- declined.** Measured with the two new
`geom` workloads ("2D textured quads, one texture" vs "bind per quad"): about
2,400 native instructions per bind-plus-revalidation, including flushing the
immediate buffer, with no single expensive step. A few hundred binds a frame
is well under 1% of a frame.

## Fifth round: driven by a real FitzQuake profile

FitzQuake now has a host harness (`FitzQuake/test/hostbench/`, see its
`CLAUDE.md`) that builds the whole engine against this library and runs the
shareware `timedemo`s under callgrind. That replaced guessing with a profile
of a real application: 96.5% of a frame is in this library, 41% in one loop
(`DUALTEX_LOOP(NEAREST, LINEAR)`, the bilinear lightmap), and the generic span
code after it is another 13.5%. Use that harness as well as `bench` and `geom`
for anything that touches the textured paths; it can hash every frame of a
demo, which is a much stronger identity check than a few screenshots.

Done, measured on `timedemo demo1` at 320x240 (x86-32 instruction counts):

1. **Lightmap stepping in `dualtex_span`** (`DUALTEX_LOOP_LMCELL`). When unit 1
   is bilinear and moves at most a quarter texel per pixel, the filter is not
   evaluated per pixel. Between the same four texels the bilinear result is an
   exact quadratic in the pixel index, so it is stepped with a first and a
   second difference per channel and set up again only when the scanline
   enters another texel. 29.77 G -> 27.08 G (-9.0%); corridor benchmark -15%.
   Differs from the per-pixel filter only in rounding (that truncates after
   each of three lerps): 13.6% of pixels by 1/255, 0.005% by 2, none by more
   over 75 frames of three demos; `bench` up to 4 with x2 overbright on its
   random lightmap. `geom` byte-identical.
   Two approximate versions were tried first and rejected, do not go back to
   them: filtering every 2/4/8 pixels and interpolating linearly was as fast
   but went wrong by up to 25/255 where a dynamic light makes the lightmap
   change sharply inside one texel; falling back to per-pixel whenever a run
   crossed a texel fixed that and kept only 1.2% of the gain.
   The products are sized for `FIXED_SHIFT == 11` and a step of at most a
   quarter texel; the path is switched off for `FIXED_14`.
2. **Direct flat blended triangles in the driver** (`flat_blend_*_triangle`,
   chosen in `amesa_choose_triangle` when `_RasterMask == BLEND_BIT` and
   shading is flat). Triangles above about 4000 pixels use four 256-entry
   tables built by calling the blend function itself, kept until the colour
   or mode changes. Quake's full-screen tint was about 100 instructions a
   pixel. 27.08 G -> 26.33 G (-2.8%); byte-identical everywhere.
3. `is_fan_like[]` in `tnl/t_imm_fixup.c` was indexed one to three entries
   past its end outside `glBegin` (old Mesa bug, found with AddressSanitizer).
4. **Single-unit `GL_COMBINE` as scaled modulate.** `combine_is_scaled_modulate()`
   accepts RGB = TEXTURE * PRIMARY (or PREVIOUS) with scale 1, 2 or 4 and the
   default alpha combine; the affine and perspective paths then run it as
   `GL_MODULATE` with a shift and a clamp (`MODULATE_SCALED` in `affine_fill`,
   `AFFINE_ENV_MODULATE_2X/4X` in `affine_info.envmode`). This is FitzQuake's
   overbright alias model without a fullbright mask, which used to be on
   `general_textured_triangle`. 26.33 G -> 26.13 G (-0.8%) on x86, where the
   float path is cheap; expect more on a 68k and much more under a software
   FPU. Not identical: like the other fast paths it picks a neighbouring
   texel here and there (0.5% of pixels differ, 0.05% by more than 8/255, all
   on the models). `bench` and `geom` are byte-identical.

5. **`GL_DECAL` on unit 1 in the dualtex path** (`info->decal`,
   `DUALTEX_LOOP_DECAL`). Unit 1 must be an RGBA texture; unit 0 may be
   `GL_REPLACE`, `GL_MODULATE`, or the scaled-modulate combine from item 4
   (`info->mod0Shift`), in which case the vertex colour is interpolated in the
   span. Any of the four nearest/linear combinations, mipmapped or not. The
   arithmetic is the general path's (`CHAN_PRODUCT` for the decal). This takes
   two FitzQuake cases off `multitextured_triangle`: alias models with a
   fullbright mask (26.13 G -> 25.71 G on demo1, -1.6%; the view weapon -27%)
   and the sky's two cloud layers (`Sky_DrawSky` -19%, a view that is half sky
   -10%). About 0.1% of pixels differ from the general path, texel choice at
   edges; `bench` and `geom` are byte-identical.
   The sky is still dear for what it is: several hundred small quads a frame,
   each paying dualtex's float setup, drawn with depth func GEQUAL so the
   span reject does not apply.

6. **Depth test and write in one loop for the textured fast paths.** New
   optional driver hook `WriteRGBASpanDepth` (`swrast.h`), implemented by
   `write_rgba_span_depth` in the driver. `span_direct_ok()` decides per
   triangle: `_RasterMask == (DEPTH_BIT | TEXTURE_BIT)`, depth func LESS or
   LEQUAL with depth writes, no stipple, 16-bit software depth buffer.
   `write_textured_span()` then replaces the call to `_mesa_write_rgba_span`
   at the end of `dualtex_span`, `affine_span`, `fast_persp_span` and
   `affine_mip_span`: one loop instead of Z interpolation, depth test, the
   generic writer's bookkeeping and the masked driver write. The colours
   still go through the span's RGBA array, so the texturing loops are not
   duplicated and fog, blend and masking are untouched (any of them simply
   makes the state ineligible). 25.71 G -> 23.93 G (-6.9%). Byte-identical:
   every frame of three demos and the sky scene, `bench` and `geom`.

Together demo1 -19.6% (29.77 G -> 23.93 G) and demo2 -21.0%
(33.46 G -> 26.45 G). `bench` over all its configurations -13%, `geom` -1.4%,
so nothing else got slower. Not run as m68k code this round: the
cross compiler could not be installed in the session. Neither change depends
on byte order (bytes and whole ARGB words only), but run the qemu check
before relying on that.

What the demo1 profile looks like now: `dualtex_triangle` 64% (the texturing
loops and their per-16-pixel setup), its triangle setup 10%,
`write_rgba_span_depth` 9.4%. Candidates from here:

- Write ARGB straight from the texturing loops with the depth test first, so
  hidden pixels are not textured and the RGBA array round trip goes away.
  Only 3.7% of textured pixels are hidden in demo1, so this is mostly the
  store path: a few percent, for a second copy of every dualtex loop.
- Share the perspective divide between the two units in `dualtex_span` when
  their `q` is the same (it nearly always is).
- The sky: several hundred small quads a frame, see item 5.

## Sixth round: texture swimming, and a model of Emu68

**Texture swimming (fixed).** The owner saw textures warp in FitzQuake. The
cause was the perspective subdivision in `dualtex_span` and
`fast_persp_span`: texture coordinates were exact every 16 pixels and linear
in between. Within a run of n pixels where q changes by the ratio r, that
misplaces texels by up to about n (r - 1) / 4 pixels. Instrumenting demo1-3:
9-12% of world pixels were in runs off by half a pixel or more, 1-2% by a
pixel or more, a few by 4 pixels, all on surfaces close up at a glancing
angle; and the error moves as the view moves.

`persp_run_shift()` now picks the run length per sub-span: 16 where the error
stays under a quarter of a pixel, halved until it does elsewhere (halving
quarters the error). `PERSP_MAX_ERROR_K` sets the bound (1.0 = a quarter of
a pixel; 0.5 = half; 0 = the old fixed runs, for comparing builds). The
whole-triangle affine test for small/2D triangles (`triangle_is_near_affine`)
uses the same bound; it was half a pixel. Cost, demo1: x86 instructions +3.0%
(23.93 G -> 24.64 G), in the Emu68 model +3.0% on the frames measured; a
half-pixel bound would cost +0.3%. Against Mesa's exact per-pixel path the
share of pixels differing at all falls from 9.3% to 5.7% (the rest is
lightmap rounding and texel choice on models).

Gotcha: estimate q over the run that is actually drawn (at most `left`
pixels), not 16 pixels ahead. Past the end of a span q can be tiny or
negative, which split runs for nothing and made a build with the bound
switched off differ from the old one.

**A model of Emu68 (`test/emu68model/`).** From AmiDuke's image enhancer
work (V-WARS' softbench): Musashi runs the m68k build and a model of
Emu68's translation counts *dispatches*, branches the JIT guesses wrong
(a backward branch within 256 bytes is guessed taken, anything else not
taken) plus calls through pointers. Fitted on the PiStorm: 0.64 ns an
instruction, 25 ns a dispatch. It runs NovaMesa's `bench` and `geom` and the
whole of FitzQuake (`MODEL=1` in its `run.sh`), byte for byte as qemu-m68k
renders them, about 30 M instructions a second. Musashi's FPU needed three
fixes for gcc's 68060 code and glibc's libm (`musashi_fpu.py`).

What it showed that x86 profiles cannot: in FitzQuake's world loop
(`DUALTEX_LOOP_LMCELL`, the stepped lightmap) dispatches cost more than the
instructions. Per pixel, three `if (x > 255) x = 255` clamps (a forward
branch skipping the store, nearly always taken, so guessed wrong every
time), and a loop body of 914 bytes whose branch back was out of reach:
about five wrong guesses a pixel, some 125 ns of a modelled ~200.

Done, all byte-identical (every frame of demo1 on x86 and the first 200 as
m68k code; `bench` and `geom` hashes):

1. Clamps to 255 in the dualtex loops are a 1 KB table
   (`nova_clamp255`, products are at most 1020).
2. The new-lightmap-texel set-up is `NOVA_UNLIKELY` (`__builtin_expect`):
   gcc moves it out of the loop, which now fits in 256 bytes and is laid
   out with the texel test as the branch back.
3. A second copy of the LMCELL loop for Quake's state (RGB texture,
   constant alpha, overbright x2) with those as constants: no `muls` by
   `comps0`, alpha hoisted, fewer spills.

Modelled time for FitzQuake demo1 frames 100-200: 3819 ms -> 3044 (1 and 2)
-> 2964 (3) -> 3053 with the quarter-pixel subdivision, -20% overall. Whole
demo1 in the model: 31.59 s -> 25.26 s (-20%), 32.6 -> 26.1 ms a frame,
wrong guesses 721 M -> 473 M, the quarter-pixel subdivision included. On x86 the branch work is -1.1% instructions
(it is not about instructions).

What the model says is left (`pclines.py`): the LMCELL loop line is still a
quarter of the frame, about 58 instructions a pixel with spills plus about
200 per new lightmap texel; then per-span and per-sub-span branches
(`s_tritemp.h`'s loops over all texture units, the mip level search,
`span_hidden`). See "Ideas not done yet".

**Not yet checked on a PiStorm.** The model's ranking of these variants is
what needs confirming: FitzQuake `timedemo demo1` on the PiStorm before and
after this round. If the model holds, the lightmap loop in assembler is the
next big step.

## Seventh round: lines that end on the right or top edge (done)

Found with G-WARS' play field grid: the third round's direct lines handed
every line with an end point on `x == width` or `y == height` to swrast, all
of it, so a line across the screen that is clipped at the right cost some
0.03 ms more (modelled). `s_linetemp.h` never plots a line's last pixel, so
such a line is now drawn directly when it only gets outside with its last
step (`amesa_line_stays_inside`).

Gotcha: "only the end point is outside" is not enough. A steep line that ends
on `x == width` rounds to that column many pixels before its end, and writes
outside the buffer. The line has to run mainly along the axis it leaves by.
Lines that start outside still go to swrast; swapping their ends would change
which pixels they plot.

`test/hostbench/lines.c` is the test: random lines in a small window, drawn
directly and by swrast, compared pixel by pixel in colour and depth. Build it
with `CFLAGS="-g -fsanitize=address" TAG=asan` too. 3 million lines the same,
`bench` and `geom` byte-identical, natively and as m68k code. In the model:
plain 2D lines -1.9%, depth-tested wireframe level, G-WARS -1% in play and -4%
with an empty play field. The edge test needs its `__builtin_expect`: without
it gcc's layout made the ordinary lines dispatch more (+1%).

## Eighth round: the plain texture x lightmap path (done)

Asked whether NovaMesa was as fast as it gets for FitzQuake, a breakdown of
the model's frame by stage said no: the texturing loops were 29% of it, and
the set-up around them (per triangle, scanline and 16-pixel run) 37%. Quake's
spans are short, about 18 pixels, and its lightmap texels shorter, a new one
every 3 or 4 pixels.

`dualtex_world_triangle()` draws that state: unit 0 an RGB texture, nearest;
unit 1 a bilinear RGB lightmap without mipmaps, `GL_MODULATE` or combine with
scale 1 or 2; depth LESS or LEQUAL with writes and nothing else enabled; one
colour; the same q in both units (`dualtex_world_ok()`,
`dualtex_world_vertices()`). Everything else goes on as before.

- One perspective divide for both units. The scan converter steps five values
  (`INTERP_DUALTEX` in `s_tritemp.h`) and picks the step from line to line
  from a table instead of branching.
- Depth test, texturing and store are one loop, straight into the back buffer
  through `Driver.ARGB32Rows` (new, `swrast.h`), which the driver clears while
  it has no buffer.
- A lightmap that is grey (`NovaGrey` in `struct gl_texture_image`, found out
  as `glTexImage2D` and `glTexSubImage2D` store it) is filtered and applied as
  one channel. Quake's are grey unless there is a `.lit` file; coloured ones
  take the older loops and gain less.
- Texture sizes are powers of two, so the divides by them are multiplies; the
  run length (`dualtex_run_shift()`) and the mip level are worked out from the
  floats' bits, with no branches and no float compares.
- `dualtex_setup()` runs once per state change, not per triangle, for the
  older path too (`SWcontext.DualTex`).

**Byte-identical**: every frame of demo1-3 (3047) and 400 of demo2 with
`gl_overbright 0`, 150 of demo3 at 640x480, as 68k code; `geom`; and `bench`
over 720 combinations of state, natively, as 68k code and with the address
sanitizer. `test/hostbench/btest.sh` is that last test: `bench` has new
settings (`GREY`, `LMSCALE`, `LESS`) for states FitzQuake never draws. It
found a wrong saturation with scale 1 under a minified lightmap that all the
demos had missed. Texture values in a test must be odd as well as even: with
an all-even red channel it passed.

In the model with FPU code (as all the rounds above were measured), 40 frames
each: demo1 from 300 23.6 -> 13.8 ms a frame, demo1 from 600 24.9 -> 16.1,
demo2 from 300 22.6 -> 13.8, demo3 from 300 35.7 -> 23.2. `bench` with its
coloured lightmap 18.7 -> 14.6.

## Ninth and tenth round: software float (done, and taken out again)

Up to then the owner's builds had no FPU code, and the owner measured about
**10 fps** in FitzQuake at 320x240 where the model, run on FPU code, said 28 to
44: every float operation was a call, those of libnix through
`mathieeesingbas.library` in five dispatches. The ninth round wrote the
compiler's float routines anew (`softfloat.c`), the tenth did the set-up of
triangles and spans and the vertices in integers. Modelled as a software float
build, demo1 frames 300 to 305 went from 146 ms a frame to 19.7. In an FPU build
the integers were slower than floats, and the eleventh round replaced them;
`git show 4fd20bd` is the last version with them (`src/nova_fixed.h`).

What is still here from those rounds:

- **Vertices are rounded to the nearest 1/16 pixel** instead of cut to it
  (`snapHalf`, `_swrast_setup_triangle()`), at no cost: a third fewer wrong
  texels.
- **Lines and points** take window coordinates to 1/2048 pixel before cutting
  them to pixels (`NOVA_PIXEL`). Whole coordinates in 2D are 99.99999 after the
  matrices as often as not, and 2% of them used to land a pixel off.
- The step from line to line is picked with a mask, not a branch.
- **Judge a change to the texturing against exact positions, not against the
  previous build.** A row of wrong pixels in demo3 looked like a fault of the new
  code because the old one happened to get that row right; in other places it
  was the other way round. `test/hostbench/exact/exact.sh` builds the reference
  (a copy of the library with `SUB_PIXEL_BITS` 11 and, in the two-unit span
  function, `s` and `t` of each pixel from the plane through the triangle's `win`
  and `texcoord`) and does the scoring: pixels off by more than 8 levels, and odd
  pixels, unlike anything within two pixels of them in the reference. The
  reference chooses mip levels in runs of 16, 8, 4 ... pixels as the library
  does; other runs count as errors for that alone.

Tried and dropped: keeping a triangle's texture coordinates 1/128 texel inside
of their own range, so that a pixel centre exactly on the edge of a surface
cannot wrap round to the texture's opposite border. In the demos it changed
nothing for the better and took 0.3 to 0.6 ms.

## Eleventh round: the FPU (done)

Not the floats from before the tenth round put back (`b6e159f`). Those were
quicker in the model, 22.3 ms a frame against 26.1, but only because it charges
a float operation like a `move`: they made 2 million more of them a frame, and
with the dear FPU they were the slower ones. So the arithmetic was done anew,
for as few float operations as possible.

- **`_swrast_setup_triangle()`**: order of the vertices (a table, no branches),
  area, culling, edges, the plane equations as four floats (`nova_tri`,
  `NOVA_DDX`, `NOVA_DDY`), depth. **One function, not inlined, for every triangle
  function**, the driver's included. A surface drawn again in another state needs
  the very same depths, and with floats that is not a matter of course: Emu68
  keeps FPU registers as doubles and rounds to single precision only when they
  are stored, so a result depends on what gcc kept in registers, which differs
  from function to function. qemu and the model round as a 68060 does and will
  not show it. **Do not work out depth or edges anywhere else.** What comes out
  is integers; stepping them is exact. `test/hostbench/depth.c` is the test.
- **`s_tritemp.h`** has gradients for all other values from that plane, empty
  spans are skipped before anything is set up, and `GRADIENT_CODE` runs once per
  triangle when the gradients are known.
- **Perspective** (`fast_persp_span()`, `dualtex_world_span()`,
  `dualtex_span()`): the step over a run of n pixels from s at one end to s' at
  the other, over n, is `(dS/dx - s * dq/dx) / q'`. So S and T are not needed
  after the start of a span, nothing is divided by n, and the numerator over the
  other q is the footprint for the mip level.
- **Run lengths** from a table by the bits of `q / |dq|` (`persp_run_length()`).
  They are powers of two because of the quality: any length works, and saves one
  run in ten, but scored 1.19% against 0.88% on demo1.
- **`affine_info`** is worked out when the triangle function is chosen, as
  `dualtex_info` was, not per triangle; `affine_fill()` has its state in locals.
- **Pixel loops of the world**: depth and coordinates in 16.16 (a `swap` instead
  of a shift by 11), both lightmap coordinates in one register, and the clamp for
  overbright light only where a lightmap texel around is above 1.0.
- **Long loops end in a `bra`** (`NOVA_LOOP_BACK`, `NOVA_LOOP_TO`): Emu68 guesses
  a conditional branch back over more than 256 bytes as not taken, every time.
- `ss_tritmp.h` calls the triangle function itself, not through
  `_swrast_Triangle()`.

Modelled, ms a frame, in brackets with the dear FPU:

| | before (integers) | `b6e159f` (floats) | now |
|---|---|---|---|
| demo1, frames 60 to 62 | 26.1 (27.6) | 22.3 (28.8) | **18.1 (22.6)** |
| demo1, frames 300 to 305 | 15.3 (15.6) | 13.4 (17.1) | **11.0 (13.2)** |
| demo3, frames 300 to 305 | 28.1 (29.6) | 24.3 (31.4) | **20.6 (25.3)** |
| all of demo1 | 19.0 (19.9) | | **13.7 (16.6)** |

Quality, pixels off by more than 8 levels and odd pixels:

| | `b6e159f` | before | now |
|---|---|---|---|
| demo1 | 1.41%, 149 | 0.87%, 69 | 0.88%, 69 |
| demo2 | 1.03%, 43 | 0.71%, 20 | 0.72%, 19 |
| demo3 | 2.08%, 167 | 1.51%, 132 | 1.52%, 121 |

Checked: `depth` (14 states, native and as 68k code), `btest.sh` and `lines` with
the address and overflow sanitizers, and `amiga.sh`: the owner's compiler with
`-mhard-float`, under vamos, draws what qemu and a PC do in all 96
configurations. (vamos' emulator has no `fetox` and the like;
`amigamath.c` stands in for the maths library there.) **Not timed on a PiStorm.**

Gotchas:

- `dq/dx` is 0 on a floor seen level, but q still differs from line to line;
  that is what the entries from 64 to 128 of the run table are for.
- `dualtex_world_triangle()` keeps depth in 16.16, which would wrap at the far
  plane; `dualtex_depth_ok()` sends such triangles elsewhere.
- `DEPTH_TYPE` in `s_tritemp.h` costs a function call per edge. Define it only
  if `zRow` is used.

What is left in the model, demo1 frames 300 to 305: 7.4 of 11 ms are
`dualtex_world_triangle()`, two thirds of that the magnified lightmap loop, about
45 instructions a pixel. The rest is a long tail.

## softfloat.c, for other programs

The compiler's float routines (`__mulsf3`, `__addsf3`, the compares, the
conversions) in place, instead of libnix's through `mathieeesingbas.library`, for
programs that stay software float: one call, one return, `+ - * /` and int to
float with the FPU inside if exec says there is one. It needs nothing of Mesa's
and goes in front of `-lm` in the link; with the owner's toolchain it works in an
archive too, and several libraries can have it. **Doubles, if ever, go in a file
of their own**: with doubles in one library's copy and not in the other's the
link fails with duplicate symbols. `-DNOVA_SOFTFLOAT_INTEGER` leaves the FPU out.

Modelled, AmiQuake_RTG demo1, 320x240, frames 100 to 109: 50.3 ms a frame with
libnix's routines, 24.1 with these, 8.9 built with `-mhard-float`. `sftest.c` is
its test; run it after any change. gcc's own FPU code is no reference for
denormals: `fsmul` and the store each round.

## Ideas not done yet

- **Convex polygons whole.** `GL_POLYGON` and fans are cut into triangles, each
  with its own set-up and its own short spans; the world's are 4 spans a triangle
  and 16 pixels a span. Scan-converting the polygon would save about half the
  spans and most of the set-up. All states would have to do it alike, for the
  depths.
- **Alpha tested 2D** (status bars, text): through the generic span writer, some
  1.5 ms in a frame that draws FitzQuake's status bar.
- **Direct blended lines and points in the driver.** Flat blended triangles
  are done (fifth round). Blended lines and points, and smooth shaded blended
  triangles, still go through swrast's generic functions and span pipeline
  first. Only worth it for an application that draws a lot of them; none of
  the known ones do.
- **Wide lines** (`glLineWidth` > 1) go through the general path.
- **Widen the dualtex path further**: `GL_MODULATE` on unit 0 with a
  modulating unit 1, `GL_ADD` on unit 1. (`GL_DECAL` on unit 1 is done.)
- **Hand-written 68k for the lightmap loop** (`dualtex_grey_run()`): about 45
  instructions a pixel from gcc; by hand perhaps 40. Not worth it.
Other ideas noted but deliberately left alone:

- **Clear and swap** (measured in the sixth round, not worth it). FitzQuake
  never clears the colour buffer (`gl_clear 0`); its depth clear is a
  `memset`, 0.4% of a frame in the model. Where the colour buffer is
  cleared (`geom`), the `CopyMemQuick` of a 320x240 buffer is about 0.08 ms
  modelled against frames of 15 ms and more; a fill loop would save half of
  that. The swap (`p96WritePixelArray`) cannot be measured off the machine:
  if it ever matters, time `timedemo` on the PiStorm with the call taken
  out, and only then think about rendering in the screen's format.
- Direct-to-buffer writes for the *textured* paths from inside the texturing
  loops. The fifth round did the cheap half of this (one combined depth and
  write loop after texturing, for the plain state only).


- Nothing it draws by default is on the general float paths any more.

G-WARS, for contrast, uses only unblended 2D lines, points and a few quads
with no depth test or textures (see the third round above).
