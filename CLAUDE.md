# NovaMesa — notes for Claude

Software OpenGL for Amiga 68k RTG, based on Mesa 4.1 with a thin Picasso96
driver. Practical target is PiStorm 4 (Emu68), which runs on one Pi core, so
per-pixel cost in the software rasteriser is what limits frame rate.

The owner cross-compiles with gcc 13 from Eclipse CDT (there is no Makefile in
the repo) using:

    -O2 -m68060 -noixemul -fno-strict-aliasing -fno-optimize-sibling-calls
    -fmessage-length=0 -trigraphs -Wno-trigraphs

**With these flags every float operation is a function call**: the Amiga gcc,
unlike other m68k gccs and unlike gcc 3.4, does not turn the FPU on for
`-m68060`. Rounds eight to ten below were done for such builds. The owner ruled
`-mhard-float` out at first, then tried it (a debug build of AmiQuake2 AGA on
FS-UAE: 34 -> 62 fps) and on 30 December 2026 asked for **NovaMesa to be optimised for
`-mhard-float` next**. Read these two sections first:

- "Software float or FPU", next: how to build each kind without silently wrong
  maths;
- "Next: NovaMesa for `-mhard-float`", after it: the baseline, where the time
  is, and what not to break.

## Software float or FPU: the two kinds of build

| | software float | FPU ("hard float") |
|---|---|---|
| compiler flags | `-m68060` (adding `-msoft-float` changes nothing) | `-m68060 -mhard-float` |
| linker flags | `-noixemul`, **no** `-m68060` | `-noixemul -m68060 -mhard-float` |
| float results come back in | d0 (d0/d1) | fp0 |
| in the source | `NOVA_SOFT_FLOAT` defined (`mmath.h`) | `__HAVE_68881__` defined |
| `src/amiga/softfloat.c` | does the arithmetic, with the FPU if there is one | empty |
| runs without an FPU | yes, if every library is software float too | no |

**Everything in one program has to be the same kind**, the static libraries and
the compiler's maths library included. Mixed, it links without a word and
functions return garbage: with `-mhard-float` on the compiler only, 28 of 29
maths functions were wrong under vamos. (On a real Amiga some come out right by
luck, because `mathieeedoub*.library` happens to leave the result in fp0.) In
Eclipse the two sets of flags are on two pages, "Cross GCC Compiler" and "Cross
GCC Linker", both under "Miscellaneous".

- `test/floatcheck/floatcheck.sh` builds a small program each way, says which
  maths library the linker really took and whether it fits, and the two programs
  say `ok` or `WRONG` per function on the Amiga. Do not go by gcc's
  `-print-file-name=libm.a`, it names another library than the linker uses.
- `test/floatcheck/libcheck.sh [folder]` lists which libraries are software
  float. The owner's, 27 December 2026: NovaMesa, SDL2 with its Mixer and Image,
  SDL_mixer 1.2, SDL-RTG and libpng are; **libvorbis, vorbisfile and vorbisenc
  are FPU builds already**; libogg, libz, libfreetype and SDL_image 1.2 have no
  float maths. So a port that plays OGG music needs an FPU today, whatever its
  own flags are, and mixes the two kinds (the owner hears nothing wrong).
- The owner has two machines. The toolchain of the laptop (GNU nm 2.39) is not
  the one these sessions use (the DOSBox release, nm 2.46), but
  `floatcheck.sh` found both links right on it. The main build PC, where the
  releases are made, has not been checked.
- Inline assembler that calls out has to list `fp0` and `fp1` as clobbered in an
  FPU build; gcc keeps values there. AmiQuake's and AmiQuake2's do.
- The FPU maths library uses `fsin`, `fetox`, `flogn` and the like. The 68060
  traps on those (68060.library emulates them); Emu68 has them.

Modelled, `timedemo demo1` at 320x240, ms a frame:

| | libnix's routines | `softfloat.c` | `-mhard-float` |
|---|---|---|---|
| AmiQuake_RTG, frames 100 to 109 | 50.3 | 24.1 | **8.9** |
| FitzQuake, frames 300 to 305 | | 17.9 | **15.3** |
| FitzQuake, frames 60 to 62 | | 35.7 | **26.0** |

