# Plan: vectors on the GPU, blur only where needed (handoff, 01/12/2026)

Status: **plan only, nothing built.** Branch `ccr-47095d5d-b2r5v9` (off
`release/2.0.9`, libass = mpvNova-libass `6a7c6c9` + `hybrid.patch`).

The idea being tested:

> blur isn't the important thing, cpu can do blur too, but vectors are a gpu
> thing and gpu is very good at that. i stopped blurring everywhere, only on
> needed places.

## 1. History: the GPU blur we already tried (24–27/10/2026, removed)

Branch `feat/libass-perf` (also in `nuvio-libass-gpu-blur.zip`):

| Commit | What |
|---|---|
| `7ed6294b2` | libass 0005 "deferred blur": gaussian-blurred composites (no `\be`, no vector clip) come back sharp + a recipe (sigma², outline fix, shadow shift); `src/assgpublur.c` blurs on the GL thread (downsample, 2-pass gaussian in R16F, final fix+shift pass). CPU fallback `ass_nv_defer_apply` rebuilt the exact picture. |
| `232cf7838` | Only big blurs (>= 64k px) on GPU, texture reserve, one pass less, pre-blur of queued frames. |
| `75f5ebbde`, `b14428244` | Own GPU blur thread (`agbfio.c`: 2nd EGL context shared with the UI, `glWaitSync`), UI never waits. |
| `b6595517e` | Auto = GPU for blurs >= 64k px. A "busy scenes only" switch made libass redraw everything at once (51 ms vs 15–25 ms). |
| `7c72cdf7e` | **Removed.** On the S95C the CPU blur (NEON + 3 blur threads) beat it in every logged run: faster renders, smaller worst frame, more app frames, less RAM. |

Why it lost (from the commit logs):
- The sharp bitmap still had to be **uploaded** (same size, padded), then
  several passes, texture creation: driver CPU time on the UI thread was
  1.1–2.1 s per 10 s (25/10 log). The own thread hid the wait, not the cost.
- GPU RAM for caches/reserve on a TV with little RAM.
- After NEON + threads, libass itself was only 4–14 ms per busy frame on the
  S95C; the big costs were **around** libass: CPU merge of busy frames and
  texture uploads on the GL thread (73–96 ms draw before the fix), a 1-core
  cpuset on Tizen 4/5, identical layers rasterised again every frame.

Lesson for this plan: a GPU path only wins if it **removes uploads**, not if it
adds passes on top of the same upload. Vectors can do that (a few KB of
geometry instead of a bitmap); blur on the GPU could not.

## 2. Where libass time goes now (measured 01/12/2026)

callgrind, collection only inside `ass_render_frame`, 1 thread, new hybrid
(+ the 3-line moving-clip fix, see section 6), x86_64 with its AVX2 engine.
Share of instructions by kind of work:

| Track | vectors (outline -> coverage) | blur | composite / vector clip | rest |
|---|---|---|---|---|
| heavy (signs + clip + karaoke + dialogue) | **52 %** (EDGES=1: 46 %) | 29 % | 3 % | 16 % |
| signs (moving blurred signs) | **55 %** (49 %) | 20 % | 5 % | 20 % |
| karaoke | **58 %** (45 %) | 10 % | 1 % | 31 % |
| clipwipe (blurred drawing under moving `\clip`) | 33 % | 13 % | **49 %** | 5 % |
| fx (karaoke template, ~200 events) | 26 % | 27 % | 2 % | 45 % (parse, cache) |
| blur.ass sample | 15 % | 15 % | 34 % | 36 % |

"vectors" = `ass_rasterizer_*`, `polyline_split_*`, `add_quadratic_split`,
`segment_*`, tile fills, outline transforms/strokes. "composite" is mostly
`blend_vector_clip` / bitmap add-sub-mul.

