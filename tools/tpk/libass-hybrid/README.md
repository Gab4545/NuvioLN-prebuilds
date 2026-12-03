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
| `hybrid.patch` | Applies to mpvNova-libass `6a7c6c9` (= `b620927` + 6 Laskco commits: exact-mode event/plateau caches, its own moving-clip guard, work-based blur slicing, per-glyph LOD for edge modes 1/2, stale-cache trimming). It carries our 0001-0004 ported onto that tree plus the wiring below; nothing else. |
| `cflags` | `-O3 -mtune=cortex-a53 -DASS_EVENT_THREADS` (the define turns on mpvNova's event threads). |
| `bench/` | `bench.c` (times `ass_render_frame` on a 24 fps grid at 1080p and hashes every frame), `nvcache.c` (mid-playback setting changes vs a fresh renderer), `gen_heavy.py` / `gen_fx.py` (synthetic stress tracks), `run.sh` (builds stock / ours / nova / hybrid and runs everything). |

`tools/tpk.sh` builds the hybrid by default on this branch (`NV_ASS_BASE=hybrid`).
`NV_ASS_BASE=nv` builds the old 0.17.5 + libass-nv instead, for an A/B .tpk.
The .tpk's `[ass] tv:` log line ends with `libass=mpvNova-libass 6a7c6c9 + libass-nv`
when the hybrid is inside.

## How the four pieces fit

| Piece | Stock 0.17.5 | Ours (libass-nv) | mpvNova | Hybrid |
|---|---|---|---|---|
| armv7 bitmap engine | plain C | neon32 (0001), bit-exact | its own NEON intrinsics, bit-exact | mpvNova's (`-DASS_NV_ARMV7_NOVA=1` in `cflags`: it was faster on the real ARM core); `ASS_NV_ARMV7=nv` picks ours |
| Blur threads | no | 0002: stripes over 1-4 helpers (app: 3) | vertical blur passes split over its pool | both (our helpers back off when busy: trylock) |
| Event threads (several lines at once) | no | no | up to 4 per renderer | yes |
| Clip culling (crop a glyph to its `\clip`) | no | no | yes | yes, with the moving-clip guard |
| App API (`ass_nv_*`: engine, threads, dialogue opacity, split render, `nv_sign`) | no | 0003 + 0004 | no | yes, also on the event workers |
| "Performance mode" `LIBASS_EXPERIMENTAL_EDGES=1` (NuvioTV's default) | - | - | changes pixels | off (we keep bit-exact output) |

### What the patch adds on top of a plain merge
1. **Worker settings.** mpvNova renders events on separate worker renderers.
   Our per-renderer settings (bitmap engine, dialogue opacity, split pass,
   dialogue skip) are copied to every worker each frame. Without this, dialogue
   opacity and the split render would silently stop working when threads kick in.
2. **Event cache wiring (6a7c6c9).** mpvNova now caches whole events and reuses
   their images while the event's look (settings, styles, track) is unchanged.
   Our settings change an event's images without touching that look, so:
   the bitmap engine, dialogue opacity, split pass and dialogue skip go into the
   look (`update_look`); the app's `ASS_Event.nv_sign` goes into the event key;
   cached images keep their split merge key (`clone_image` copies `nv_key`); and
   the time-plateau hints live in the event's per-renderer slot, like the
   collision memory. Without this, a mid-playback opacity change, an `nv_sign`
   mark or a split toggle hands back stale frames, and the split merge order
   breaks on every cache hit (the tests below fail on a port without it).
3. **Moving vector clip on giant runs (edge modes).** See the follow-up below.

The old hybrid's own moving-clip guard (`ASS_NV_CLIP_CROP`) is gone: mpvNova
`fd53bbe`/`95f8e7b` added the same guard upstream (`clip_window_moving`, keyed
also by position, blur and frame time).

## Checks for 6a7c6c9 (01/12/2026; the 25/11 checks for b620927 are below)

- `verify.c` (C vs SIMD, 1/4 blur threads, dialogue opacity, split, signs):
  **passes** on x86_64 (event threads 1 and 4, `EDGES` 0 and 1) and on armv7
  under qemu with both engines (`ASS_NV_ARMV7=nova|nv`, event threads 1 and 4).
- New mid-playback check (`bench/nvcache.c`): one renderer playing a track while the opacity,
  `nv_sign` marks, dialogue skip and split pass change every 6 frames gives the
  same frames as a fresh renderer with that setting (310 frames x86_64, 151
  armv7; `EDGES` 0 and 1; event threads 1 and 4).
- libass `checkasm` on armv7 (qemu), both engines, seeds 1/22/333: all 38 pass.
- Byte compare against stock 0.17.5, all 8 tracks: the new hybrid is
  **identical** on x86_64 (2400 frames) and armv7 (1410 frames), as are the old
  hybrid and plain mpvNova 6a7c6c9. Only `EDGES=1` changes pixels (as before).
- The app's libass tests that build here (`ass_indice`, `ass_matriz`,
  `ass_trava_gl`, `ass_pasta_fontes`, `asssinais`, `legenda_arabe_lotes`,
  `legenda_idle_ass`, `mkvass_alem_teto`, `tailandes_ass`) pass the same on
  the old and new hybrid; `assrender.c`, `assperf.c`, `mkvass.c` compile against
  the new header with `-DNV_TPK`, `-DNV_TPK -DNV_TPK40`, `-DNV_ANDROID`.

### Speed, x86_64 (4 vCPU container, whole-track ms, best of 3, two rounds)

| Build | default threads | 1 thread | `EDGES=1` |
|---|---|---|---|
| old hybrid (b620927) | 1643 / 1635 | 1512 / 1621 | 1161 / 1074 |
| new hybrid (6a7c6c9) | 1869 / 1845 | **1441 / 1427** | 2554 / 2604 |

x86 is not the TV; run `libass-bench.yml` on the real ARM runner before
release. Follow-up (01/12/2026), both understood:
- **Threads**: upstream uses a cautious, mostly serial dispatch when
  `LIBASS_RENDER_THREADS` is unset and always-parallel when it is set. The app
  always sets it (`assrender_fios_ambiente`), so the "default threads" column
  above is a mode Nuvio never runs. With the variable set to 4: old hybrid
  1108 ms, new 1053 ms.
- **`EDGES=1`**: upstream `5583460` crops "giant" blurred runs to their vector
  clip, unquantized in edge modes, so a moving clip re-blurs every frame.
  **Patched (3rd addition)**: such runs also go through `composite_clip_moving`.
  All 8 tracks, 4 threads, `EDGES=1`: 2688 -> 992 ms (2.0.9: 1115); frames
  identical to upstream in both modes; verify.c and nvcache.c pass. Worth
  reporting upstream.

## Checks for b620927 (all run, 25/11/2026)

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

## b620927: speed (x86_64 here, 4 cores; ms for the whole track, single thread)

| Track | Stock | mpvNova | Hybrid |
|---|---|---|---|
| clipwipe (blurred drawing, moving clip) | 184 | 574 | 198 |
| signs (4 moving blurred signs per frame) | 620 | 1064 | 587 |
| heavy (signs + clip + karaoke + dialogue) | 1045 | 1406 | 997 |
| fx (karaoke template, ~200 events on screen) | 144 | 100 | 106 |

## b620927: speed on a real ARM core (GitHub arm64 runner, Neoverse N2, 4 cores; armv7 code ran natively)

`.github/workflows/libass-bench.yml`, run 45529408672. Whole-track ms, best of 3,
armv7 build (what every .tpk runs). The TV's cores are slower; the ratios are
what to look at.

| Track | Stock | Ours today (3 blur threads) | mpvNova (default threads) | Hybrid, our engine | Hybrid, mpvNova engine |
|---|---|---|---|---|---|
| clipwipe | 355 | 405 | 693 | 380 | 333 |
| signs | 1364 | 942 | 1207 | 986 | 689 |
| heavy | 2645 | 1861 | 1991 | 1321 | 1327 |
| fx (many events) | 253 | 224 | 71 | 87 | 72 |
| all 8 tracks | 4930 | 3700 | 4138 | 2971 | **2598** |

Hybrid with mpvNova's engine: 30 % less libass time than today's .tpk and
47 % less than stock, with the same bytes. Performance mode (`EDGES=1`)
would only save another 4 % and changes every frame, so it stays off.
