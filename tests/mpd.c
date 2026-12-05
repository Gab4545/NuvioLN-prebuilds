// Unit tests for src/mpd.c (live DASH for the Live TV proxy). Run: tests/mpd.sh
#include "../src/mpd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int falhas;
#define OK(c, ...) do { if (!(c)) { falhas++; printf("FALHOU %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static Mpd m;

static int ler(const char *xml, const char *url, int alvo, long long agora) {
  return mpd_ler(xml, strlen(xml), url, alvo, agora, &m);
}

int main(void) {
  // A) JioTV-like: timeline $Time$ at AdaptationSet level, relative BaseURL,
  //    two video heights, AAC audio, entities, a text set to ignore.
  const char *a =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- gerado -->\n"
    "<MPD xmlns=\"urn:mpeg:dash:schema:mpd:2011\" xmlns:cenc=\"urn:mpeg:cenc:2013\" type=\"dynamic\" "
    "availabilityStartTime=\"1970-01-01T00:00:00Z\" minimumUpdatePeriod=\"PT4S\">\n"
    " <Period id=\"p0\" start=\"PT0S\">\n"
    "  <BaseURL>dash/</BaseURL>\n"
    "  <AdaptationSet mimeType=\"video/mp4\" segmentAlignment=\"true\">\n"
    "   <ContentProtection schemeIdUri=\"urn:mpeg:dash:mp4protection:2011\" value=\"cenc\" cenc:default_KID=\"3c788870-aa11-bb22-cc33-dd44ee55ff66\"/>\n"
    "   <SegmentTemplate timescale=\"90000\" initialization=\"$RepresentationID$/init.mp4?a=1&amp;b=2\" media=\"$RepresentationID$/t$Time$.m4s\">\n"
    "    <SegmentTimeline><S t=\"900000\" d=\"360000\" r=\"2\"/><S d=\"360000\"/></SegmentTimeline>\n"
    "   </SegmentTemplate>\n"
    "   <Representation id=\"v360\" bandwidth=\"800000\" width=\"640\" height=\"360\" codecs=\"avc1.4d401e\"/>\n"
    "   <Representation id=\"v720\" bandwidth=\"2400000\" width=\"1280\" height=\"720\" codecs=\"avc1.64001f\"/>\n"
    "  </AdaptationSet>\n"
    "  <AdaptationSet contentType=\"text\" mimeType=\"application/mp4\"><Representation id=\"t1\" codecs=\"stpp\"/></AdaptationSet>\n"
    "  <AdaptationSet mimeType=\"audio/mp4\" lang=\"hi\">\n"
    "   <SegmentTemplate timescale=\"48000\" initialization=\"$RepresentationID$/init.mp4\" media=\"$RepresentationID$/t$Time$.m4s\">\n"
    "    <SegmentTimeline><S t=\"480000\" d=\"192000\" r=\"3\"/></SegmentTimeline>\n"
    "   </SegmentTemplate>\n"
    "   <Representation id=\"a128\" bandwidth=\"128000\" codecs=\"mp4a.40.2\"/>\n"
    "  </AdaptationSet>\n"
    " </Period>\n</MPD>\n";
  OK(ler(a, "https://cdn.example/jtv/sun/302071.mpd?tok=x", 0, 0), "A: %s", m.erro);
  OK(m.dinamico && m.periodos == 1 && m.atualizar == 4, "A: dinamico/periodos/atualizar %d %d %d", m.dinamico, m.periodos, m.atualizar);
  OK(m.video.altura == 720 && !strcmp(m.video.rep, "v720"), "A: video %d %s", m.video.altura, m.video.rep);
  OK(!strcmp(m.video.init, "https://cdn.example/jtv/sun/dash/v720/init.mp4?a=1&b=2"), "A: init %s", m.video.init);
  OK(m.video.n == 4, "A: n %d", m.video.n);
  OK(!strcmp(m.video.uri[0], "https://cdn.example/jtv/sun/dash/v720/t900000.m4s"), "A: uri0 %s", m.video.uri[0]);
  OK(!strcmp(m.video.uri[3], "https://cdn.example/jtv/sun/dash/v720/t1980000.m4s"), "A: uri3 %s", m.video.uri[3]);
  OK(m.video.id[3] == 1980000 && m.video.id[0] < m.video.id[1], "A: id");
  OK(m.alvo == 4, "A: alvo %d", m.alvo);
  OK(m.temAudio && !strcmp(m.audio.rep, "a128") && m.audio.n == 4, "A: audio %d %s %d", m.temAudio, m.audio.rep, m.audio.n);
  OK(!strcmp(m.audio.uri[3], "https://cdn.example/jtv/sun/dash/a128/t1056000.m4s"), "A: audio uri3 %s", m.audio.uri[3]);
  // Resolution setting: nearest to 360.
  OK(ler(a, "https://cdn.example/x.mpd", 360, 0) && m.video.altura == 360, "A360: %d", m.video.altura);
  { char d[400]; ler(a, "https://cdn.example/x.mpd", 0, 0); mpd_descrever(&m, d, sizeof d);
    OK(strstr(d, "1280x720") && strstr(d, "mp4a.40.2") && !strstr(d, "cdn.example"), "descrever: %s", d); }

  // B) $Number$ with a timeline and startNumber, %05d, r=-1 on the clock,
  //    Representation-level template override, absolute BaseURL, prefixed tags.
  const char *b =
    "<mpd:MPD xmlns:mpd=\"urn:mpeg:dash:schema:mpd:2011\" type='dynamic' availabilityStartTime='2024-01-01T00:00:00Z'>"
    "<mpd:BaseURL>https://edge.example/live/</mpd:BaseURL>"
    "<mpd:Period start='PT10S'><mpd:AdaptationSet contentType='video'>"
    "<mpd:SegmentTemplate timescale='1000' startNumber='100' media='v_$Number%05d$.m4s' initialization='v_init.mp4'>"
    "<mpd:SegmentTimeline><mpd:S t='0' d='2000' r='-1'/></mpd:SegmentTimeline></mpd:SegmentTemplate>"
    "<mpd:Representation id='1' bandwidth='1000' height='1080' codecs='hvc1'/>"
    "<mpd:Representation id='2' bandwidth='900' height='540' codecs='avc1.4d'>"
    "<mpd:SegmentTemplate media='w_$Number%05d$_$Bandwidth$.m4s'/></mpd:Representation>"
    "</mpd:AdaptationSet></mpd:Period></mpd:MPD>";
  // 2024-01-01 = 1704067200 s; now = +10 s period start + 21 s -> t = 21000 ms: 10 complete 2 s segments (0..9).
  long long agora = 1704067200000LL + 10000 + 21000;
  OK(ler(b, "https://h.example/a/b.mpd", 0, agora), "B: %s", m.erro);
  OK(!strcmp(m.video.rep, "2"), "B: avc antes de hevc: %s", m.video.rep);
  OK(m.video.n == 10, "B: n %d", m.video.n);
  OK(!strcmp(m.video.uri[9], "https://edge.example/live/w_00109_900.m4s"), "B: uri9 %s", m.video.uri[9]);
  OK(!strcmp(m.video.init, "https://edge.example/live/v_init.mp4"), "B: init %s", m.video.init);
  OK(m.video.id[9] == 109 && !m.temAudio, "B: id %lld", m.video.id[9]);

  // C) @duration $Number$ from the clock (no timeline).
  const char *c =
    "<MPD type=\"dynamic\" availabilityStartTime=\"2024-01-01T00:00:00Z\"><Period start=\"PT0S\">"
    "<AdaptationSet mimeType=\"video/mp4\"><SegmentTemplate timescale=\"1\" duration=\"6\" startNumber=\"1\" "
    "media=\"/seg/$Number$.m4s\" initialization=\"/seg/init.m4s\"/>"
    "<Representation id=\"v\" bandwidth=\"1\" height=\"720\" codecs=\"avc1\"/></AdaptationSet></Period></MPD>";
  OK(ler(c, "http://h.example/dir/live.mpd", 0, 1704067200000LL + 60000), "C: %s", m.erro);
  OK(m.video.n == 10 && m.video.id[9] == 10, "C: n %d ult %lld", m.video.n, m.video.n ? m.video.id[m.video.n - 1] : -1);
  OK(!strcmp(m.video.uri[9], "http://h.example/seg/10.m4s") && !strcmp(m.modelo, "duracao"), "C: %s", m.video.uri[9]);

  // D) Two periods: the last one counts. SegmentBase only: refused with a reason.
  const char *d =
    "<MPD type=\"dynamic\"><Period id=\"1\"><AdaptationSet mimeType=\"video/mp4\">"
    "<SegmentTemplate media=\"old$Number$\" duration=\"1\"/><Representation id=\"old\" height=\"1\"/></AdaptationSet></Period>"
    "<Period id=\"2\"><AdaptationSet mimeType=\"video/mp4\"><Representation id=\"novo\" height=\"720\">"
    "<SegmentBase indexRange=\"0-100\"/></Representation></AdaptationSet></Period></MPD>";
  OK(!ler(d, "http://h/x.mpd", 0, 0) && strstr(m.erro, "novo") && strstr(m.erro, "SegmentBase"), "D: %s", m.erro);

  // E) Not an MPD / empty.
  OK(!ler("#EXTM3U\n", "http://h/x", 0, 0) && *m.erro, "E: %s", m.erro);
  OK(!mpd_ler("", 0, "http://h/x", 0, 0, &m), "E2");

  // F) Timeline whose middle <S> has r=-1 (runs to the next @t), then $Time$ ids keep rising.
  const char *f =
    "<MPD type=\"dynamic\"><Period><AdaptationSet mimeType=\"video/mp4\">"
    "<SegmentTemplate media=\"s$Time$\" initialization=\"i\"><SegmentTimeline>"
    "<S t=\"0\" d=\"10\" r=\"-1\"/><S t=\"50\" d=\"20\" r=\"1\"/></SegmentTimeline></SegmentTemplate>"
    "<Representation id=\"r\" codecs=\"avc1\"/></AdaptationSet></Period></MPD>";
  OK(ler(f, "http://h/p/x.mpd", 0, 0) && m.video.n == 7, "F: n %d %s", m.video.n, m.erro);
  OK(m.video.n == 7 && m.video.id[4] == 40 && m.video.id[5] == 50 && m.video.id[6] == 70, "F: ids");

  // G) availabilityStartTime at the epoch (1970-01-01T00:00:00Z, 0 ms) is a real
  //    value, not "absent": @duration counts from it, and r=-1 reaches the clock.
  const char *g =
    "<MPD type=\"dynamic\" availabilityStartTime=\"1970-01-01T00:00:00Z\"><Period start=\"PT0S\">"
    "<AdaptationSet mimeType=\"video/mp4\"><SegmentTemplate timescale=\"1\" duration=\"6\" startNumber=\"1\" "
    "media=\"/seg/$Number$.m4s\" initialization=\"/seg/init.m4s\"/>"
    "<Representation id=\"v\" bandwidth=\"1\" height=\"720\" codecs=\"avc1\"/></AdaptationSet></Period></MPD>";
  OK(ler(g, "http://h/live.mpd", 0, 60000) && m.video.n == 10 && m.video.id[9] == 10, "G: n %d %s", m.video.n, m.erro);
  const char *g2 =
    "<MPD type=\"dynamic\" availabilityStartTime=\"1970-01-01T00:00:00Z\"><Period start=\"PT0S\">"
    "<AdaptationSet mimeType=\"video/mp4\"><SegmentTemplate timescale=\"1\" media=\"s$Time$\" initialization=\"i\">"
    "<SegmentTimeline><S t=\"0\" d=\"6\" r=\"-1\"/></SegmentTimeline></SegmentTemplate>"
    "<Representation id=\"v\" codecs=\"avc1\"/></AdaptationSet></Period></MPD>";
  OK(ler(g2, "http://h/live.mpd", 0, 60000) && m.video.n == 10 && m.video.id[9] == 54, "G2: n %d ult %lld %s",
     m.video.n, m.video.n ? m.video.id[m.video.n - 1] : -1, m.erro);

  if (falhas) { printf("mpd: %d falha(s)\n", falhas); return 1; }
  printf("mpd: tudo ok\n");
  return 0;
}