So on heavy sign scenes the rasterizer is about 2x the blur, and on clipped
signs the vector-clip blend is the biggest single cost. That supports the idea.
**Caveat:** these are x86 instruction shares from synthetic tracks. Step 0
must confirm on armv7 (TV and Android) and on real fansub openings before
any build work.

## 3. What "vectors on the GPU" means here

Three separate targets, in order of expected value per effort:

### A. Vector clips on the GPU (`\clip(m ...)`, `\iclip(m ...)`)
libass returns the **unclipped** images of the event plus the clip outline;
the app draws the outline into the stencil buffer and draws the images with a
stencil test. Removes `blend_vector_clip` (49 % on clipwipe) and lets the
unclipped bitmap be cached across frames when the clip moves (wipes and
reveals become: one cached bitmap + a new clip polygon each frame, a few
hundred bytes). Same "deferred + recipe + CPU fallback" pattern as the old
0005 patch, so verify.c can keep checking the CPU fallback byte for byte.

### B. Unblurred drawings (`\p` shapes without `\blur`/`\be`) on the GPU
libass returns the flattened polygon (it already builds one for the
rasterizer) + fill rule + colour + `ass_nv_image_key`, no bitmap. The app fills
it with stencil-then-cover. Large flat typesetting shapes stop costing a
rasterize + an upload every time they change (move, `\t` scale, `\fr`).

### C. Small blur as an edge feather, real gaussian only where needed
("only on needed places"). For drawings/outlines with a small blur
(`\blur` <~ 1.5, `\be1`), draw the vector on the GPU with an analytic feathered
edge (coverage ramp ~ sigma) instead of a real gaussian. Big blurs (glows,
soft shadows) stay on the CPU gaussian, which already wins (section 1). This is
an approximation: output changes, so it belongs only in Performance mode,
like `LIBASS_EXPERIMENTAL_EDGES=1`.

Glyph text stays on the CPU path (libass caches glyph bitmaps well; shaping,
hinting and fonts stay in libass).

## 4. Constraints

- **GLES2 baseline** everywhere (`src/gl_compat.h`: Tizen, webOS, Android,
  the WebGL .wgt). Stencil-then-cover works in GLES2 (stencil renderbuffer
  `GL_STENCIL_INDEX8`, needs a stencil attachment on our ASS target/FBO).
  Anti-aliasing without MSAA: supersample the stencil pass (2x2) or a
  coverage/feather shader on the cover pass. No compute, no R16F guarantee.
- **Not bit-exact.** GPU coverage differs from libass's exact rasterizer by a
  few levels on edges. Exact mode (`EDGES=0`, what arm64/Tizen 6+ use) must
  stay the CPU path; GPU vectors only behind Performance mode / slow-TV rules
  (Android armv7, Tizen 4/5), with a per-scene fallback.
- **Split render (0004)** and `ass_nv_image_key` ordering must hold: GPU
  items get the same stacking key as the bitmap they replace.
- **Event cache (6a7c6c9)**: deferred items must be part of the cached
  EventImages (or bypass the cache) and the defer mode must go into the look,
  same as the other `nv_*` settings (see `hybrid.patch`, `update_look`).
- **Upload/driver CPU on the UI thread** is the metric that killed the GPU
  blur: measure GL-thread CPU per frame, not only libass ms.
- RAM: no texture pools for this; stencil + a VBO ring only.

## 5. Steps

**Step 0 — confirm on real hardware and real files (no app changes; 1–2 days)**
1. Profile the armv7 hybrid with the same callgrind bucketing (qemu-arm is
   fine for instruction shares) and on device with the existing stage timers
   (`assperf`) on: S95C (Tizen 9), a Tizen 4/5 TV, an Android armv7 TV.
