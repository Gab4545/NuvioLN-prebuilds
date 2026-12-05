// MPEG-DASH MPD (LIVE) FOR THE LIVE TV PROXY (CNC Verse, 05/12).
//
// The add-on's next version sends the JioTV+ .mpd itself, with the ClearKey
// keys in behaviorHints.clearKeys (what NuvioTV reads). The Samsung and LG
// players take neither DASH with ClearKey nor fMP4 on the old models, so the
// proxy reads the MPD, picks one video and one audio Representation, and feeds
// their init + segments to cenc_ts.c, which hands out continuous MPEG-TS (the
// same route as the converter's HLS).
//
// Covered: the last Period; BaseURL at every level; SegmentTemplate at Period,
// AdaptationSet or Representation level (inherited, overridden attribute by
// attribute) with SegmentTimeline ($Time$ or $Number$, r=-1 included) or with
// @duration ($Number$ from the clock, live only); $RepresentationID$,
// $Bandwidth$, $Number$, $Time$ with %0Nd widths, and $$.
// Not covered (error text says which): SegmentBase, SegmentList.
#ifndef NV_MPD_H
#define NV_MPD_H
#include <stddef.h>

#define MPD_SEG_MAX 64

typedef struct {
  int n;                          // segments, oldest first (the newest MPD_SEG_MAX)
  char init[1024];
  char uri[MPD_SEG_MAX][1024];
  // Monotonic id of each segment, to skip the ones already sent: $Number$
  // when the media template uses it, else the start time (timescale units).
  long long id[MPD_SEG_MAX];
  int largura, altura;
  long banda;
  char codecs[48], rep[96];
  double duracao;                 // the newest segment's duration (s)
} MpdTrilha;

typedef struct {
  int dinamico;                   // type="dynamic" (live)
  int periodos;                   // Periods in the MPD (the last one is read)
  int atualizar;                  // minimumUpdatePeriod (s), 0 when absent
  int temVideo, temAudio;
  int alvo;                       // seconds between refreshes (segment duration, rounded up)
  char modelo[16];                // "timeline", "duracao": how the segments were listed
  MpdTrilha video, audio;
  char erro[128];
} Mpd;

// Reads an MPD. `url` is its address after redirects (base of relative
// BaseURLs and templates). `alturaAlvo`: 0 = the highest video, else the
// nearest height (the Live TV resolution setting, as in the HLS variant pick).
// `agoraMs`: wall clock (ms since 1970) for r=-1 and @duration templates.
// 1 when at least a video track came out; 0 with m->erro filled otherwise.
int mpd_ler(const char *xml, size_t n, const char *url, int alturaAlvo, long long agoraMs, Mpd *m);
// "video avc1.64001f 1280x720 2400 kbps (rep 3) | audio mp4a.40.2 128 kbps (rep 5) | timeline, 6 s":
// for the log. No URL (tokens).
void mpd_descrever(const Mpd *m, char *dst, size_t n);

#endif
