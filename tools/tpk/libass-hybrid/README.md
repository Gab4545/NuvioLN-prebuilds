# libass hybrid (test branch `libass-hybrid-test` only)

This branch tests one question: is **Laskco/mpvNova-libass + our libass-nv
patches** a better libass for the .tpk than what ships today
(0.17.5 + `tools/tpk/libass-nv/patches`)? mpvNova-libass is the libass that
NuvioMedia/NuvioTV switched to in PR 4799 (nuvio-libass v0.0.14).

The branch is `subtitle-rewrite` (f3963200) plus this folder. Burn-in, sync,
the Stremio look, the split render and everything else are unchanged. Only
the libass source changes.

## What is in here

| File | What it is |
|---|---|
| `hybrid.patch` | Applies to mpvNova-libass `b620927` (= libass 0.17.5 + 29 upstream fixes + 61 Laskco commits). It carries our 0001-0004 ported onto that tree, plus two hybrid fixes (below). |
| `cflags` | `-O3 -mtune=cortex-a53 -DASS_EVENT_THREADS` (the define turns on mpvNova's event threads). |
| `bench/` | `bench.c` (times `ass_render_frame` on a 24 fps grid at 1080p and hashes every frame), `gen_heavy.py` / `gen_fx.py` (synthetic stress tracks), `run.sh` (builds stock / ours / nova / hybrid and runs everything). |

`tools/tpk.sh` builds the hybrid by default on this branch (`NV_ASS_BASE=hybrid`).
`NV_ASS_BASE=nv` builds the old 0.17.5 + libass-nv instead, for an A/B .tpk.
The .tpk's `[ass] tv:` log line ends with `libass=mpvNova-libass b620927 + libass-nv`
when the hybrid is inside.

## How the four pieces fit

| Piece | Stock 0.17.5 | Ours (libass-nv) | mpvNova | Hybrid |
|---|---|---|---|---|
| armv7 bitmap engine | plain C | neon32 (0001), bit-exact | its own NEON intrinsics, bit-exact | ours by default; `ASS_NV_ARMV7=nova` picks theirs |
| Blur threads | no | 0002: stripes over 1-4 helpers (app: 3) | vertical blur passes split over its pool | both (our helpers back off when busy: trylock) |
| Event threads (several lines at once) | no | no | up to 4 per renderer | yes |
| Clip culling (crop a glyph to its `\clip`) | no | no | yes | yes, with the moving-clip guard |
| App API (`ass_nv_*`: engine, threads, dialogue opacity, split render, `nv_sign`) | no | 0003 + 0004 | no | yes, also on the event workers |
| "Performance mode" `LIBASS_EXPERIMENTAL_EDGES=1` (NuvioTV's default) | - | - | changes pixels | off (we keep bit-exact output) |

### Hybrid fixes on top of a plain merge
1. **Worker settings.** mpvNova renders events on separate worker renderers.
   Our per-renderer settings (bitmap engine, dialogue opacity, split pass,
   dialogue skip) are copied to every worker each frame. Without this, dialogue
   opacity and the split render would silently stop working when threads kick in.
2. **Moving-clip guard.** mpvNova puts the clip crop window into the bitmap
   cache key. When a clip moves every frame over the same drawing (wipes,
   reveals, frame-by-frame clipped signs), every frame misses the cache and the
   blur is redone: a blurred full-screen drawing under a moving clip took
   **3x as long as stock**. The hybrid remembers each outline's last crop
   window and draws it uncropped once the window changes (then cached, as stock).
   Same bytes. `ASS_NV_CLIP_CROP=always` turns the guard off.

## Checks (all run, 25/11/2026)

- `verify.c` (C vs NEON with 1 and 4 blur threads, dialogue opacity, split
  sharp+soft = normal, signs): **passes** on the hybrid on armv7 (both engines,
  event threads 1 and 4), arm64 and x86_64 (qemu for ARM).
- libass `checkasm` on armv7 with both engines, seeds 1/22/333: all 38 pass.
- Byte compare of every frame of the 4 libass-nv samples + the stress tracks:
  ours, nova (performance mode off) and hybrid are **identical to stock** on
  each arch. Performance mode (`EDGES=1`) changes every frame.
- The app's libass tests (`tests/ass_*.sh`, `asssinais`, `legenda_idle_ass`,
  `mkvass_alem_teto`) give the same results with stock and hybrid.
- `assrender.c`, `assperf.c`, `mkvass.c`, `video_tpk.c` compile against the
  hybrid header with `-DNV_TPK` and `-DNV_TPK -DNV_TPK40` and strict flags.

## Speed so far (x86_64 here, 4 cores; ms for the whole track, single thread)

| Track | Stock | mpvNova | Hybrid |
|---|---|---|---|
| clipwipe (blurred drawing, moving clip) | 184 | 574 | 198 |
| signs (4 moving blurred signs per frame) | 620 | 1064 | 587 |
| heavy (signs + clip + karaoke + dialogue) | 1045 | 1406 | 997 |
| fx (karaoke template, ~200 events on screen) | 144 | 100 | 106 |

Real ARM numbers come from `.github/workflows/libass-bench.yml` (arm64
runner) and from the TV itself. qemu timings are not CPU timings.