## Next: NovaMesa for `-mhard-float`

**The idea** (the owner's): use floats again where the ninth and tenth round
replaced them with integers. The model agrees. FitzQuake, both built for the
FPU, ms a frame:

| | commit `b6e159f`, floats | now, integers |
|---|---|---|
| demo1, frames 60 to 62 | **21.9** | 26.0 |
| demo1, frames 300 to 305 | **13.4** | 15.3 |
| demo3, frames 300 to 305 | **23.5** | 27.1 |

**Where the 4 ms of the first line are: `src/nova_fixed.h`, 3.5 ms.** The rest
of the frame costs nearly the same in both. So this is about the arithmetic of set-up,
not about the pixel loops:

- `s_tritemp.h`: `nova_edge()`, `nova_plane_setup()`, `nova_gradient()` and
  `nova_gradient8()`, for all triangle functions;
- `dualtex_world_span()` and `dualtex_span()`: the perspective divide
  (`DUALTEX_DIVIDE`, `nova_recip()`), `dualtex_level()` (1.65 ms) and
  `dualtex_run_shift()`;
- `triangle_is_near_affine()`, the front end in `persp_textured_triangle()`, and
  the mip level in `affine_mip_span()`. (Models, water, 2D: 3.0 ms where the
  float version takes 1.9, the template's set-up included.)

`git show b6e159f:src/swrast/s_triangle.c` (and `s_tritemp.h`) has the float
version of all of it, `dualtex_world_triangle()` included. The vertex code
(`m_xform_tmp.h`, `m_clip_tmp.h`, `ss_vbtmp.h`) has both already, chosen by
`NOVA_SOFT_FLOAT`, and uses floats in an FPU build.

**Choose by `NOVA_SOFT_FLOAT`, do not revert.** In a software float build the
integer code is several times faster (rounds nine and ten: 146 -> 19.7 ms a
frame). Whether software float builds go on being released is the owner's to say;
until then both have to work. If the two versions of a function share nothing,
two functions read better than `#ifdef`s inside one.

**Keep in both**, they came after `b6e159f` and are not about floats:

- vertices rounded to the nearest 1/16 pixel (`snapHalf`): a third fewer wrong
  texels. `b6e159f` cuts them;
- `NOVA_PIXEL()` for lines and points;
- the step from line to line picked with a mask instead of a branch, and
  `dualtex_grey_run_minified()` compiled per state;
- the pixel loops. They were integer before all this and stay integer. A 68k
  FPU has no SIMD, and each pixel needs integers in the end.

**Depth: careful.** A surface drawn twice (FitzQuake's fullbright pass) needs the
very same depths from two different triangle functions. With floats that is not
given on the PiStorm: Emu68 keeps every FPU register as a double and does not
round `fsadd` to single precision (`M68k_LINEF.c`; only `fsmove` and stores
round), so the result depends on which values gcc happened to keep in registers,
and that differs from function to function. qemu and the model round as a 68060
does and will not show it. Either leave the set-up of Z in integers or have one
function, not inlined, do it for all.

**Do not trust the model for the size of the gain.** It charges an FPU
instruction like an integer one, 0.64 ns. On the Pi's Cortex-A72 the results of
float adds and multiplies take several cycles, divides and moves between integer
and FPU registers more. So: few divides, few conversions, and prefer float code
that stays in floats. It has never been compared with a PiStorm for FPU code.
No NovaMesa build of any kind since the eighth round has been timed on one; ask
the owner for `timedemo demo1` numbers, they were going to test.

**How to measure and check.** In a fresh container run `test/hostbench/setup.sh`
first: cross compiler, qemu, vamos, the Emu68 model, the shareware data for
FitzQuake and the Amiga toolchain (that one needs NovaCoderX/DOSBox attached to
the session). Then, from FitzQuake's `test/hostbench`:

    export CC="m68k-linux-gnu-gcc -m68060 -fno-optimize-sibling-calls" LDFLAGS=-static
    TAG=hard ./build.sh                                  # m68k-linux gcc: FPU by default
    git -C ../../../NovaMesa worktree add /tmp/floats b6e159f
    NOVAMESA=/tmp/floats TAG=floats ./build.sh           # the version with floats
    unset CC LDFLAGS; SOFTFLOAT=1 TAG=soft ./build.sh    # must not get slower
    MODEL=1 BIN=out/fq_hard MODELFROM=60 QUITFRAMES=63 ./run.sh "timedemo demo1"

and from `test/hostbench/exact/` here, which scores pictures against a renderer
that works out every texel exactly (about 4 minutes for three builds):

    ./exact.sh reference; ./exact.sh shots exact hard; ./exact.sh score hard

Pixels off by more than 8 levels, and odd pixels, FPU builds. **The right column
is what a new version has to reach**:

| | `b6e159f`, floats | now |
|---|---|---|
| demo1 | 1.41%, 149 | **0.87%, 69** |
| demo2 | 1.03%, 43 | **0.71%, 20** |
| demo3 | 2.08%, 167 | **1.51%, 132** |

- Compare with that reference, not with the previous build: a row of wrong
  pixels once looked like a new fault only because the old build got it right by
  chance.
- `btest.sh`, `lines` and `geom` as before; build them natively with and without
  `-DNOVA_SOFT_FLOAT=1 -DUSE_IEEE`.
- `amiga.sh` builds `bench` with the owner's compiler, runs it under vamos and
  compares it with a PC build: 96 configurations, and again with `CPU=68020`,
  which has no FPU. That works for software float only. vamos' emulator has no
  `ftan`, `fatan`, `fasin`, `facos`, `fetox`, `flogn` or `flog10` and stops at
  the first one, so `FLOAT=-mhard-float ./amiga.sh` only builds. Run FPU builds
  with m68k-linux gcc and qemu, and let the owner run `fc_hard` on FS-UAE or the
  PiStorm.
- gcc's own FPU code is no reference for denormals (`fsmul` and the store each
  round), see `sftest.c`.

After this step the model's frame is about 22 ms: the world's pixel loops and
span set-up in `s_triangle.c` 9.7, then a long tail of vertices, models and
state changes. "Ideas not done yet" is at the end of this file.

## Ground rules

- **Performance work must be general.** Fast paths are chosen from OpenGL state
  only, never from knowledge of a particular application. Anything a fast path
  does not fully handle must fall through to the original Mesa code.
- **Prefer fixed point in inner loops.** Float divides and float<->int
  conversions are expensive on every target, and under a software-emulated
  FPU (qemu, FS-UAE without a JIT FPU) all float work is. **In a software
  float build every float operation is a library call** (below), worth some
  100-200 integer instructions, so float work per span is expensive too, and
  count the compares and the int<->float conversions as well as the arithmetic.
  `src/nova_fixed.h` has what is needed there instead: products, reciprocals,
  gradients, sums of products, all in line. In an FPU build a float add costs
  about what an integer one does and set-up is cheaper in floats.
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
- `src/tnl/`, `src/math/`, `src/array_cache/`, `src/swrast_setup/` — vertex
  pipeline: immediate mode, transform, clip, and building rasteriser vertices.
- `src/nova_fixed.h`, `src/mmath.h` — integer replacements for float
  arithmetic; `src/amiga/softfloat.c` — the compiler's float routines, which
  use the FPU inside if there is one.
- `test/hostbench/` — host/qemu benchmark, see below. `setup.sh` installs what
  the tests need, `amiga.sh` runs the benchmark with the owner's compiler.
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
    qemu-m68k-static out/bench_m68k 320 240 2 /tmp/shot     # also dumps PPMs
    python3 cmp.py before.ppm after.ppm                     # % differing pixels

On Ubuntu the cross tools are `gcc-m68k-linux-gnu` and `qemu-user-static`.

Use it this way:

- `build.sh` deletes each object before compiling it, so a source file that
  fails to compile fails the link. (It used to link the previous object and
  report success.)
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
coloured lightmap 18.7 -> 14.6. For the owner's software float builds see the
next section.

## What a float operation costs (the owner's PiStorm, 10 fps)

The owner measured about **10 fps** in FitzQuake at 320x240 where the model
said 28 to 44. The reason, as far as can be told off the machine:
`test/emu68model/` had always run FPU code (m68k-linux gcc turns the FPU on for
`-m68060`), and the owner's builds have none. With `m68k-amigaos-gcc 13.3 -m68060 -noixemul` NovaMesa has at least
6758 calls to float routines. (These sections say "the owner's builds" for
software float builds, which all of them were until then.) What they are (libnix `libm.a` and libgcc):

| | what runs | dispatches |
|---|---|---|
| `+ - * /` (`___addsf3` ...) | stub, `jsr` into `mathieeesingbas.library`'s jump table, `jmp`, the library's function, two returns | 5 |
| `<` `>=` ... (`___gesf2` ...) | an integer compare, `>` and `>=` through a second call, several branches | 2-8 |
| int to float (`___floatsisf`) | through double: `___floatsidf`, `___truncdfsf2` | 6 and more |
| float to int (`___fixsfsi`) | through double too | 6 and more |

Looked at on the way: a debug build (the owner's is `-O2 -DNDEBUG`); the Pi's
caches (simulated in a copy of the model: 48 KB instruction, 32 KB data, 1 MB
L2: +15% to +25%, not three times); instruction cache flushes, after which
Emu68 checks everything it has translated again (neither FitzQuake nor SDL
asks for one; whether AHI or the graphics card's driver does is not known).

To model a software float build, m68k-linux gcc's `-msoft-float` with copies
of those routines linked in front of libgcc's, and glibc's maths functions
wrapped to return in d0/d1; it draws the same pixels as the FPU build.
Modelled, demo1 frames 300 to 305: 210 ms a frame before the eighth round, 146
after it (-31%), against 23 and 13 with the FPU. The machine's 100 ms is half
the model's 210, so the model charges these calls about twice what they cost;
it is still the only build of it anywhere near the measured time.

## Ninth round: software float (done)

With the owner's flags as they are, two things (see the section above for why):

**`src/amiga/softfloat.c`** has the compiler's float routines (`__mulsf3`,
`__addsf3`, the compares, the conversions) in integer code: one call, one
return, no branch in the usual case that Emu68 guesses wrong, and nothing a
68020 to 68060 does not have in hardware. A program that links NovaMesa before
`-lm` gets them for all of its code, FitzQuake's own included; that is where
the library already stands in the link line. With `-mhard-float` the file is
empty. Bit for bit what the FPU gives: `test/hostbench/sftest.c` compares
every routine with the PC's floats, 485 million results without a difference.
Run it after any change there. They would serve the owner's other ports as
they are; the file needs nothing of Mesa's.

**Conversions on the float's bits** (`mmath.h`: `nova_round_scaled()`,
`nova_floor_fixed()`, `nova_scale()`). `FloatToFixed` was four float
operations and is now a shift of the mantissa in line; `IROUND`, `IFLOOR`,
`ICEIL` and `FixedToFloat` likewise. `dualtex_world_span()` takes its texture
coordinates to fixed point that way, takes the whole repeats off as integers,
and `dualtex_run_shift()` has its error bound worked out per triangle.

Modelled as a software float build, demo1 frames 60 to 62: 340 ms a frame
before the eighth round, 262 after it, 197 with `softfloat.c`, 136 with the
conversions. demo1 frames 300 to 305: 210, 146 and, with both, 67.

Not quite identical this time: coordinates are rounded down where the cast
used to round towards zero, 1/2048 of a texel for a negative one. With the
old rounding put back `btest.sh` finds no difference, so that is all of it.
In 40 images of FitzQuake's demo2 and demo3 it changes 0.003% of the pixels.

Checked with the owner's compiler too: `bench` built with
`m68k-amigaos-gcc 13.3 -m68060 -noixemul`, NovaMesa as a library, run under
vamos (`pip install amitools greenlet machine68k`), old and new: the same
checksums in all 30 configurations, and the same as on a PC. The toolchain is
the release `toolchain-gcc13.3-20261220` of NovaCoderX/DOSBox. (`-m68060` must
stay off the *link* line, as it is in the owner's makefiles: with it that
toolchain links maths functions that return in fp0 to code that looks in d0,
and `sqrt(2)` is 0.)

## Tenth round: set-up and vertices in integers (done)

What still made float calls was counted (`CALLS=`, `test/emu68model/`): 1.09
million a frame, a third in the world's spans, a third in triangle set-up, a
third in the vertices. Now 48,000, over half of them FitzQuake's own.

- **`s_tritemp.h`**: edges, area and the gradients of depth, colours and
  integer texture coordinates, for *all* triangle functions. They have to share
  it: drawing a surface again in another state needs the very same depths.
  Fog is set up only if it is on. Float texture coordinates (the general paths)
  have their old set-up, from variables only filled in if `floats`. The step
  from line to line is picked with a mask, not a branch.
- **`dualtex_world_span()` and `dualtex_span()`**: five integers below 2^28,
  scaled for the triangle (`dualtex_scales()`), an integer reciprocal, mip level
  and run length without floats. Both units need q = 1; projective texture
  coordinates go to `multitextured_triangle`.
- **Vertices** (only with `NOVA_SOFT_FLOAT`, which `mmath.h` sets in a software
  float build): a row of the transform is one sum of products, projection one
  reciprocal, the clip test compares bits.
- **Lines and points** take window coordinates to 1/2048 pixel before cutting
  them to pixels (`NOVA_PIXEL`). Whole coordinates in 2D are 99.99999 after the
  matrices as often as not, and 2% of them used to land a pixel off.

Modelled as software float, all rounds since the eighth:

| ms a frame | before | 8th | 9th | 10th |
|---|---|---|---|---|
| demo1, frames 300 to 305 | 210 | 146 | 67 | **19.7** |
| demo1, frames 60 to 62 | 340 | 262 | 136 | **38.1** |

(The last with two small changes in FitzQuake's `r_alias.c`.)

**Quality.** Not byte-identical to the floats. The arithmetic is closer to
exact (against doubles, the worst texture position in `bench` was off by
14.5/2048 texel and is now by 5.7), but that does not show: what misplaces
texels is the vertices' rounding to 1/16 pixel and the 16-pixel runs, which
both versions share. So vertices are now rounded to the nearest 1/16 instead of
cut to it (`snapHalf`, `s_tritemp.h`), at no cost. Against a reference that
works out every texel in doubles from unrounded vertices, every 11th frame of
three demos, 3D view:

| off by more than 8 levels | demo1 | demo2 | demo3 | odd pixels, all three |
|---|---|---|---|---|
| original library | 1.41% | 1.04% | 2.08% | 359 |
| this round, vertices cut | 1.42% | 1.04% | 2.09% | 383 |
| this round, vertices to nearest | **0.87%** | **0.71%** | **1.51%** | **222** |

(An odd pixel is unlike anything within two pixels of it in the reference.)
Pixels nothing is drawn to, found by comparing runs with `gl_clear` 0 and 1:
17 before, 15 now.

**Judge a change to the texturing against exact positions, not against the
previous build.** A row of wrong pixels in demo3 looked like a fault of the new
code because the old one happened to get that row right; in other places it was
the other way round. `test/hostbench/exact/exact.sh` builds the reference (a copy
of the library with `SUB_PIXEL_BITS` 11 and, in the two-unit span function, `s`
and `t` of each pixel from the plane through the triangle's `win` and
`texcoord`) and does the scoring.

Tried and dropped: keeping a triangle's texture coordinates 1/128 texel inside
of their own range, so that a pixel centre exactly on the edge of a surface
cannot wrap round to the texture's opposite border. It does that (a test of
such quads went from 1 wrong pixel in 100 to 1 in 100,000, the original library
being as bad as this one), but in the demos it changed nothing for the better
and took 0.3 to 0.6 ms.

**Checked**: `fixtest.c` (the arithmetic against doubles); `btest.sh`, now over
1152 combinations, with the address and overflow sanitizers; `lines`; `bench`
built with the owner's compiler and run under vamos draws the same as on a PC
in all 48 configurations, so nothing depends on byte order. **Not yet timed on
a PiStorm.**

Gotchas:

- `NOVA_SOFT_FLOAT` can be defined on a PC (`CFLAGS="-DNOVA_SOFT_FLOAT=1
  -DUSE_IEEE"`), and should be for tests: the vertex code is not used otherwise.
- Sums that always round down turn 100 into 99.99999. `nova_align()` rounds,
  for that reason only.
- Shift counts depend on the triangle and can be negative for slivers;
  `nova_shift()` gives 0 when a gradient does not fit.

What is left, demo1 frames 60 to 62: the world's triangles 29% (pixels, evenly
spread), vertices 18%, model triangles 12%, then a long tail.

## softfloat.c with the FPU inside, and in other programs (done)

`+ - * /` and int to float in `src/amiga/softfloat.c` now have the FPU do the
work, if exec says there is one (`AttnFlags`, looked at once): test, branch,
three instructions, return. The integer code from the ninth round is what runs
without an FPU. **This is not `-mhard-float`**: flags, calls and return values
are as before, so it links with anything built the usual way, and
`mathieeesingbas.library` uses the FPU too. `-DNOVA_SOFTFLOAT_INTEGER` leaves it
out; `-m68000` builds never have it. Only instructions that a 68881 to a 68060
all have; float to int stays integer, because the 68040 has no `fintrz`.

Modelled, ms a frame, all with identical pictures:

| | libnix's routines | integer | FPU inside |
|---|---|---|---|
| AmiQuake_RTG demo1, 320x240, frames 100 to 109 | 50.3 | 33.9 | **24.1** |
| FitzQuake demo1, frames 300 to 305 | | 19.7 | **17.9** |
| FitzQuake demo1, frames 60 to 62 | | 38.1 | **35.7** |

The owner may put the file in their SDL libraries, for all their ports. Tried
with their toolchain: it works in an archive that stands before `-lm`, and
NovaMesa and SDL can both have it, the first one wins. That holds because each
copy is one object with the same functions. **Doubles, if ever, go in a file of
their own**: with doubles in one library's copy and not in the other's the link
fails with duplicate symbols.

Doubles were prototyped and left out: 0.2 ms of AmiQuake's frame. In integer
code add and multiply are slower than libnix's (about 250 ns against 145 in the
model; no 64-bit multiply on a 68060), conversions and compares faster; with
the FPU inside all are about 60 ns.

