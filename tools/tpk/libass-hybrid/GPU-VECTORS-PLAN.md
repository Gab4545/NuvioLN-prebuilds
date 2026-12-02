# Plan: vectors on the GPU, blur only where needed (handoff, 02/12/2026)

Status (02/12/2026, after log 16): GPU subtitles removed (log 8); atlas
fixed On and Every frame fixed Auto (log 9); picture sync 171/203 (log 12);
render modes make no difference on Fate (logs 10-11); Keep lines and the
fast copy + key fixed On (logs 13-15); Block copy fixed On (log 16). The
owner stops tuning libass here ("I dont think we can improve libass
further"). Open: subtitle lines missing on the first pass after a seek into
a dense part (the windowed download falls behind; see log 16). Branch
`ccr-47095d5d-b2r5v9`.

## 0. Handoff (02/12/2026)

### Log 16: Block copy -> fixed On; the first pass after a seek misses lines
- Fate OP, heavy part (~1,100-1,300 lines on screen): copy 6.8 ms a frame
  Off vs ~5.7 On (4.6-6.6), 37-44 fps Off vs 42-48 On; light parts equal
  (~2.9 ms). Blocks alive up to 33 (8.3 MB, peak 42); the app's RSS the same
  330-350 MB both ways. Owner: a little smoother -> row removed, fixed On
  (`ASS_NOVO`); the saved key `bloco_imagens` is ignored.
- Kaguya phone scene (1330-1352 s): render avg 6.7 ms (max 36), new lines
  6 ms late on average (max 39), 50-60 fps.
- Missing text in the Fate OP was NOT Block copy: the track (89,808 blocks)
  is downloaded only around the playhead, and libass's event count kept
  growing pass after pass (15,534 -> 59,047) until the 4th seek back to
  2:10; the 5th pass (Block copy On again) drew the same line counts as the
  Off pass. The first seek back also cut the parked body from 12.4 MB to
  1.7 MB (3,343 blocks for 126-157 s). Next: on a seek into a dense part,
  fetch ~30 s ahead before drawing, or fetch the OP early from the chapters.

### Logs 13-15: Keep lines and Fast copy -> fixed On; Block copy row (log 16)
- Log 13 (Fate OP): Keep lines took scan-snap ~3 -> ~1.5 ms, but
  scan-signs rose by about the same, so scan stayed ~5.4 ms (likely memory
  bound on the TV). Fast copy: no change on Fate.
- Log 14 (Kaguya): each copied image ~10-15 % cheaper with Fast copy (near
  noise).
- Log 15: the keys step 0.3-0.5 ms Off vs 0.0 On. Both rows removed, fixed
  On (`ASS_NOVO`); their saved keys `snap_parcial` / `copia_rapida` are
  ignored. PC pictures were identical with both (Fate, Kaguya, Apothecary).
- New row **Block copy** (`bloco_imagens`, `AP_BLOCO`, Style column, Off by
  default, live): new images of a frame are cut from shared 256 KB blocks
  instead of one malloc each (images > 16 KB, or past 48 MB of blocks, keep
  their own malloc). Each image holds a reference on its block; the block is
  freed when its last image goes. `[ass] 10s switches` shows blocks alive /
  MB / peak and images in / outside blocks. PC (`step0/lod/0212c`): Fate
  copy 0.4 -> 0.3-0.4 ms, 8-9 blocks alive (~2 MB, peak ~50); pictures
  identical (`px_c.sh`, 0/255); ASan clean on Fate and Kaguya; atlas check
  0 mismatches. Downside to watch: one long-lived image keeps its whole
  256 KB block alive (free RAM on the log).
Log 16: Fate OP 2:00-3:05 with Block copy Off / On, ~30 s each; read
`[ass] cost` copy= and `10s switches` blocks alive / free RAM. Keep it only
if copy drops clearly with no RAM growth; else remove the row.

### Log 12 (build of e8f190bde): where Fate's frame goes -> two switches
Fate OP once settled (~1,230 lines on screen), ms a frame: libassA 25-27,
copy 5-6, scan 5.4 (scan-signs ~2, scan-snap ~3.3); render 37-39 vs 41.7 a
frame at 24 fps; 205/224 and 216/226 new pictures one frame apart. The first
10 s after the jump in: worst 381 ms (fonts, ~10 k lines read). Kaguya and
Apothecary fine (render 2-10 ms). Owner: picture sync 171/203 good -> busy
default 208 -> 203.
Cleanup: the six fixed switches (`indice_rapido`, `reuso`,
`contorno_simples`, `arestas`, `todo_quadro`, `atlas`) are gone from
assperf; their reads are `ASS_NOVO` (1 on the .tpk, 0 elsewhere, as they
were). The flatten / per-image fallback stays (GL without the batched draw).
New rows (Style column, Off by default, live; `[ass] 10s switches`):
- **Keep lines** (`snap_parcial`): a line the last snapshot took as it was
  keeps its copy, animate flag and libass render_priv (no signature lookup,
  no Text scan). PC (step0/lod/0212c, `ab_c.sh`): Fate 150-170 s keeps 96 %
  of lines (292 k kept, 12 k new, 275 rigid-able), scan-snap 0.5 -> 0.2 ms,
  libassA 2.1 -> 1.8 ms. Pictures identical (`px_c.sh`: Fate, Kaguya 22:03,
  Apothecary; 0/255 difference).
- **Fast copy** (`copia_rapida`): new images copied and keyed in one pass
  with a two-lane 32-bit murmur3 key (the old key does a 64-bit multiply per
  4 bytes, slow on ARMv7). No change on x86, as expected; the TV decides.
Next log: Fate OP 2:00-3:05 with the rows Off / Keep lines / both, ~30 s
each; read `[ass] cost` (scan-snap, libassA, copy) and `10s switches`.

### Logs 10-11 (build 2 Dec 00:18, atlas + Every frame fixed): render modes
- Fate OP, same stretches (109.9-155 s, 156-199 s): High / Medium / Low auto
  are the same: libassA 18-27 ms, render 28-41 ms in all three (Low draws
  text at 50 % and saves nothing). Fate's cost is per line (~1,000-1,270
  active lines: parse/layout), not pixels. Keep High auto; no row change.
- Fate: free RAM 219-251 MB (High), 284-310 (Low/Medium); TV 311-358 % busy.
- Kaguya 22:12 after a seek: UI 21-27 fps for ~30 s, but TV busy 397 % with
  the app at 69 % (nv-assrender 23 %): the TV itself (seek, position query
  avg 73 ms / max 774 ms), not the subtitles. Rest of Kaguya 56-60 fps.
- Apothecary OP (40-77 s): every picture on time (224-234 of ~240 one-frame
  steps), render 20-29 ms, UI 48-58 fps.
- scan:signs / scan:snap were masked by logrede.c ("word:...=" looks like a
  URL scheme): renamed scan-signs / scan-snap.
Kept on purpose: the CPU flatten and per-image path, the fallback when a TV's
GL lacks the batched draw (only the S95C has run the atlas so far).

### Log 9 (same 1 Dec 22:00 build, GPU off): Texture atlas On vs Off -> fixed On
Fate/strange Fake OP (equal libass load, libassA 27 ms): atlas On render
40-41 ms, flat 0, picture steps of 2+ frames 17-22 per 10 s; Off 51-53 ms, flat
10 ms, 49-53 such steps, "newest only". Apothecary (from 1:55): On 24-25 ms, Off
31-32 ms (flat 7.5-8). Cost: GL draw ~2 ms more a frame (5-5.8 vs 2.4-3.1),
app fps unchanged; free RAM 270-430 MB both. No missing images (the
missing textures of log 8 were GPU mode only). Fate OP has NO spare CPU:
TV 341-375 % of 400, nv-assrender 121-137 % -> two frame workers dropped.
Done after log 9: atlas fixed On and Every frame fixed Auto (`AP_ATLAS`,
`AP_QUADROS` {1,1,1}; both Style rows + labels
removed; a saved 0 reads as 1). Fate `scan` 6-8 ms: PC callgrind (Fate OP
150-156 s) puts the snapshot at ~5 % of libass's instructions, spread over
~1,100 lines (sig lookups, event copies), no hot spot; caching the per-line
animate check gained 0 on the PC and was not kept. The cost line now shows
`scan:signs` and `scan:snap` so the TV says which part it is.
Next log: Fate OP 2:00-3:05 in High / Medium / Low auto (no code), Kaguya
22:00-22:30, Apothecary OP; check picture sync defaults 171/203 by eye.
Cleanup after that log: the CPU flatten and atlas-off branches (now only the
fallback when GL batching is missing), `gfx_lote` weak stubs if unused.

### Log 8 (02/12 late build on the S95C): GPU subtitles KILLED
Owner: "GPU was horrible" -> removed (kill criteria met). Every track in log 8
ran GPU On (no Off run in the same build), but the numbers decide it:
- Kaguya 22:12+: 1,076-1,385 new distance fields per 10 s = 1.9-2.3 s of
  worker time (~1.8 ms a field on the TV vs ~0.15 ms on the PC); `copy`
  23 ms avg / 183 max a frame, render avg 25-33 ms (max 338), app 30-41 fps;
  field cache pinned at its 6 MB cap. CPU builds render Kaguya in 3-11 ms.
  Cause: `sdf_fazer` brute force (every texel within up to 24 texels of every
  segment, a divide each).
- Apothecary OP: one run per glyph, ~400 masks a picture (96 k / 10 s); GL
  mask pass 1.0-1.3 s per 10 s (~5.4 ms a picture), subtitle draw 4.5-5.7 ms
  a GL frame, main thread 30 -> 60-66 %, UI 45-53 fps; libass still 8-12 ms.