2. Corpus: the openings mpvNova benches ([FLE] Apothecary S02E02, [FLE]
   Wistoria S01E02, [Kawatare] Fate/strange Fake S01E02) plus 3–5 heavy
   fansub signs files from the owner. Count per frame: pixels and ms from
   (a) glyphs, (b) drawings without blur, (c) drawings with small blur,
   (d) big blur, (e) vector clips. Add a debug-only `ass_nv_stats` counter in
   `hybrid.patch` behind `#ifdef ASS_NV_STATS` (not shipped).
3. Also time the GL thread: upload bytes and ms per frame for (b)–(e).

**Go / no-go:** go only if, on the armv7 targets, (b)+(e) [+ (c) for
Performance mode] are >= 30 % of libass time **or** >= 30 % of uploaded bytes
in heavy scenes. Otherwise stop and write the numbers down here.

**Step 1 — GPU vector clips (target A), prototype on the host**
- libass side (`hybrid.patch`, new `ass_nv_set_defer_clip(renderer, on)`):
  events with a vector clip return unclipped images flagged in
  `ASS_ImagePriv` + `ass_nv_image_clip(img, &points, &n, &inverse)`;
  `ass_nv_clip_apply(img, ...)` = the CPU result for fallback/verify.
- app side (`src/assrender.c`): stencil pass for the clip polygon, cover with
  the image, both inside the existing ASS draw batch; fallback to the CPU
  apply when the context has no stencil.
- Checks: verify.c — `ass_nv_clip_apply` == normal render, byte for byte, all
  samples; host GL test (ANGLE/Mesa like `tests/ass_matriz.sh`) — GPU result
  vs CPU within 1–2 levels; bench clipwipe.
- On device: S95C and the armv7 Android TV, heavy clipped scenes; compare
  libass ms, GL-thread ms, worst frame, RAM, app fps against CPU-only.

**Step 2 — unblurred drawings (target B)**, same pattern
(`ass_nv_set_defer_drawing`, polygon + fill rule + colour + key).

**Step 3 — feathered small blur (target C)**, Performance mode only, with an
A/B toggle in the test panel; owner judges the look on the TV.

Kill criteria at every step (what removed the GPU blur): if on the S95C or
the armv7 Android TV the GPU path is not better on worst frame **and** app fps
**and** RAM in the logged heavy scenes, remove it and record why here.

## 6. Open items from the 6a7c6c9 update (same branch)

- Performance mode slowdown in upstream `5583460` (moving clip re-blurs a
  big shape every frame). A 3-line fix (`composite_clip_moving` also for
  "giant" runs with a vector clip) brings all 8 tracks with 4 threads,
  EDGES=1, from 2688 to 992 ms (2.0.9: 1115), frames identical to upstream,
  verify.c and nvcache.c pass. **Not in `hybrid.patch` yet** (owner asked for
  no extra patches) — waiting for the owner's OK. Report it upstream too.
- The "threads slower" result only happens with `LIBASS_RENDER_THREADS`
  unset; the app always sets it (`assrender_fios_ambiente`), so it does not
  apply to Nuvio.
- Real-ARM timings: run `libass-bench.yml` (workflow_dispatch) on this
  branch; `build-tpk.yml` is also dispatch-only for non-master branches.

## 7. Where things are

- Old GPU blur code: `git show 8e078d713:src/assgpublur.c` (and `.h`),
  `git show b14428244:src/agbfio.c`, patch `0005-deferred-blur.patch` at
  `7ed6294b2`/`232cf7838` under `tools/tpk/libass-nv/patches/`.
- Reusable from it: GL state save/restore per batch, timer queries
  (`GL_EXT_disjoint_timer_query`), the shared-context thread, the
  defer-recipe + CPU-fallback + verify.c pattern.
- Profiling: build libass with `-O2 -g -fno-inline`, run
  `valgrind --tool=callgrind --toggle-collect=ass_render_frame` on
  `bench/bench` with `LIBASS_RENDER_THREADS=1`, bucket the
  `callgrind_annotate --auto=no` output by function name (asm symbols via
  `nm -n`).