Checked: `sftest.c`, on a PC (integer code, 182 million results) and as 68k
code under qemu (FPU against integer, 67 million), no difference; `bench` built
with the owner's compiler, under vamos with an FPU and without, the same as on a
PC in all 48 configurations. gcc's own hard float code is no reference for
denormals: `fsmul` and the store each round. **Not yet timed on a PiStorm.**

## Ideas not done yet

- **More of the vertex side**: `interp_color_multitex` and `clip_tri_4`
  (clipped triangles) and `matmul4` make most of NovaMesa's remaining 20,000
  float calls a frame; 1 to 2 ms in the model.
- **Direct blended lines and points in the driver.** Flat blended triangles
  are done (fifth round). Blended lines and points, and smooth shaded blended
  triangles, still go through swrast's generic functions and span pipeline
  first. Only worth it for an application that draws a lot of them; none of
  the known ones do.
- **Wide lines** (`glLineWidth` > 1) go through the general path.
- **Widen the dualtex path further**: `GL_MODULATE` on unit 0 with a
  modulating unit 1, `GL_ADD` on unit 1. (`GL_DECAL` on unit 1 is done.)
- **Hand-written 68k for the lightmap loop** (`DUALTEX_LOOP_LMCELL`), now
  that there is evidence for it: in the model its gcc output is about 58
  instructions a pixel with many spills, plus about 200 for each new
  lightmap texel (one pixel in five), and that is a quarter of a FitzQuake
  frame. AmiDuke's image enhancer went from 149 to 56 instructions a pixel
  this way. Check the model against the PiStorm first (sixth round).
- **Per-span and per-sub-span branches** that the model shows dispatching:
  the multitexture loops in `s_tritemp.h` run over all `MaxTextureUnits` and
  test each unit (lines 1186, 1322, 1375: two or three wrong guesses per
  scanline); the mip level search in `dualtex_span`; `span_hidden`;
  `write_textured_span`'s call through a pointer.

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
- Sharing the perspective divide between the two units in `dualtex_span` when
  their `q` is identical (it nearly always is).


- Nothing it draws by default is on the general float paths any more.

G-WARS, for contrast, uses only unblended 2D lines, points and a few quads
with no depth test or textures (see the third round above).