- Fate-like file: 0 GPU runs (big glows). Free RAM fine (300-350 MB).
Possible fixes (raster + linear distance transform; one mask per run) were
judged not worth it against a CPU path already at 3-11 ms. Removed: libass
`ass_nv_set_gpu_shapes`/`ass_nv_image_gpu` (hybrid.patch back to the atlas
commit's), worker fields, GL mask pass (`gfx_mascara_*`), the Settings row
`legendaGpuLocal` (29 languages) and `AP_GPU` (`gpu_legendas` in assperf.txt
is ignored). Kept: texture atlas, carried line set (`ass_idx_candidatos`).
Same change: picture sync defaults 170/150 -> **171 normal / 208 busy**
(owner's S95C values from log 8; `legimagem.c`). A saved value still wins.



### NEW AGENT: start here (handoff 02/12 late, safe point)
State: everything committed and pushed on `ccr-47095d5d-b2r5v9` (head
`9b78ce726` + this note). Build TPK run 46752752754 (NuvioTpk only) was
started for it; check `gh run list --repo Namer03/NuvioLN-prebuilds
--workflow build-tpk.yml --branch ccr-47095d5d-b2r5v9` (gh is at
`C:\Program Files\GitHub CLI\gh.exe`; Git Bash has no gh). If it failed,
read its log, fix, push, re-dispatch with `-f pacotes="NuvioTpk"`.
Next: wait for the owner's TV log of that build, then compare GPU subtitles
On vs Off (Kaguya 22:00-22:30, Apothecary OP, Fate OP) by the lines listed
below; kill criteria at the end of this section. Do not start new features
before that log.
Rules: commits author+committer `Namer03 <namer03ira@gmail.com>`, NO
Co-Authored-By trailer; owner tests only via builds (one build with every
option); GPU/CPU never switches mid-file; watch free RAM.
How to work on the PC (Docker image `libass-step0b`, volume `step0work`):
- harness `...\tizennuvio\step0\lod\0212at\` (README.txt): `ab3.sh`,
  `run_at.sh <corpus> <start> <secs> <atlas> gpu_legendas=0|1`, SLOW_MS=0
  for real speed; GPUWORK/NOROOM/CHECK lines; `DUMP_AT` + `cmp_ppm.py` for
  CPU-vs-GPU pictures; `gpu1.c` one-line libass test.
- libass edits: `step0\h1edit\libass` -> `libass_h1edit.sh` (rebuilds
  `/work/prefix`, writes `h1edit\hybrid.patch`) -> copy to
  `tools/tpk/libass-hybrid/hybrid.patch`; check with `step0\verify.sh`.
- app tests: `step0\run_tests.sh`; `tests/gfx_lote.sh` (Mesa softpipe).
- The PC never measures GPU time (no GPU in Docker, mask pass emulated on
  the CPU) and x86 libass is ~3-10x faster than the S95C: PC numbers are
  relative only; the TV log decides.
What "GPU subtitles" draws: text and `\p` shapes with no or small blur.
libass sends their outlines + a matrix per glyph; the worker turns each
outline shape into a distance field once; the GPU draws fill and border
masks from those fields every new picture (any move/scale/rotate costs no
CPU raster). Big glows (`\blur` > ~1.5) and vector clips stay CPU bitmaps.

### TV build of 02/12 late
What to test on the S95C (Kaguya 22:00-22:30, Apothecary OP, Fate OP), all in
one build:
- **Settings > Language and subtitles > Legendas na GPU / GPU subtitles**
  (off by default, `.tpk` only, local). Decided when a track starts: change
  it, then pick the subtitle again (or open the episode again). Log:
  `[ass] gpu subtitles: this TV can|cannot ...` once, `[ass] gpu subtitles:
  GPU|CPU for this track (why)` per track, `[ass] 10s gpu: track=... |
  worker: runs, glyphs, new distance fields (KB, ms), field cache MB | GL:
  masks in N passes (quads, no room), ms (max) | mask pages N = MB`.
- **Subtitles > Style > Texture atlas** (On default): `[ass] 10s atlas:`.
  A GPU track keeps the atlas on whatever the row says.
- Owner's decisions this round: distance field per shape (optimization
  first); GPU/CPU fixed per track, **no mid-file flipping**; one build for
  everything. 2 frame workers NOT built (log 7: TV at 308-343 % of 400 in
  Fate with nv-assrender at 127-133 %: no core to give it; the atlas alone
  takes Fate's frame from ~45 to ~36 ms); offered for after this log.
Kill criteria as before: GPU On not better than Off on the S95C (worst frame,
app fps, render avg, free RAM) -> remove it and write down why.

**GPU subtitles, how (commit `1ad36e8ca`):**
- libass (`hybrid.patch`): `ass_nv_set_gpu_shapes` / `ass_nv_image_gpu`
  (`ASS_NvGpuRun`, `ASS_NvGpuGlyph` in ass.h). `nv_gpu_run_ok`: no vector
  clip, gaussian variance <= 1.62 px^2 and `\be` <= 2, BorderStyle 1, even
  border, 2D or a 3D tilt whose linearization (`nv_gpu_affine`, at the
  glyph's centre) moves no corner over 0.3 px (Apothecary's `\frx +-5`),
  run box <= `ASS_NV_GPU_BOX_MAX` 1000 px (a 2200 px `\move` line stays
  CPU). Such runs skip `get_bitmap_glyph` and the composite; their images
  keep every field, `bitmap` = offset in a virtual mask (never read), the
  run is refcounted by its images (`ASS_ImagePriv.nv_gpu`; clone, free).
  Split: pass 1 draws GPU runs whole, pass 2 skips them. Switch off =
  libass as before (verify.c, nvcache.c bit-identical, 1/4 threads, edges
  0/1). `LIBASS_NV_GPU_DEBUG=1` prints why the first 60 runs stay CPU.
- worker (`assrender.c`, "GPU SUBTITLES, worker side"): per glyph shape a
  signed distance field (texel <= 0.5 screen px, <= 256 texels, spread for
  border + 3 sigma, nonzero sign by scanline), cached by content hash (memo
  by libass pointer), 6 MB; rigid layer cache off on a GPU track.
- GL (`assrender.c` "GPU SUBTITLES, GL side", `gfx.c` `gfx_mascara_*`):
  fields go into the alpha atlas with the bitmaps (one placement); each
  run's mask (red fill, green border, saturating add like `add_bitmaps`) is
  drawn into an RGBA8 1024 page (3 sets in turn, 2 pages each at most); 4
  sub-samples per pixel when sharp (thin strokes), a logistic gaussian of
  variance + 1/12 when blurred; batch quad mode 0 alpha / 1 R / 2 G / 3
  `fix_outline`; shadow = same window at the shadow offset (subpixel via
  `subX/subY`). The mask pass runs inside the subtitle draw (an FBO switch
  mid-frame on Mali: watch `[ass] 10s gpu` GL ms and app fps).
- Per track: `legenda.c` passes the setting (AP_GPU) before every load and
  batch; `assrender.c` latches it when `assTrack` changes, with
  `assGpuCapaz` from `assrender_aplicar_invalidacao` (GL thread).
- PC (step0/lod/0212at `atstat` with a CPU emulation of the mask shader,
  SLOW_MS=0): Apothecary OP libass 1.8 -> 0.8 ms a frame, 106 k GPU images
  vs 53 k bitmaps; Kaguya 22:00 mostly GPU (117 vs 26 Mpx) but libass equal
  on x86 (0.4 -> 0.5 ms) and up to 1,422 new fields per 10 s (220 ms, 5.5 MB);
  Fate OP no GPU runs (big glows). Pictures vs libass (`cmp_ppm.py`, same
  frames): Kaguya 22:20 3 % of subtitle pixels off by > 16/255; Apothecary
  OP lyrics identical, flower vines a little fainter (mean 11-12/255).
  `tests/gfx_lote.sh` (Mesa softpipe): the mask shader links and a square's
  field gives its fill and 2 px border.
- Carried line set (`ass_idx_candidatos`): equal to the full walk every call
  (`-DASS_CAND_VERIFY`); PC scan 0.4-0.5 -> 0.4 ms (the cost is per active
  line in the snapshot, not the walk).
Not done / next: 2 frame workers (owner to decide after the log); mask pass
at frame start instead of mid-frame if the TV log shows the FBO switch
costs; per-shape field cost on Kaguya's animated signs if the worker suffers.

### Handoff, night
**Owner's request (02/12 night), in order:** (1) texture atlas + one batched
draw; (2) a real GPU mode on top: the GPU draws text and shapes with no/small
blur from their outlines, the CPU sends geometry, big glows stay CPU at
first; (3) an On/Off option in **Settings > Language and subtitles** (not a
Style row), fixed per track, logs why and stays CPU when the TV lacks the GL
feature; (4) no big free-RAM drops, log the atlas size; (5) PC numbers first
(step0 tools), then ONE build to compare GPU On/Off on Kaguya 22:00-22:30,
Apothecary OP, Fate OP; not better on the TV -> remove it like the October
blur. Still on the list: keep the on-screen line set between frames; two
frame workers for Fate. Owner also sent `nuvio-libass-gpu-blur.zip` (the
October attempt: `0003-nuvio-api-deferred-blur.patch`, `assgpublur.c`,
`agbfio.c`) as reference; "this time it's different" (geometry, not blur).

**Done: (1) atlas, commit `01230865f`** (author/committer Namer03, no trailer):
- `src/assrender.c`: pages of 1024x1024 `GL_ALPHA` (at most 16), shelves by
  bucketed height, entries keyed like `ass_tc_obter` (key, w, h), 1-texel edge
  copy around each image (linear filtering == `CLAMP_TO_EDGE` of its own
  texture). Many new images (> 6) = one band per page (one upload; few shelves
  with much empty width go up per shelf, packed tight: GLES2 has no
  `UNPACK_ROW_LENGTH`). A page is written only if no draw of the last
  `ASS_TC_RECICLA` GL frames read it (Mali copies a texture written while
  queued draws read it). Reclaim: once 8 pages exist, a page this frame shows
  under 1/4 of is emptied (its images of this frame go up again with the new
  ones), at most 2 a frame; free pages are reused before new ones (RAM).
  Images wider than a page / no room -> the old per-image textures (counted).
- Draw: per picture one `gfx_lote_carregar` (vertex buffer, skipped while
  picture/position/colour/state are unchanged) + one `gfx_lote_desenhar` per
  run of up to 8 pages (each quad carries its page slot); per-image textures
  end a run and draw between runs, so libass order holds.
- `src/gfx.c/.h`: `gfx_lote_*` (own program, highp UV, 8 samplers, own VBO +
  16-bit index buffer, restores the shared quad VBO/attrib 0, unbinds units
  1-7). Same colour rules as `gfx_rect(GFX_MARCA)`: group transform, interface
  scale, player brightness, HDR UI, group opacity, pending ambient/dynamic
  background flush, glass backdrop hash. Group rotation -> old path.
- Worker: with the atlas on, `ass_frame_flatten` returns 0 (no CPU flatten).
  The switch is read before the flattened-picture branch (else Fate never left
  the flatten); turning it on frees the flatten RGBA ring.
- Style row **"Texture atlas" (`AP_ATLAS`, On default, live)**; labels in all
  29 languages (`tools/idiomas.py` ok). `AP_GPU` (`gpu_legendas`, 0) is in
  `assperf` but nothing reads it yet.
- Log: `[ass] 10s atlas: on | pages N = X MB (peak) | new images (bands,
  single, KB up) found | batched draws (quads, vertex uploads), per-image (too
  big, no room) | page resets`.
- Weak "not available" `gfx_lote_*` in `assrender.c`: hand-stubbed tests keep
  the per-image path (all app libass tests pass as before).

**PC (step0/lod/0212at, `ab3.sh`, High auto, SLOW_MS 5, 30 s windows):**
| | Apothecary OP | Fate OP | Kaguya 22:00 |
|---|---|---|---|
| draws / UI frame, off -> on | 57 gfx_rect -> 1 | 1 (flattened) -> 1 | 19 -> 1.3 + 0.6 big |
| uploads / UI frame | 16.4 (446 KB) -> 0.4 (207 KB) | 0.4 (611 KB RGBA) -> 0.4 (148 KB) | 1.5 (79 KB) -> 0.3 (64 KB) |
| CPU flatten | 109-197 of ~230 frames -> 0 | 245/245 -> 0 | 153 -> 0 |
| texture memory peak | 14.9 -> 8.0 MB | 8.7 -> 14.2 MB (flatten ring; freed now) | 54 -> 16 MB |
Atlas texels == bitmaps for 1.24 M images (0 mismatches). Picture changes
and lateness identical on/off. `tests/gfx_lote.sh` (real GLES2, Mesa
**softpipe**): one batched call over 3 pages == one `gfx_rect` per image
within 1/255, also with a `gfx_rect` between two runs and with group opacity
+ player brightness. (llvmpipe differs by up to 25/255 on single pixels: it
draws `gfx_rect`'s simple MARCA shader on an 8-bit fast path; softpipe is the
reference.) What the PC cannot show: Mali driver time per upload/draw (the
reason for the atlas) and the ghosting rule -> TV log.
**Harness caveat found:** test builds of `assperf` never read `assperf.txt`,
so every earlier kagpipe/kagstat run with `NV_OPTS="escala=7;..."` ran at
the test default (escala 5 = Low auto). atstat sets options directly.

**Not done yet: (2)-(5), GPU mode.** Sized against libass (02/12 night):
the agreed design (5c / "Next" item 3) needs, per eligible run (no vector
clip, gaussian sigma^2 <= 1.62 or `\be` <= 2, 2D, BorderStyle 1, equal
x/y border): libass to skip `get_bitmap_glyph`'s two rasterizations
(`bitmap_cache` fill + `OUTLINE_BORDER` stroke) and the composite, and to
export per glyph the outline (`info->outline`), the matrix (`m2`, before
quantization) and the border width in shape units; images of such runs
point at a per-frame run descriptor (`ass_nv_image_gpu`), cropping (karaoke
`\kf`) kept as a window into the run mask. App: rasterize each run's
fill (R) and border (G) coverage on the GPU into RGBA8 atlas pages (an
off-screen pass before the frame's screen drawing), then draw through the
batch shader with a per-quad mode: alpha | R | G | `ass_fix_outline`
(`o > g ? o - g/2 : 0`); shadow = the same window at the shadow offset.
Two ways to get coverage on a Mali-G51, owner to pick:
- **Analytic edges (as agreed):** per outline segment an edge quad adding
  exact signed area into a half-float target (`EXT_color_buffer_half_float`),
  then a resolve. Exact AA, but fill = every edge's quad to the run's right
  edge: Apothecary's ~2,000-point glyphs ~ 100k+ fragments per glyph, ~25 M
  per picture -- too much for a G51 at 24 fps unless the cover part becomes a
  delta + horizontal prefix sum (log2(width) extra passes per picture).
- **Distance field per shape (recommended):** a signed distance field per
  glyph/drawing shape, made once on the worker (libass raster at a fixed size
  + distance transform) and kept in an SDF atlas; per frame the CPU sends one
  quad + matrix per glyph and the GPU evaluates fill = coverage(d), border =
  coverage(d - border) (libass strokes in shape space too), small blur /
  `\be` = a wider edge ramp (sigma^2 = 1/12 + blur variance). Animated
  scale/rotation/shear/position (Apothecary OP, Kaguya signs: "same shape
  rebuilt" 84-100 %, 5c) never re-rasterize. Costs: rounded sharp corners at
  low SDF resolution, not byte-exact (Performance-mode-like pixel error).
Either way it is several days of work; the atlas is its base and is worth a
TV log on its own first (Apothecary UI fps, Fate flatten gone, RAM).

### Handoff, evening (read first)
**Commit `99d43090b` (pushed 02/12 evening; author/committer `Namer03`, no
Co-Authored-By trailer):**
- `src/assperf.c/.h`: `AP_ARESTAS` = 1, `AP_CONTORNO` = 1 (1/8 px),
  `AP_INDICE_RAPIDO` = 1, `AP_REUSO` = 1, each `{key, 1, 1, 1}` (a saved
  other value is invalid -> the fixed one). Only `AP_QUADROS` (Every frame
  Auto/Off) is still a Style row.
- `src/faixas.c`: rows Edge mode, Simplify outlines, Fast event index, Reuse
  images removed; `src/idioma_*.h` (30 files): their four labels removed.
- `src/legimagem.c/.h` + `src/player.c` (`posLegenda`): picture sync glides
  60 ms/s between the light and busy values (`legimagem_ms_suave`); a
  setting change snaps; `legimagem_viradas` counts switches.
- `src/assrender.c`: `[ass] 10s timing:` line (picture steps 1/2/3/4+/back
  in video frames; new picture vs clock p50/p90/max; new lines p50/p90/max;
  busy sync switches + value). Edge-mode comment updated.
- `src/player.c`: `[relogio] jump ...` / `after jump +N s: TV x, at 1x y
  (+d ms)` for 5 s after any jump (the 22:13 early sign).
- This plan file.
Checked on these: app libass tests (`step0/run_tests.sh`; `ass_area`/
`ass_pisca` are macOS-only), `tools/idiomas.py`, `-DNV_TPK -Wall -Wextra` on
faixas/assperf/assrender/legimagem/player, harness prints the timing line.
**Not built for the TV yet.** Ask the owner whether to run Build TPK on it
now (one Kaguya log answers the glide/judder question) or after the atlas.

**Owner's view now (02/12 evening):** Kaguya still not smooth (moving signs
judder / dip a little) and signs a little late; busy picture sync went
205 -> 196/186 by eye; "smoother before" (log-3 build). Apothecary/Fate:
see logs 5-6 below. Owner wants the five-item list built (all of it).

**GPU: there is NO GPU subtitle path, now or in any build since 27/10.**
The only one ever built was the October GPU blur (section 1): it lost to
the CPU on the S95C in every logged run and was removed (`7c72cdf7e`). The
`AP_GPU_FORMAS` stub (d78db324b) never drew anything and its row/switch
were removed in `f8396f68f`. The owner believed a GPU path was in use and
"great without RAM spikes": correct that, do not claim otherwise. When it
is built it is a real option in **Settings > Language and subtitles**
(owner, 02/12 evening), latched per track, design in "Next" item 3.

**What the PC tests showed (02/12, details in the sections below):**
- Log-3 code vs now, Kaguya phone scene, lines 0.3 s early: new is never
  late (p99 30 ms), old up to 137 ms (p99): the stale-queued-frame idea is
  out. Subtitle path timing equal; UI equal on the TV.
- Picture sync switched light<->busy in one UI frame (35 ms clock step =
  one repeated/skipped picture); new build turns busy ~0.4 s later at
  22:14. Fixed by the glide; needs a TV log.
- Apothecary OP: UI 20-30 fps from GL work (100-150 texture uploads and
  ~250 `gfx_rect` draws per new picture). Fate OP: worker 37-67 ms/frame
  (scan ~7, libass A 16-29, copy 3-7, CPU flatten 6-10).
- Two frame workers help Fate, not Kaguya (Kaguya renders 3-11 ms/frame).

**Next, in order** (owner agreed to all):
1. TV log of this working tree (if the owner says build now): Kaguya
   21:50 -> 22:30 without seeking, then with one seek back; read `[ass] 10s
   timing` (steps 2+/back, new lines p90) and `[relogio] after jump`.
2. Keep the active line set between frames (Fate scan ~7 -> 1-2 ms):
   `ass_marcar_sinais_locked` (t-2 s..t+1 s) and the snapshot (t-2 s..t)
   each walk + qsort every frame; carry the set, add/remove by Start/End.
3. Subtitle texture atlas + one batched draw (own VBO, not `gfx_rect`),
   shelf-packed, keyed by `nv_key`/`chave`, aged out; replaces the CPU
   flatten for overloaded frames. Measure with `kagstat` (uploads/draws per
   UI frame); pixels must match the current path. Replace `ass_tc_obter`'s
   linear scan while there.
4. Two frame workers (Style row "Frame workers 1/2"): second renderer +
   worker on odd grid frames; one worker when a frame's collisions depend on
   the last (friend's `bfac9b6` idea); cap both caches, log RAM.
5. GPU shapes on top of the atlas, as the Settings > Language and subtitles
   option.
Then a TV build; owner A/Bs Kaguya, Apothecary OP, Fate OP.

**PC tools of 02/12** (copied from the session scratchpad):
`...\tizennuvio\step0\lod\0212\` + its `README.txt`: `kagab_*` (old vs new
build, per-line onset p50/p90/p99, picture sync modelling), `kagstat*`
(GL upload/draw counters), `kagseek_main.inc` (seek + per-picture print),
`gaps.py` (active events of a script window). Docker image `libass-step0b`,
volume `step0work`, corpus 1 = Fate, 3 = Apothecary, 4 = Kaguya.

### Owner's decisions (keep them)
- **Main goal: performance and smoothness on Kaguya-sama S03E02** (a real
  use case), not song lyrics. Their complaint: signs moving (the phone
  scene, ~22:00-22:30) are not smooth.
- **Options and toggles are cheaper than test builds**: put every candidate
  into ONE build as Subtitles > Style rows/levels (safe default), logged in
  `[ass] 10s switches: ...`, and let the owner A/B on the S95C from one log.
- **Pixel error is fine for a real speed gain** (the TV already draws blur at
  50 %). Small invisible changes are not a gain worth a row on their own.
- **The two passes (split sharp/soft) stay**: they add quality.
- **CPU flatten changes are out**: the owner tried merging busy frames on
  their side and it added delay.
- **GPU rendering**, when it exists, is a real setting under Settings >
  Subtitles (not a Style test row); the "Formas na GPU" stub row is removed.
  No GPU/CPU switching mid-file (latch per track); big-blur runs next to GPU
  runs follow a fixed rule per run.
- The idea is **vectors on the GPU, not blur** (5c): no/small-blur shapes
  **including glyph text**. Big glows are NOT decided CPU (that was an agent's
  suggestion; owner: "if you see it fit on GPU do it"); the October GPU blur
  lost on uploads (section 1), so a GPU glow must start from GPU-drawn shapes.
- **Commits: the owner only** (`Namer03 <namer03ira@gmail.com>` as author and
  committer, no Co-Authored-By trailer). The repo's local git config is set
  to that; the whole branch was rewritten to it on 02/12 (force-pushed).
- Owner can only send logs of builds (no device-side debugging); S95C only
  (QE65S95C, Tizen 9, Mali-G51, 1080p panel; no Tizen 4/5 TV now). Their
  logs: `C:\Users\namii\OneDrive\Desktop\nuvio-log_<n>.txt` (2 = before fixes
  1-2, 3 = with them).

### Done on the branch
| Commit | What |
|---|---|
| `95a0da7de`, `e751a5c96`, `878e1ca16` | libass hybrid on mpvNova `6a7c6c9`, this plan, moving-clip guard (section 6). |
| `d78db324b` | **Fast event index** (`AP_INDICE_RAPIDO`, default on): `ass_idx_incremental` in `src/assrender.c` matches survivors by (Text ptr, Start, ReadOrder), carries lengths/order, sorts only new events, merges. **Reuse images** (`AP_REUSO`, default on): refcounted frame bitmaps (`ass_buf_*`, `AssCpuImage.compart`), last-frame table by `ass_nv_image_id` (`ass_img_encher`, `ass_reuso_*`), rigid hits shared not copied, texture key kept in the buffer header. **GPU shapes switch** (`AP_GPU_FORMAS`, default off) + latch stub, no renderer yet. `hybrid.patch`: `ass_nv_image_id` (composite serial `nv_serial` + pixel address). Style rows `EST_INDICE/EST_REUSO/EST_GPU` in `src/faixas.c`. Test `[1b]` in `tests/ass_indice.c`. |
| `04348daa3` | The three labels in all 29 languages (`tools/idiomas.py` passes). First Build TPK run failed on `idioma.c`'s static asserts without this. |
| `740bf89e7` | Handoff of 01/12. The TV build of 01/12 12:42 (log 3) contained fixes 1-2. |
| `aaec61917` | **Fix 4, outline LOD** (5g): `hybrid.patch` `ass_nv_set_outline_lod` (mpvNova's outline simplification without the rest of edge mode). Apothecary OP 1.87x at 1/8 px, invisible. Plan 5f (log 3 vs log 2). |
| `f8396f68f` | **Style rows** (5h): `AP_QUADROS` Every frame (Auto/Off), `AP_CONTORNO` Simplify outlines (1/8 default, 1/4, 1/2, Off), `AP_ARESTAS` Edge mode (Off default, 1, 2; `hybrid.patch` `ass_nv_set_edges`), GPU stub row removed; labels in 29 languages. |
| `1777f03c4` | **Fix 6, smoothness** (5i): Every frame Auto renders >= 8 frames ahead (queue 4 -> 12), newest-only only when the average render > a video frame; an mkvass batch no longer restarts the queued frames from "now" (`assLoteDesde`); prune at most every 5 s. |
| `8c0301904` | **Fix 7, first embedded batch**: `ass_inc_base` fills the incremental state from the full load (was: whole track rebuilt under `assTrava`, 337-353 ms x86); a batch ends the stale "render only on changes" span (`assValidoAte`) at its earliest new line. |
| `928dc346a` | Commit IDs in this plan after the author rewrite. |

**Style rows on an ASS track now** (all live; defaults first):
Every frame **Auto**/Off · Simplify outlines **1/8 px**/1/4/1/2/Off · Edge
mode **Off**/1/2 · Fast event index **On**/Off · Reuse images **On**/Off.
Log lines to read: `[ass] 10s switches: fast index= reuse= simple outlines=
edges= every frame=`, `[ass] 10s tv: ... busy=N (now quiet|every frame|newest
only, render avg X ms) | ahead up to N ms`, `[ass] 10s: ... trocas=` (picture
changes per 10 s; 240 = every frame at 24 fps), `[ass] cost ...`.

Verified here (Docker, x86), on `8c0301904`: app libass tests `ass_indice`,
`ass_matriz`, `ass_trava_gl`, `ass_pasta_fontes`, `asssinais`,
`legenda_idle_ass`, `mkvass_alem_teto`, `tailandes_ass`,
`legenda_arabe_lotes`, `assperf_resolucao` pass (`ass_area`, `ass_pisca` are
macOS-only: fail on Linux before and after); libass `verify.c`/`nvcache.c`
pass (threads 1/4, edges 0/1); `ass_nv_set_outline_lod`/`ass_nv_set_edges`:
threads 1 == 4, switched mid-file == fresh; `assrender.c`/`faixas.c`/
`assperf.c` clean with `-DNV_TPK -Wall -Wextra`; patched libass builds for
armhf; `tools/idiomas.py` ok. Kaguya phone scene through the app's real path
(`step0/lod/kagpipe`, TV-speed renders): jumps of > 1 frame 30 (Off) -> 9
(full speed 7 = no-change frames), never late; embedded batches 2 s early =
whole file; first batch <= 4.4 ms under the lock.
**Not verified:** the ARM Build TPK of anything after `04348daa3`, and fixes
4-7 on the TV.

### Next
0. **New owner report (02/12/2026, after testing): everything is smooth
   except Kaguya-sama S03E02.** There, libass shows the subtitles, they
   disappear ("libass shutting down"), then they show again in the correct
   place. The owner has logs and brings them to a new chat. Start there:
   find in the log what turns libass off/on or clears the frame (track
   reload `[ass] render first frame`, `assrender_limpar`, `piscas=`/
   `vazios=` in `[ass] 10s:`, generation changes, seeks, the 1.5 s jump rule
   in `assrender_desenhar` that clears the queue, fallback to the plain-text
   overlay, `[legenda]` lines), and whether the first position was wrong
   (layout/`assrender_definir_layout` epoch, `PlayResX/Y`, video size known
   late, the first-batch path `ass_inc_base` of 8c0301904, the batch
   `assLoteDesde`/`assValidoAte` changes of 1777f03c4/8c0301904).
   **Looked at (log 4, owner, 02/12; logs 2-3 for comparison):** owner says
   ~22:10-22:20. Every pass there in log 4 came right after a seek to 21:59.66
   or 22:09.75 (repeated A/B). Nothing in the log fires: no track reload
   or `render first frame`, `piscas=0 vazios=0` in every phone-scene window,
   no `[ass] low memory`, `images left out=0`, `overload=0`, no queue clear
   logged (the 1.5 s jump rule has no log line). The window just after each
   seek (`rigid=0/0`, `active avg=1`, flat frames) is the quiet stretch before
   the scene and looks the same in logs 2-3. **The script itself does it**
   (corpus 4, MTBB/Flugel S03E02, `Style Signs`): the phone signs are on
   22:14.18-22:20.94, off for 4 frames, back from 22:21.11 a few at a time
   (8 -> 13 -> 46 active by ~22:23), then gone at 22:24.95; 22:06-22:13 has
   only one `Shenanigans_ktime` line. So most likely this is the authored cut,
   not a bug. Still to check: the owner compares 22:20-22:25 in mpv on PC.
   Gaps: the blink counter only sees a fully empty picture shorter than
   300 ms, so a partial or longer drop would not show up in the log. If mpv
   differs, the next build should log jump-rule clears and frames whose image
   count halves while their events stay active.
   **Owner, same day: the phone sign showed at ~22:13, before the scene.**
   Repro on the app's real path (kagpipe + a seek: play 22:18 -> 22:23.8,
   jump to 22:09.75, LEAD 300/2000 ms, SLOW_MS 5, escala 7, Every frame
   Auto): no frame was shown more than 50 ms ahead of the clock, and a frame
   for an instant before 22:14.18 cannot contain the phone signs (libass draws
   only Start <= instant; the snapshot takes only active events). The video-fps grid (`ass_na_grade`) shows a
   frame at most ~8 ms before its mid-frame instant, i.e. ~13 ms after the
   video frame starts, so it cannot make a sign 1 s early. Most likely cause:
   right after a seek, the S95C reports a position ahead of the picture it
   shows. Next build: log TV position vs time since the seek for the first
   ~5 s after each seek. Note: kagpipe's `images` count is 1 for flattened
   frames, so use `inicioMax`, not the image count, to spot signs.
   **Friend's fork** (`KhooLy/libass` branch `integrated`, not `integrate`;
   10 commits on upstream master, 30/09-01/12/2026): time-indexed events,
   NEON tile rasterizer and blur (mpvNova already has `arm/neon32.c`), Android
   font provider, parser fixes, and `df64f0c` `ass_set_stateless` +
   `ass_frame_history_dependent` (per-renderer collision state, so frames can
   render on independent threads) with `bfac9b6` (history-dependent only when
   colliding events share the screen). That matches open item 2 ("two frames
   at once on two cores"); our snapshot path already clears `render_priv`
   every frame, so a second worker + renderer is possible without it.
1. **Build TPK** on the branch head (manual `workflow_dispatch`, packages
   default `NuvioTpk60 NuvioTpk65 NuvioTpk`; S95C = `NuvioTpk`). Not started:
   ask the owner first. Then a TV log:
   - Kaguya S03E02 phone scene (~22:00-22:30): Every frame Auto, then Off
     (`trocas`, "now every frame/newest only", feel of the moving signs);
     also how fast subtitles start after picking the embedded track (fix 7);
   - Apothecary S02E02 OP: Simplify outlines 1/8 vs Off; Edge mode 1;
   - Fate strange Fake OP: Edge mode 0 vs 1;
   - one stretch with Fast index and Reuse Off (their before/after).
2. **Still open for smoothness** (5i): lines that arrive only ~0.3 s before
   their start (embedded, packets just in time) still give ~15 jumps, 1-2
   backward steps, up to ~94 ms late in the phone scene; stretches heavier
   than 24 fps on average drop frames evenly (only speed fixes those: edge
   mode 1, or rendering two frames at once on two cores). Fate's event
   `scan` is still 4-6 ms per frame.
3. **GPU shapes (fix 3), design agreed, nothing written** (lower priority
   now: fixes 4 and edge mode took much of the same time; becomes a real
   Settings > Subtitles option when built):
   - libass (`hybrid.patch`): `ass_nv_set_gpu_shapes(r, on)`; per run, eligible
     = no vector clip, gaussian sigma^2 <= 1.62 px^2 (or `\be` <= 2), 2D only
     (`matrix_z` 0), BorderStyle 1. Eligible runs skip `ass_bitmap_construct`
     / composite and export, per part (fill / border / shadow): outlines in
     screen space (glyph + border stroke from `ass_outline_construct`), colour,
     `nv_key`, blur, fix-outline flag, shadow offset. Pass B (split) skips them.
   - app GL: per frame, pack the runs into an atlas; one additive pass of
     edge quads computing exact signed-area coverage per pixel (box-integrated
     over `b = sqrt(1 + 12 sigma^2)` for the small blur = the feather) into a
     half-float target (fill in R, border in G), then a resolve pass (clamp,
     `ass_fix_outline`, shadow shift) into RGBA8 with the value in every
     channel, drawn by the existing tinted-alpha path at the run's stacking
     key. No CPU flatten for frames with GPU runs.
   - Needs a half-float render target (`EXT_color_buffer_half_float` +
     `OES_texture_half_float(_linear)` on the GLES2 context); without it the
     track logs why and stays CPU. Do the atlas work before the frame's
     screen drawing (Mali: no mid-frame FBO switch). RAM: atlas only (no
     texture pools), log its size.
   - Kill criteria (section 5): worse worst frame, app fps or RAM on the S95C
     in the logged heavy scenes -> remove and record why.
4. Possible libass win (not ours yet): mpvNova's event workers steal events,
   each worker has its own cache; image reuse by id drops 76 % -> 37 %
   (Kaguya) with 4 threads. Sticky lanes may also save libass time. Not
   started.

### Next build plan (02/12/2026, after log 4; nothing tested yet)
**Already in the working tree (not committed):** Edge mode fixed at 1, Style
row and its 29 labels removed (`AP_ARESTAS` = `{arestas, 1, 1, 1}`: a saved
0/2 reads as 1). App libass tests and `tools/idiomas.py` pass; `faixas.c`/
`assperf.c` compile with `-DNV_TPK -Wall -Wextra`.

**Where Kaguya's time goes on the S95C** (log 4, phone scene, per rendered
frame): libass A 2-5 ms, B 2.5-6, rigid misses avg 0.2-3 but **max 61 ms**
(a new sign's first frame), copy 1-3, flatten 2-4, keys ~1; render avg
5-20 ms, max 25-85. TV busy 250-300 % of 400: about one core is free. The
worker is one thread, so a stretch heavier than ~42 ms/frame on average
drops frames however far ahead we render.

**Candidates, biggest first:**
1. **Two frame workers** (the friend's idea, `KhooLy/libass` `df64f0c` +
   `bfac9b6`): a second worker + renderer pair renders every other grid
   frame. Our snapshot already clears `render_priv` every frame, so the
   collision state does not carry over; the friend's `history_dependent` flag
   is the clean "is it safe" test (one worker when a frame's layout depends
   on the last). Costs: a second libass cache (RAM: cap both, log it), rigid
   cache shared under its lock. Style row "Frame workers 1/2" for the A/B.
2. **Rigid first-draw spikes** (misses max 61 ms): draw a new sign's rigid
   layers when its line arrives / ~1 s ahead on the idle worker, not in its
   first frame.
3. **Simplify outlines**: keep 1/8 (owner: no visible change) unless the TV
   log shows no gain; then decide 1/8 vs 1/4 by numbers.
4. GPU shapes (fix 3): later, the design above stands.
Not now: "Match video frames" Off (it also drives the 8-frame queue; the grid
moves a sign <= ~13 ms, it cannot cause the 22:13 early sign).
Diagnostics in the same build: after each seek, log the TV position vs time
since the seek for ~5 s (the 22:13 early sign).

**How to test on the PC first** (owner's 3 .mks = corpus 1/3/4, already
extracted in `step0work`): kagpipe at TV speed. Calibrate `SLOW_MS` so
kagpipe's `[ass] cost`/`render medio` on Kaguya 22:14-22:24 match log 4
(edges 1), then run each candidate on the same windows (Kaguya 22:08-22:30,
Fate OP, Apothecary OP): picture changes per 10 s, jumps > 1 frame, lateness,
worst frame, RAM. The friend's libass lacks our `ass_nv_*` API, so it is
measured in a standalone bench (same frames, 1 vs 2 threads, against mpvNova
`6a7c6c9`), not inside the app. Ship to the TV only what wins on the PC.

**Logs needed from the owner** (one build, Style rows):
- Kaguya: play 21:50 -> 22:30 **without seeking** (also tells whether the
  early sign is the seek), once with Simplify outlines 1/8, once Off.
- Same stretch with Frame workers 1, then 2 (if built).
- Fate OP and Apothecary OP: outlines 1/8 vs Off.
- From the friend: his render-ahead (ms or frames), queue size, thread
  count, and what his queue invalidation drops.

### Log 5 (owner, 02/12/2026, same build as log 4) and PC checks
Owner: the early sign did not happen (no seek before it this time); heavy
picture sync moved 205 -> 186 ms by eye; outlines 1/8 vs Off on all three
files; Every frame On/Off at the end (Fate OP).
- **Kaguya is fine now**: phone scene render 3-11 ms avg (max 33-75), new
  lines 4-6 ms late on average, GL draw 0.4-2.3 ms, UI 55-60 fps.
- **Apothecary OP is limited by the GL thread, not libass**: UI 20-30 fps in
  its busy windows, `[quadro] des=70-107 ms`, subtitle draw avg 15-16.5 ms
  (max 77-99), ~250-300 rects per UI frame, texture cache full (2048).
  PC (kagpipe + counters, corpus 3, 0-42 s): per UI frame 30-62 texture
  uploads (one per new image; ~100-150 per new picture) and 100-250 rects,
  each its own `gfx_rect` draw call. The same work costs < 0.1 ms on x86,
  so the TV's cost is the Mali driver per upload/draw, not our lookup
  (`ass_tc_obter` is a linear scan of up to 2048, worth fixing but small).
  Fix: a subtitle texture atlas (shelf-packed, keyed by `nv_key`, aged out)
  + one batched draw per atlas page (own VBO, not `gfx_rect`): ~100+ uploads
  and ~250 draws per picture -> a few. Also the base the GPU shapes need.
- **Fate OP is limited by the libass worker**: render avg 42-50 ms (> one
  24 fps frame), so Every frame Auto already falls to newest only there
  (On/Off the same, as seen). Two frame workers would bring it under a frame.
- **Outlines 1/8**: TV windows are not like for like; Fate libass A per
  active event ~5 % lower with 1/8, Kaguya/Apothecary within noise; PC
  1.87x (Apothecary). No visible change (owner): fix at 1/8, remove the row.
- **Heavy picture sync 205 -> 186 ms**: 19 ms, under half a video frame.
  The video-fps grid shifts every scene the same (~13 ms after the frame
  starts), so it cannot change heavy vs light alone. Next build: log shown
  vs clock separately for heavy and light frames before changing defaults.

### Log 6 (owner, 02/12/2026, same build): Fate OP, rows toggled
Rows were changed mid-window, so read per-event numbers, not window totals.
- libass A per 1000 active events: outlines Off + edges 0 = 24-25.4 ms;
  outlines 1/8 + edges 1 = 18-22.6 ms (**~15-25 % faster on the TV**).
- Per frame (Fate OP, 870-1260 active events): scan 6.8 ms with the fast
  index and no rebuilds (10-23 ms with it Off: a full rebuild of 30-64 k
  events on every embedded batch), libass A 16-29, copy 3-7, **flatten 6-10**
  (1200+ images, every frame overloaded). Total 37-67 ms: newest only with
  Every frame On or Off (same, as expected).
- PC (corpus 1, 150-182 s): scan 0.5 / A 2.0 / flat 1.1 ms, so scan is
  0.25-0.3 of A on both: what is left is the per-frame candidate walks
  (`ass_marcar_sinais_locked` over t-2 s..t+1 s, the snapshot over t-2 s..t,
  two qsorts), not a bug. Next: keep the active set between frames.
- UI 33-38 fps in those windows with subtitle draw only 1-3.5 ms: the Style
  sheet was open (`tela=faixas`) and nv-assrender used 107 % of a core next to
  the UI thread's 73 % (CPU contention), not the GL draw.
- Reuse images: no gain in Fate (nothing repeats; copy 4.8-5.3 ms on vs
  2.9-3.8 off). It is for Kaguya-type scenes (rigid shared). Keep On.

**Next build, by expected gain (owner decides):**
1. Subtitle texture atlas + one batched draw: Apothecary UI (100+ uploads,
   250 draws per picture -> a few) AND no CPU flatten for overloaded frames
   (Fate: -6-10 ms per frame, and no full-frame upload).
2. Outlines fixed at 1/8 (row removed), like Edge mode 1 (done).
3. Two frame workers (Fate: ~35-45 ms after 1 -> about half per worker).
4. Keep the active event set between frames (scan 7 -> ~1-2 ms on Fate).
5. Diagnostics: seek position log; shown vs clock for heavy/light frames.

### Kaguya "slower than the log-3 build" (205 -> 186 ms), PC A/B (02/12)
The "old log" the owner sent is log 4 again (same md5). Builds: log 2 =
01/12 01:47, log 3 = 12:42 (code `04348daa3`), logs 4-6 = 16:16
(`8c0301904`). The owner's 205 ms was tuned on log 3.
kagpipe built from `04348daa3` (old) and the working tree (new), same
libass, Kaguya corpus 4, 1332-1354 s, 60 Hz UI, TV-like renders (SLOW_MS
3-5), lines delivered 2000 / 300 / 150 ms before their start:
| lines early | build | changes (busy / quiet 10 s) | line onset late avg (quiet) | shown vs clock |
|---|---|---|---|---|
| 2000 ms | old / new | 183 / 124 both | 16 ms both | -13 ms both (mid-frame grid) |
| 300 ms | old | 185 / 121 | 15 ms | -13, max +28 |
| 300 ms | new | 183 / 128 | 16 ms | -13, max 0 |
| 150 ms | old | 175 / 36 | 55 ms | -13, max +20 |
| 150 ms | new | 198 / 128 | 17 ms | -13, max +3 |
So the subtitle path is not later in the new build (equal, or earlier when
lines arrive late). UI on the TV is the same in both logs (Kaguya 55-60 fps,
draw 0.4-4 ms). 19 ms ~ one 60 Hz refresh: the sync value picks on which
screen refresh a 24 fps sign change lands next to the video's own 3:2
cadence; the TV position readings jitter by about that much between
sessions. Not explained yet: what the owner sees as "not smooth" in Kaguya
(asked: judder of moving signs vs looks).

### Owner 02/12 (after log 6): two Kaguya issues, and what changed for them
1. Moving signs judder a little / dip. 2. Busy picture sync went 205 -> 196
(-> 186 earlier) and signs appear a little late; "smoother before".
PC (kagpipe, old `04348daa3` vs working tree, per-line onset = first UI frame
whose picture holds the line): lines 0.3 s early, TV-speed renders:
old p50 -7 / p90 27 / p99 137 / max 1620 ms (6 lines > 42 ms); new p50 -7 /
p90 3 / p99 30 / max 33 (none > 42). So the queued-stale-frame idea is out:
the new path is never late on the PC. Modelling picture sync 170/205 in the
harness: only 2 busy switches in the scene, but the new build turns busy
~0.4 s later at 22:14 (1334.72 vs 1334.28 s), and each switch moved the
subtitle clock by 35 ms in ONE UI frame (a repeated or skipped picture).
**In the working tree now (not committed, not on the TV):**
- Edge mode 1, Simplify outlines 1/8, Fast event index On and Reuse images
  On fixed (owner 02/12: index Off = full rebuild per batch, scan 10-23 ms
  in Fate; reuse saves 120-210 MB of copies per 10 s in Kaguya). Their four
  rows and labels are gone; a saved other value reads as the fixed one. Only
  Every frame (Auto/Off) is left of the A/B rows.
- Picture sync glides 60 ms/s between the light and busy values
  (`legimagem_ms_suave`, `posLegenda`); a changed setting snaps.
- `[ass] 10s timing:` picture steps in video frames (1/2/3/4+/back), new
  picture vs clock p50/p90/max, new lines p50/p90/max (< 3 s), busy sync
  switches and the value now. This is the TV-side number the PC lacks.
- `[relogio] jump ... / after jump +N s: TV x, at 1x y (+d ms)`: the TV's
  readings for 5 s after any jump (seek), for the 22:13 early sign.
Checked: app libass tests, `tools/idiomas.py`, `-DNV_TPK -Wall -Wextra` on
faixas/assperf/assrender/legimagem/player; harness prints the timing line.
Still to build: active line set between frames, texture atlas + batched
draw, two frame workers (in that order of size; atlas is the biggest).

### Local .tpk build on the owner's PC (Windows, WSL Ubuntu + Docker Desktop)
Scripts outside the repo, in `C:\Users\namii\OneDrive\Desktop\tizennuvio\`:
`tpk-setup-wsl.sh` (one time; owner runs it, it needs sudo: ffmpeg/autoconf,
.NET 8 + Tizen workload in `~/.dotnet`, `~/nuvio` clone fed from the Windows
clone) and `tpk-build-wsl.sh [commit] [packages]` (default `NuvioTpk` only;
output `tpk-out\<commit>\`). Before setup: Docker Desktop > Resources > WSL
integration > Ubuntu (WSL had no `docker`). Optional next to the scripts:
`local.properties` (server keys; none on this PC) and `p2p-motor\tpk\`
(artifact `p2p-engine-tpk` of a Build TPK run). First build compiles the
static deps under ARM emulation (slow, once). Not run yet.
Windows clone at `...\tizennuvio\repo` has `core.autocrlf=true` working files
(CRLF): run shell scripts/tests from a `git -c core.autocrlf=true diff HEAD`
applied onto `git archive HEAD` (see `step0\run_tests.sh`), never from the
working tree. `origin` uses `https://Namer03@github.com/...` (the stored
`namiiir03` credential has no write access).

### Measurement tooling (outside the repo, `...\tizennuvio\step0\`)
Docker images `libass-step0` / `libass-step0b` (toolchain, SDL2, Mesa) and
volume `step0work` (mpvNova clone `/work/nova`, patched trees `/work/h1`,
hybrid installed in `/work/prefix`, corpus `/work/corpus/<1..4>` = .ass +
fonts extracted from the owner's 4 .mks). `add_stats.py` (debug-only
`ASS_NV_STATS` counters), `prof.c` (per-class time, image bytes, copy
simulation), `run_win.sh` (the heavy windows), `idcheck.c` (id = bytes),
`patch_id.py` + `regen_patch.sh` (regenerate `hybrid.patch`), `run_tests.sh`
(app libass tests base vs working tree; `REBUILD=1` rebuilds `/work/prefix`
from `/work/h1`), `verify.sh`, `build.sh <name> x86|armhf <cflags> [stats]`
(copies `${HYB:-/work/hyb}`; `/work/hyb` = `/work/h1` without `.git`).
`step0\h1src\` = a copy of the patched `libass/` for reading.

**Changing `hybrid.patch`** (how fixes 4-5 were made): edit `/work/h1` (a git
worktree with the current patch applied; it equals the repo's patch), then
`cd /work/h1 && git add -A && git diff --cached > patch`, check it applies on
a clean `6a7c6c9` worktree (`diff -r -x .git` = same tree), copy it to
`/repo/tools/tpk/libass-hybrid/hybrid.patch`. `regen_patch.sh` recreates
`/work/h1` from the repo's patch (wipes edits not copied back).

`step0\lod\` (02/12): `cmp.c` (two renderers, every frame blended, speed +
pixel difference, worst frame as PPM; `NV_LOD`/`LIBASS_EXPERIMENTAL_EDGES`
per side), `ppm2png.py` (side-by-side PNG of the most changed area; samples
in `lod\png\`), `lodtest.c` (frame hashes: threads 1 vs 4, switching
mid-file), `splitbench.c` (split vs one pass), **`kagpipe.c` +
`kagpipe_main.inc`** = the app's real ASS path (`src/assrender.c` with a fake
GL, 60 Hz UI loop in real time): `SLOW_MS` (busy-wait per libass call, 5 ~
S95C), `LEAD` (mkvass-style batches from their own thread, lines LEAD ms
early), `NV_OPTS="escala=7;todo_quadro=1;..."` (assperf.txt keys; 7 = High
auto, the S95C's mode); prints picture-change steps (jumps, backward), lateness,
batch cost. Build it like `tests/ass_trava_gl.sh` (see 5i). `dbg_*.py` =
throwaway debug prints for a copy of the tree, never for the repo.
Gotcha: Python run inside `docker run` from a Bash heredoc turns `\\n` into a
real newline in generated C strings; write such scripts with a file tool.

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

## 5b. Step 0 results, real fansub files (01/12/2026)

Corpus (owner's files): [Kaleido] Fate/strange Fake S01E02 signs, [GJM] My
Dress-Up Darling S01E08, [FLE] Apothecary Diaries S02E02 signs, [MTBB]
Kaguya-sama S03E02. Hybrid (6a7c6c9 + hybrid.patch) on x86_64, `-O3`,
`LIBASS_RENDER_THREADS=1`, 1 blur thread, 1080p, 24 fps grid, embedded fonts.
Counters: debug-only `ASS_NV_STATS` wrappers around `ass_outline_construct`,
`ass_bitmap_construct`, `ass_composite_construct` and `blend_vector_clip`
(tooling: `step0/add_stats.py`, `prof.c`, `build.sh` next to the .mks files;
not in the repo). "small blur" = `\be` only or gaussian sigma^2 <= 1.62 px^2
(`\blur` <= 1.5 at 1:1); the composite time includes the copy/combine.

Heaviest 60 s window of each file (and a second one), % of libass time:

| Window | mean / worst ms | glyph raster | drawing raster | small blur | big blur | vector clip | rest (parse, layout, cache) | **(b)+(e)** | **(b)+(c)+(e)** upper bound |
|---|---|---|---|---|---|---|---|---|---|
| Fate OP 2:02-3:02 | 10.1 / 56 | 28 % | 4 % | 0 % | 14 % | 0 % | 55 % | 0 % | 4 % |
| Fate ED 22:33 | 5.8 / 30 | 8 % | 15 % | 5 % | 10 % | 0 % | 62 % | 0 % | 17 % |
| Dress-Up 13:42 | 1.2 / 45 | 9 % | 5 % | 2 % | 56 % | 12 % | 16 % | 12 % | 19 % |
| Apothecary OP 0:27-1:27 | 14.5 / 64 | **78 %** | 0 % | 4 % | 1 % | 0 % | 16 % | 0 % | 0 % |
| Apothecary ED 22:40 | 3.4 / 36 | 2 % | 4 % | 1 % | 11 % | 1 % | 82 % | 1 % | 5 % |
| Kaguya 22:13 | 2.4 / 35 | 15 % | 9 % | 33 % | 5 % | 2 % | 35 % | 2 % | **35 %** |
| Kaguya 4:40 | 1.4 / 23 | 13 % | 5 % | 21 % | 5 % | 13 % | 43 % | 13 % | 23 % |

Findings:
- **(b) unblurred drawings is ~0 in every file.** Fansubbers blur nearly
  everything: across all 4 full episodes only 391 of ~324 k drawing
  composites (and ~2.5 k of ~1.17 M composites overall) had no blur.
  Target B as written has nothing to accelerate.
- **(e) vector clips: 0-13 %.** Never near the gate.
- **(c) small-blur drawings** only pass the gate in one window (Kaguya 22:13,
  35 % upper bound: drawing raster counted whole). Elsewhere 0-23 %.
- **Glyph rasterization is the biggest vector cost** where it hurts most:
  Apothecary OP rasterizes ~208 glyph bitmaps per frame (animated text, cache
  misses every frame) = 78 % of libass time, the worst window of all. The
  plan keeps glyphs on the CPU, so A/B/C don't touch it.
- Big blur is the largest bucket only in Dress-Up (56 %); small blur 0-33 %.
- Uploads (8-bit image bytes not present in the previous frame): 225-946 KB
  per frame in these windows; not yet split by category.
- On the S95C (owner log 1, Kaguya S03E02 at 22:12, 01/12/2026): libass 3-7 ms per frame,
  the app's `copy` 4.6-7.8 ms, i.e. libass is under half of the subtitle cost.

**Go / no-go (x86 shares, armv7 not yet measured): no-go for A and B.**
(Superseded for C by 5c: with glyph outlines included, C passes in 3 windows.)
Only C on drawings in one Kaguya scene reaches 30 %. Better next targets from
this data: (1) the app-side `copy` on the S95C; (2) why animated glyphs miss
the bitmap cache every frame (Apothecary OP); (3) big blur on Dress-Up-style
glows (CPU, already threaded).
Not covered: armv7 shares (this image's qemu has no plugin support; qemu
timings are not CPU timings), per-category upload bytes, Android armv7 TV.

## 5c. "Vectors on the GPU" measured as the idea says: shapes, not blur (01/12/2026)

The idea is not "blur on the GPU" (that was 0005 + assgpublur, section 1)
but "the GPU draws the vectors; the CPU keeps the blur where a blur is
really needed". So the candidate is every run with **no or small blur**
(`\be`, `\blur` <= 1.5), glyphs **and** drawings: the GPU fills its outline
(fill, border stroke, shadow offset), small blur = feathered edge. Big blurs
(glows, soft shadows) stay on the CPU. Same counters, plus: libass ms of each
run incl. the raster of its bitmaps, image bytes by run class, and how many
rebuilt bitmaps were of an outline shape already rasterized before.

| Window | GPU-candidate share of libass time (glyph + drawing) | share of new image bytes | same shape rebuilt |
|---|---|---|---|
| Fate OP | 0 % (all big glows) | 0 % | 98-100 % |
| Fate ED | 22 % (4 + 18) | 48 % | 97-100 % |
| Dress-Up | 6 % | 9 % | 84-99 % |
| Apothecary OP | **78 %** (all glyphs) | **65 %** | 100 % |
| Apothecary ED | 1 % | 3 % | 97-100 % |
| Kaguya 22:13 | **42 %** (12 + 30) | **74 %** | 53-98 % |
| Kaguya 4:40 | **34 %** (26 + 9) | **70 %** | 73-99 % |

- **"Same shape rebuilt" is the core finding:** 84-100 % of the bitmaps libass
  builds in these scenes are outlines it already rasterized; only the
  position (subpixel), scale or rotation changed. That is the work a GPU does
  for free: keep the outline as geometry, change a matrix per frame. On the
  CPU every such frame costs a rasterize + composite + copy + upload.
- With glyphs included, 3 of 7 heavy windows pass the 30 % gate on time and
  the same 3 pass it on upload bytes (65-74 %). Drawings alone pass only in
  Kaguya 22:13. So the plan's "glyph text stays on the CPU" (section 3) is
  what made A/B look small: **target C must include glyph outlines**.
- Fate OP shows the limit: when everything has a big glow, a GPU shape still
  needs the CPU glow, so nothing moves to the GPU. "Blur only where needed"
  means those stay as today.
- Geometry is small: 5-600 outline points per run (2 k for Apothecary's
  karaoke lines) vs 0.1-0.6 MB of bitmap per frame.

What the GPU side must reproduce per run (libass semantics, not only fills):
nonzero fill of the outline (glyph curves included, so analytic AA, no MSAA
on the TV window: depth/stencil/msaa = 0 in the log), border = stroked
outline (libass gives it, also an outline), the `ass_fix_outline` rule
(border under the fill), shadow = offset copy, overlapping glyphs of a run
combined before colour (MAX blend into a small alpha target, then colourize),
and the stacking key. Small blur only as a feather approximation ->
Performance mode only. Exact mode stays CPU.

## 5d. The app's copy path (`ass_frame_merge_rigid`, `[ass] cost ... copy=`)

Every frame it mallocs and row-copies **every** image of pass A and pass B,
plus every rigid-cache hit (`memcpy(out->bitmap, rim->bitmap, sz)`), under
`assRigidTrava`; then `ass_frame_chaves` hashes every byte again to find the
texture (`keys=`). Most of those images are the same as last frame: the GL
texture cache (`ass_tc_obter`, by content key) already skips their upload,
so the copy and the hash are pure CPU waste.

Host simulation of that copy on the same windows (x86, ms per frame):
copy all 0.24-1.38 ms vs copy only images not in the last frame 0.06-0.53 ms
(40-90 % less; Apothecary ED: 5.4 MB/frame of images, 0.46 MB new).
On the S95C the same stage is 4.6-7.8 ms (more than libass), so the win
there should be bigger in ms.

Fix, app side only except one small libass hook:
1. Rigid hits: share the cached bitmap (refcount), don't copy; `rim->chave`
   is already known.
2. libass images: a stable id per composite (hybrid.patch: serial in
   `CompositeHashValue`, `ass_nv_image_id(img)` = serial + offset). Same id +
   w/h as last frame -> reuse last frame's buffer and texture key: no malloc,
   no memcpy, no hash, no upload.
3. Hold `assRigidTrava` only for the lookups, not for the copies.
This also makes the later GPU-vector path cheaper: candidates never enter
the copy at all.

## 5e. S95C baseline, current build (owner log 2, 01/12/2026)

Same scenes on the TV (`[ass] cost` per subtitle frame, avg / max ms; trocas =
subtitle pictures shown per 10 s, 240 = full 24 fps):

| Scene | libass A+B | copy | flat | scan | render avg / max | trocas / 10 s | nv-assrender |
|---|---|---|---|---|---|---|---|
| Kaguya S03E02 ~22:12 | 6.5-13 | **5-10** | 0-0.2 | 0.5-1.5 | 16-30 / 142 | 94-203 | 12-30 % |
| Apothecary S02E02 OP (FLE BD, Cytox) | **27-58** / 355 | 3-6 | 5-13 | 1-3 | 36-80 / 405 | **26-144** | 43-136 % |
| Fate strange Fake S01E02 OP (PMR) | **20-32** / 251 | 3-6 | 7-10 | **7-18** | 38-74 / 363 | 71-209 | 43-134 % |

- **Apothecary OP is the visible problem**: the subtitle animation reaches
  only 3-14 pictures/s (trocas 26-144 of 240), with 87-131 of ~130 frames
  over the image limit (flattened on the CPU, 570 images/frame). On the host
  this window is 78 % small-blur glyph raster with 100 % same-shape rebuilds:
  the exact case for GPU vectors (5c).
- **Fate OP**: libass time is big glows (CPU stays), plus the app's event
  `scan` growing with the harvested events (7.6 ms at 4 k events -> 17.8 ms
  at 75 k; 20-24 full index rebuilds per 10 s in `ass_idx_*`, O(n) each as
  mkvass adds events). App-side fix: append/merge into the index instead of
  a full rebuild per harvest batch.
- **Kaguya**: libass is small; `copy` is as large as libass -> 5d.
- `flat` (CPU flatten of overloaded frames) is 5-13 ms in both OPs; fewer
  images per frame (GPU vectors) would avoid it too.
- The TV is ~3-4x slower than one x86 thread here even with 4 event threads:
  Apothecary OP host mean 14.5 ms vs TV pass A 27-58 ms.

## 5f. Fixes 1-2 on the S95C (owner log 3 vs log 2, 01/12/2026)

Log 3 = build of 01/12 12:42 (fast index + reuse on throughout; only the GPU
shapes switch flipped, and it is still a stub, so its on/off blocks are the
same code). Log 2 = 5e (before fixes 1-2). Same scenes, `[ass] cost` avg ms:

| Scene | log 2 (before) | log 3 (fixes 1-2) |
|---|---|---|
| Kaguya ~22:00 heavy signs: copy | 5.3-10.0 | **2.1-3.0** (after-stretch 1.1) |
| Kaguya heavy: render avg / trocas | 16-30 / 65-203 | 14-20 / 154-177 |
| Fate OP scan at ~48 k events | 13.0 (17.8 at 75 k) | **6.3** (3.5-6.6 to 47 k) |
| Fate OP render avg / trocas | 38-73 / 131-209 | 34-53 / 167-209 |
| Apothecary OP render avg / libassA | 36-80 / 19-58 | 36.7 / 18.2 (one block, Cytox) |

- Fix 2 (reuse) cut Kaguya's copy ~3x; fix 1 (index) halved Fate's scan and
  stops it growing with the harvest. Apothecary is libass-bound: unchanged,
  as expected; it is the target of GPU shapes (with Fate's `flat` 6-8 ms).
- Kaguya GPU on/off/on blocks at the same spot: 4.9/4.4, 19.8/16.5/14.4,
  7.6/8.1/7.7 ms = noise (stub), so the A/B harness itself is fine.
- Free RAM in Fate OP was 203-308 MB (log 2: 305-462 MB). Other scenes are
  equal or higher than log 2; system-wide number, different session state.
  Watch it in the next log before blaming reuse (it only holds the last
  frame's buffers).
- No crashes in log 3.

## 5g. Fix 4: outline LOD without edge mode (02/12/2026)

Why the Apothecary OP misses the cache every frame: the karaoke effect
animates `\fscx/\fscy` over 5.6 s, `\fax` back and forth every 600 ms, `\frz`
and `\move` per letter, so the transform really is new each frame (coarser
transform quantization: 13.7 -> 11.3 ms even at 1 px error, not a fix). The
cost is the font: "Rough Flowers" glyphs have **~2,070 outline points**, and
libass's raster cost follows segments, not pixels. mpvNova already had an
outline simplification (`select_outline_lod`, simplified once per scale and
kept with the outline) but only inside `LIBASS_EXPERIMENTAL_EDGES`, which
also changes blur and clips (8.8 % of pixels off by > 16/255), and the app
never turns it on.

`ass_nv_set_outline_lod(r, tol)` (hybrid.patch) = that simplification alone.
x86, 1 thread, `step0/lod/cmp.c` (every frame blended over grey, base vs LOD):

| Window | tol 1/8 px | largest change | px > 16/255 |
|---|---|---|---|
| Apothecary OP (1,429 frames) | **13.5 -> 7.2 ms (1.87x)** | 10/255 | 0 % |
| same, tol 1/4 px | 5.7 ms (2.35x) | 25/255 | 0.0003 % |
| Fate OP / ED, Dress-Up, Apothecary ED, Kaguya x2 | 1.00-1.10x | 0-38/255 | 0 % |

- On by default at 1/8 px: switch `AP_CONTORNO` ("Simplificar contornos",
  Subtitles > Style, all 29 languages), live, logged in `[ass] 10s switches:
  ... simple outlines=`. A change empties libass's caches (also the event
  workers') and bumps the rigid cache key.
- `step0/lod/lodtest.c`: threads 1 == 4 byte for byte; a renderer switched
  8 -> 0 -> 8 mid-window = a renderer that never switched (0 of 477 frames).
- Expected on the S95C: Apothecary OP libass ~2x less (TV pass A was 18-58
  ms). Not expected to move Fate or Kaguya.

## 5h. One build, every option (02/12/2026)

Owner: options are cheaper than test builds; pixel error is fine for a real
gain (the TV already draws blur at 50 %). Kaguya's problem is smoothness:
"the animation of it going down isn't smooth" (S03E02 phone scene).

**Why Kaguya stutters (log 3, 22:00-22:20):** the picture changed 154-174
times per 10 s (240 = every frame) although renders took 7.6-19.8 ms on
average. `busy` (assperf.c: > 300 ms of libass work per second) switches the
worker to **newest only** (`ass_so_o_mais_novo`), and the old "Every frame"
row that kept busy scenes on every frame was removed on 23/11. A moving sign
then skips about one frame in three.

Style rows on an ASS track now (all live, logged in `[ass] 10s switches:
... simple outlines=N edges=N every frame=N`, and `[ass] 10s tv: ... (now
every frame|newest only, render avg X ms)`):

| Row | Values (default first) | What |
|---|---|---|
| Todos os quadros / Every frame | **Auto**, Off | Auto: a busy scene renders every frame while the average render (EWMA 10 %) is under 70 % of a video frame; Off = newest only, as since 23/11 |
| Simplificar contornos | **1/8 px**, 1/4, 1/2, Off | `ass_nv_set_outline_lod` 8/16/32 (5g); Apothecary OP 1.87x / 2.37x / 2.72x |
| Modo de arestas / Edge mode | **Off**, 1, 2 | `ass_nv_set_edges` = mpvNova `LIBASS_EXPERIMENTAL_EDGES` set live |
| Índice rápido, Reaproveitar imagens | On, Off | fixes 1-2 |

"Formas na GPU" (the stub) is gone; GPU rendering comes back as a real
setting under Settings > Subtitles when it exists.

Edge mode on x86 (`step0/lod/cmp.c`, base vs mode, every frame of the window):

| Window | edges 1 | edges 2 | px > 16/255 (1 / 2) |
|---|---|---|---|
| Fate OP | 1.46x | 1.56x | 4.3 % / 6.6 % |
| Fate ED | 1.46x | 1.61x | 3.4 % / 10.9 % |
| Kaguya 22:13 | 1.49x | 1.64x | 2.0 % / 3.5 % |
| Kaguya 4:40 | 1.39x | 1.58x | 5.9 % / 9.1 % |
| Apothecary OP | 3.49x | 3.81x | 8.8 % / 19.5 % |

By eye (`step0/lod/png/`, worst frame of each window, 2x): edges 1 = borders
a touch thinner, blurs a little different; **edges 2 breaks borders** on the
big kana in the Kaguya phone scene (ガ, "skills lol"). Default stays Off.

Edge mode is not repeatable to the byte run to run (89 of 334 Kaguya frames,
also with the environment variable and one thread), but by at most 1/255:
invisible. `ass_nv_set_edges` = the environment variable otherwise.

Not in this build: the flatten limit (the same 300-image limit also sends
the next frame to one pass at blur resolution, so it is not a plain switch)
and sticky event lanes in libass.

## 5i. Kaguya smoothness, measured on the app's real path (02/12/2026)

`step0/lod/kagpipe.c` + `kagpipe_main.inc`: `src/assrender.c` itself (worker,
snapshot, rigid cache, split passes, copy, keys) with a fake GL, a 60 Hz UI
loop in real time, the Kaguya S03E02 phone scene (22:08-22:30). `SLOW_MS`
busy-waits after every libass call (5 ms ~ the S95C's ~20 ms frames),
`LEAD` delivers the lines in mkvass-style batches from their own thread, and
it counts how far the picture on screen steps each time it changes.

- libass alone renders the scene in < 1 ms/frame on x86, one pass or split
  (the two passes stay: owner, quality).
- **Why frames were skipped** (TV speed, whole file): new signs' first
  frames spike to 127-165 ms, the 3-frame queue could not hold them, and
  newest-only (busy) jumped. Fix (Every frame Auto): >= 8 frames (1/3 s)
  ahead whenever Auto, busy or not (the spike comes before the busy flag);
  newest only only when the AVERAGE render no longer fits a video frame.
  Jumps of > 1 frame: Off 30 -> Auto 9 (full speed: 7 = frames where nothing
  changed), never late (Off: up to 51 ms). Stretches heavier than 24 fps on
  average still drop frames evenly: only speed fixes those (edge mode 1).
- **Embedded vs external** (owner: embedded waited on every packet): a batch
  whose new line starts inside the queued window restarted the worker from
  "now", redoing the queued frames. Now it goes on from the earlier of that
  line and where it was (`assLoteDesde`); queued frames stay until their
  redone ones replace them. Lines 2 s early: as smooth as the whole file;
  0.3 s early: 14 jumps, 2 backward steps, up to 94 ms late (was 230-283).
- Batch under `assTrava`: prune at most every 5 s, covered span from the new
  lines: ~1.5 -> ~0.8 ms per batch on x86.
- First batch after a full load: it rebuilt the whole track under `assTrava`
  (337-353 ms on x86 for 35 k lines, seconds on the TV). `ass_inc_base` now
  fills the incremental state (line hashes, counts, ReadOrder base) from the
  full load; if libass parsed a different number of lines, the old rebuild
  stays. First batch: <= 4.4 ms. That rebuild had also hidden a stale
  "render only on changes" span: a partly loaded track's frame could be
  valid forever, so new lines never showed; a batch now ends the span at its
  earliest new line. Lines 2 s early: 344 changes, never late (whole file:
  343).

## 6. Open items from the 6a7c6c9 update (same branch)

- Performance mode slowdown in upstream `5583460` (moving clip re-blurs a
  big shape every frame). A 3-line fix (`composite_clip_moving` also for
  "giant" runs with a vector clip) brings all 8 tracks with 4 threads,
  EDGES=1, from 2688 to 992 ms (2.0.9: 1115), frames identical to upstream,
  verify.c and nvcache.c pass. **In `hybrid.patch`** since 01/12/2026 (owner
  OK). Report it upstream too.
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
