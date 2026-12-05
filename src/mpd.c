// MPEG-DASH MPD (live) for the Live TV proxy. See mpd.h.
#include "mpd.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

// availabilityStartTime absent or unreadable. 1970-01-01T00:00:00Z (0 ms) is a
// real value many packagers use, so 0 cannot mean "none".
#define MPD_SEM_DATA LLONG_MIN

#define MPD_S_MAX 160   // SegmentTimeline <S> kept (the newest; t is made absolute as they are read)

typedef struct { long long t, d, r, idx0; } MpdS;

typedef struct {
  char media[512], init[512];
  long long timescale, pto, startNumber, duration;
  int temTimeline, nS;
  long long tProx, idxProx;       // where the next <S> without @t starts
  MpdS s[MPD_S_MAX];
} MpdModelo;

typedef struct {
  MpdModelo tpl;
  char base[1024], id[96], codecs[48];
  long banda;
  int largura, altura, tipo;      // tipo: 1 video, 2 audio
  int conjunto;                   // AdaptationSet index (audio: the first set wins)
} MpdRep;

typedef struct {
  const char *inicio;             // the '<'
  const char *nome; size_t nn;    // local name (prefix dropped)
  const char *attrs, *attrsFim;
  int fecha, vazio;
  const char *depois;             // right after '>'
} MpdTag;

// --- XML ------------------------------------------------------------------------
static const char *mpdTag(const char *p, const char *fim, MpdTag *t) {
  for (;;) {
    const char *q;
    while (p < fim && *p != '<') p++;
    if (p + 1 >= fim) return NULL;
    if (p + 3 < fim && !memcmp(p, "<!--", 4)) {
      for (q = p + 4; q + 2 < fim && memcmp(q, "-->", 3); q++) {}
      p = q + 3;
      continue;
    }
    if (p[1] == '?' || p[1] == '!') {
      for (q = p + 2; q < fim && *q != '>'; q++) {}
      p = q + 1;
      continue;
    }
    memset(t, 0, sizeof *t);
    t->inicio = p;
    p++;
    if (*p == '/') { t->fecha = 1; p++; }
    t->nome = p;
    while (p < fim && !isspace((unsigned char)*p) && *p != '>' && *p != '/') p++;
    t->nn = (size_t)(p - t->nome);
    { const char *dp = memchr(t->nome, ':', t->nn);
      if (dp) { t->nn -= (size_t)(dp + 1 - t->nome); t->nome = dp + 1; } }
    t->attrs = p;
    // '>' inside a quoted value does not close the tag.
    { char aspas = 0;
      while (p < fim && (aspas || *p != '>')) {
        if (aspas) { if (*p == aspas) aspas = 0; }
        else if (*p == '"' || *p == '\'') aspas = *p;
        p++;
      } }
    if (p >= fim) return NULL;
    t->attrsFim = p;
    t->vazio = p > t->attrs && p[-1] == '/';
    t->depois = p + 1;
    return t->depois;
  }
}

static int mpdE(const MpdTag *t, const char *nome) {
  return t->nn == strlen(nome) && !memcmp(t->nome, nome, t->nn);
}

// XML text (value or element body) with the five entities decoded.
static void mpdTexto(const char *p, const char *f, char *d, size_t n) {
  size_t u = 0;
  static const char *const ent[][2] = { {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"} };
  if (!n) return;
  while (p < f && isspace((unsigned char)*p)) p++;
  while (f > p && isspace((unsigned char)f[-1])) f--;
  while (p < f && u + 1 < n) {
    size_t k, e;
    for (e = 0; e < 5; e++) {
      k = strlen(ent[e][0]);
      if ((size_t)(f - p) >= k && !memcmp(p, ent[e][0], k)) break;
    }
    if (e < 5) { d[u++] = ent[e][1][0]; p += strlen(ent[e][0]); }
    else d[u++] = *p++;
  }
  d[u] = 0;
}

static int mpdAttr(const MpdTag *t, const char *nome, char *d, size_t n) {
  const char *p = t->attrs, *f = t->attrsFim;
  size_t k = strlen(nome);
  while (p < f) {
    const char *a, *b, *dp;
    char aspas;
    while (p < f && (isspace((unsigned char)*p) || *p == '/')) p++;
    a = p;
    while (p < f && *p != '=' && !isspace((unsigned char)*p)) p++;
    b = p;
    while (p < f && isspace((unsigned char)*p)) p++;
    if (p >= f || *p != '=') return 0;
    p++;
    while (p < f && isspace((unsigned char)*p)) p++;
    if (p >= f || (*p != '"' && *p != '\'')) return 0;
    aspas = *p++;
    { const char *v = p;
      while (p < f && *p != aspas) p++;
      if (p >= f) return 0;
      dp = memchr(a, ':', (size_t)(b - a));
      if (dp) a = dp + 1;
      if ((size_t)(b - a) == k && !memcmp(a, nome, k)) { mpdTexto(v, p, d, n); return 1; } }
    p++;
  }
  return 0;
}

static long long mpdNum(const MpdTag *t, const char *nome, long long padrao) {
  char v[40];
  return mpdAttr(t, nome, v, sizeof v) && *v ? strtoll(v, NULL, 10) : padrao;
}

// ISO 8601 duration ("PT2.000S", "P1DT1H", "PT1M30S") in seconds.
static double mpdDuracao(const char *s) {
  double tot = 0, v;
  int tempo = 0;
  char *f;
  if (*s != 'P') return 0;
  for (s++; *s;) {
    if (*s == 'T') { tempo = 1; s++; continue; }
    v = strtod(s, &f);
    if (f == s) break;
    s = f;
    switch (*s) {
      case 'Y': tot += v * 365 * 86400; break;
      case 'M': tot += tempo ? v * 60 : v * 30 * 86400; break;
      case 'W': tot += v * 7 * 86400; break;
      case 'D': tot += v * 86400; break;
      case 'H': tot += v * 3600; break;
      case 'S': tot += v; break;
      default: return tot;
    }
    s++;
  }
  return tot;
}

// "2024-01-02T03:04:05.678Z" / "+05:30": ms since 1970 (MPD_SEM_DATA when unreadable).
static long long mpdData(const char *s) {
  int a, me, d, h = 0, mi = 0, n = 0;
  double se = 0;
  long long dias, ms;
  const char *z;
  if (sscanf(s, "%d-%d-%dT%d:%d:%lf%n", &a, &me, &d, &h, &mi, &se, &n) < 3) return MPD_SEM_DATA;
  // days from civil (Howard Hinnant)
  { int y = a - (me <= 2);
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (unsigned)((153 * (me + (me > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    dias = (long long)era * 146097 + (long long)doe - 719468; }
  ms = ((dias * 24 + h) * 60 + mi) * 60000LL + (long long)(se * 1000.0 + 0.5);
  z = n ? s + n : "";
  if (*z == '+' || *z == '-') {
    int oh = 0, om = 0;
    if (sscanf(z + 1, "%d:%d", &oh, &om) >= 1) ms -= (*z == '+' ? 1 : -1) * (oh * 60 + om) * 60000LL;
  }
  return ms;
}

static void mpdJuntar(const char *base, const char *rel, char *dst, size_t n) {
  size_t semQuery = strcspn(base, "?#"), barra = 0, i;
  if (!strncmp(rel, "http://", 7) || !strncmp(rel, "https://", 8)) { snprintf(dst, n, "%s", rel); return; }
  if (rel[0] == '/' && rel[1] == '/') {
    const char *h = strstr(base, "://");
    snprintf(dst, n, "%.*s%s", h ? (int)(h - base + 1) : 0, base, rel);
    return;
  }
  if (rel[0] == '/') {
    const char *h = strstr(base, "://"), *b = h ? strchr(h + 3, '/') : NULL;
    snprintf(dst, n, "%.*s%s", b ? (int)(b - base) : (int)semQuery, base, rel);
    return;
  }
  for (i = 0; i < semQuery; i++) if (base[i] == '/') barra = i;
  snprintf(dst, n, "%.*s/%s", (int)barra, base, rel);
}

// $RepresentationID$ $Bandwidth$ $Number$ $Time$ (with %0Nd) and $$.
static void mpdSubst(const char *m, const MpdRep *r, long long num, long long tempo, char *d, size_t n) {
  size_t u = 0;
  if (!n) return;
  while (*m && u + 1 < n) {
    const char *f;
    char nome[24], fmt[12] = "%lld", tmp[128];
    long long v;
    size_t k;
    if (*m != '$' || !(f = strchr(m + 1, '$'))) { d[u++] = *m++; continue; }
    if (f == m + 1) { d[u++] = '$'; m += 2; continue; }
    k = (size_t)(f - m - 1);
    if (k >= sizeof nome) { d[u++] = *m++; continue; }
    memcpy(nome, m + 1, k); nome[k] = 0;
    { char *pc = strchr(nome, '%');
      if (pc) {
        int w = 0;
        if (sscanf(pc, "%%0%dd", &w) == 1 && w > 0 && w < 20) snprintf(fmt, sizeof fmt, "%%0%dlld", w);
        *pc = 0;
      } }
    if (!strcmp(nome, "RepresentationID")) snprintf(tmp, sizeof tmp, "%s", r->id);
    else {
      if (!strcmp(nome, "Number")) v = num;
      else if (!strcmp(nome, "Time")) v = tempo;
      else if (!strcmp(nome, "Bandwidth")) v = r->banda;
      else { d[u++] = *m++; continue; }
      snprintf(tmp, sizeof tmp, fmt, v);
    }
    k = strlen(tmp);
    if (u + k >= n) break;
    memcpy(d + u, tmp, k); u += k;
    m = f + 1;
  }
  d[u] = 0;
}

// --- SegmentTemplate / SegmentTimeline ------------------------------------------
static void mpdModelo(MpdModelo *t, const MpdTag *g) {
  char v[512];
  if (mpdAttr(g, "media", v, sizeof v)) snprintf(t->media, sizeof t->media, "%s", v);
  if (mpdAttr(g, "initialization", v, sizeof v)) snprintf(t->init, sizeof t->init, "%s", v);
  t->timescale = mpdNum(g, "timescale", t->timescale);
  t->pto = mpdNum(g, "presentationTimeOffset", t->pto);
  t->startNumber = mpdNum(g, "startNumber", t->startNumber);
  t->duration = mpdNum(g, "duration", t->duration);
}

static void mpdS(MpdModelo *t, const MpdTag *g) {
  long long tt = mpdNum(g, "t", -1), d = mpdNum(g, "d", 0), r = mpdNum(g, "r", 0);
  MpdS *ant = t->nS ? &t->s[(t->nS - 1) % MPD_S_MAX] : NULL;
  if (d <= 0) return;
  if (tt < 0) tt = t->tProx;
  // A previous r=-1 runs up to this <S>'s @t.
  if (ant && ant->r < 0) {
    ant->r = ant->d > 0 && tt > ant->t ? (tt - ant->t) / ant->d - 1 : 0;
    if (ant->r < 0) ant->r = 0;
    t->idxProx = ant->idx0 + ant->r + 1;
  }
  { MpdS *s = &t->s[t->nS % MPD_S_MAX];
    s->t = tt; s->d = d; s->r = r; s->idx0 = t->idxProx;
    t->nS++; }
  if (r >= 0) { t->tProx = tt + d * (r + 1); t->idxProx += r + 1; }
}

static int mpdMelhorVideo(const MpdRep *c, const MpdRep *b, int alvo) {
  int ca = !strncmp(c->codecs, "avc", 3), ba = !strncmp(b->codecs, "avc", 3);
  if (ca != ba) return ca;            // H.264 first: the 2018-2020 TVs
  if (alvo) {
    int dc = abs(c->altura - alvo), db = abs(b->altura - alvo);
    if (dc != db) return dc < db;
  } else if (c->altura != b->altura) return c->altura > b->altura;
  return c->banda > b->banda;
}

static int mpdMelhorAudio(const MpdRep *c, const MpdRep *b) {
  int ca = !strncmp(c->codecs, "mp4a", 4), ba = !strncmp(b->codecs, "mp4a", 4);
  if (ca != ba) return ca;            // AAC first: the TS mux adds ADTS for it
  if (c->conjunto != b->conjunto) return c->conjunto < b->conjunto;
  return c->banda > b->banda;
}

static int mpdLista(const MpdRep *r, MpdTrilha *tr, int dinamico, long long astMs, double inicioS,
                    long long agoraMs, char *modelo, size_t nm, char *erro, size_t ne) {
  const MpdModelo *t = &r->tpl;
  long long ts = t->timescale > 0 ? t->timescale : 1, sn = t->startNumber;
  int porNumero = strstr(t->media, "$Number") != NULL;
  char rel[1024];
  memset(tr, 0, sizeof *tr);
  tr->largura = r->largura; tr->altura = r->altura; tr->banda = r->banda;
  snprintf(tr->codecs, sizeof tr->codecs, "%s", r->codecs);
  snprintf(tr->rep, sizeof tr->rep, "%s", r->id);
  if (!t->media[0]) { snprintf(erro, ne, "rep %s sem SegmentTemplate@media (SegmentBase/SegmentList)", r->id); return 0; }
  if (t->init[0]) { mpdSubst(t->init, r, sn, 0, rel, sizeof rel); mpdJuntar(r->base, rel, tr->init, sizeof tr->init); }
  if (t->temTimeline && t->nS > 0) {
    int ini = t->nS > MPD_S_MAX ? t->nS - MPD_S_MAX : 0, i;
    long long aoVivo = -1;
    MpdS *ult = (MpdS *)&t->s[(t->nS - 1) % MPD_S_MAX];
    MpdS ultimo = *ult;
    snprintf(modelo, nm, "timeline");
    // r=-1 on the last <S>: up to the live edge on the clock.
    if (ultimo.r < 0) {
      if (dinamico && astMs != MPD_SEM_DATA && agoraMs > astMs) {
        aoVivo = (long long)(((double)(agoraMs - astMs) / 1000.0 - inicioS) * (double)ts) + t->pto;
        ultimo.r = ultimo.d > 0 && aoVivo > ultimo.t ? (aoVivo - ultimo.t) / ultimo.d - 1 : 0;
        if (ultimo.r < 0) ultimo.r = 0;
      } else ultimo.r = 0;
    }
    // From the newest backwards, MPD_SEG_MAX at most; then oldest first.
    { long long tt[MPD_SEG_MAX], dd[MPD_SEG_MAX], nn[MPD_SEG_MAX];
      int k = 0;
      for (i = t->nS - 1; i >= ini && k < MPD_SEG_MAX; i--) {
        const MpdS *s = i == t->nS - 1 ? &ultimo : &t->s[i % MPD_S_MAX];
        for (long long j = s->r; j >= 0 && k < MPD_SEG_MAX; j--) {
          tt[k] = s->t + j * s->d; dd[k] = s->d; nn[k] = sn + s->idx0 + j; k++;
        }
      }
      for (i = 0; i < k; i++) {
        int o = k - 1 - i;
        mpdSubst(t->media, r, nn[o], tt[o], rel, sizeof rel);
        mpdJuntar(r->base, rel, tr->uri[i], sizeof tr->uri[i]);
        tr->id[i] = porNumero ? nn[o] : tt[o];
      }
      tr->n = k;
      if (k) tr->duracao = (double)dd[0] / (double)ts; }
    return tr->n > 0;
  }
  if (t->duration > 0) {
    long long ult, i0, i;
    double dur = (double)t->duration / (double)ts;
    snprintf(modelo, nm, "duracao");
    if (!dinamico || astMs == MPD_SEM_DATA) { snprintf(erro, ne, "rep %s: @duration sem MPD ao vivo (VOD nao coberto)", r->id); return 0; }
    // Complete segments up to now; ten of them.
    ult = sn + (long long)(((double)(agoraMs - astMs) / 1000.0 - inicioS) / dur) - 1;
    if (ult < sn) ult = sn;
    i0 = ult - 9 < sn ? sn : ult - 9;
    for (i = i0; i <= ult && tr->n < MPD_SEG_MAX; i++) {
      mpdSubst(t->media, r, i, (i - sn) * t->duration + t->pto, rel, sizeof rel);
      mpdJuntar(r->base, rel, tr->uri[tr->n], sizeof tr->uri[0]);
      tr->id[tr->n++] = i;
    }
    tr->duracao = dur;
    return tr->n > 0;
  }
  snprintf(erro, ne, "rep %s: SegmentTemplate sem SegmentTimeline nem @duration", r->id);
  return 0;
}

int mpd_ler(const char *xml, size_t n, const char *url, int alturaAlvo, long long agoraMs, Mpd *m) {
  const char *p, *fim = xml + n, *ultimoPeriodo = NULL;
  MpdTag g;
  char baseMpd[1024], basePer[1024], baseAs[1024], v[512], tipo[48];
  long long astMs = MPD_SEM_DATA;
  double inicioS = 0;
  int naRaiz = 0, conjunto = -1, noAs = 0, noRep = 0, temV = 0, temA = 0, achouBase = 0;
  MpdModelo *alvoS = NULL;
  struct { MpdModelo per, as; MpdRep rep, video, audio; char asMime[48], asTipo[16], asCodecs[48]; } *w;
  memset(m, 0, sizeof *m);
  if (!xml || !n) { snprintf(m->erro, sizeof m->erro, "MPD vazio"); return 0; }
  if (!(w = calloc(1, sizeof *w))) { snprintf(m->erro, sizeof m->erro, "sem memoria"); return 0; }
  snprintf(baseMpd, sizeof baseMpd, "%s", url ? url : "");
  // 1) <MPD>, its own BaseURL and where the last <Period> starts.
  for (p = xml; (p = mpdTag(p, fim, &g)) != NULL;) {
    if (g.fecha) continue;
    if (mpdE(&g, "MPD")) {
      naRaiz = 1;
      if (mpdAttr(&g, "type", v, sizeof v)) m->dinamico = !strcmp(v, "dynamic");
      if (mpdAttr(&g, "availabilityStartTime", v, sizeof v)) astMs = mpdData(v);
      if (mpdAttr(&g, "minimumUpdatePeriod", v, sizeof v)) m->atualizar = (int)(mpdDuracao(v) + 0.999);
    } else if (mpdE(&g, "Period")) {
      m->periodos++;
      ultimoPeriodo = g.inicio;
    } else if (mpdE(&g, "BaseURL") && naRaiz && !m->periodos && !achouBase && !g.vazio) {
      const char *f = memchr(g.depois, '<', (size_t)(fim - g.depois));
      char rel[1024];
      mpdTexto(g.depois, f ? f : fim, rel, sizeof rel);
      if (*rel) { char b[1024]; mpdJuntar(baseMpd, rel, b, sizeof b); snprintf(baseMpd, sizeof baseMpd, "%s", b); }
      achouBase = 1;
    }
  }
  if (!naRaiz) { snprintf(m->erro, sizeof m->erro, "nao e MPD"); free(w); return 0; }
  if (!ultimoPeriodo) { snprintf(m->erro, sizeof m->erro, "MPD sem Period"); free(w); return 0; }
  // 2) The last Period.
  snprintf(basePer, sizeof basePer, "%s", baseMpd);
  baseAs[0] = 0;
  w->per.timescale = 1; w->per.startNumber = 1;
  for (p = ultimoPeriodo; (p = mpdTag(p, fim, &g)) != NULL;) {
    if (g.fecha) {
      if (mpdE(&g, "Period")) break;
      if (mpdE(&g, "SegmentTimeline") || mpdE(&g, "SegmentTemplate")) alvoS = NULL;
      else if (mpdE(&g, "AdaptationSet")) noAs = 0;
      else if (mpdE(&g, "Representation") && noRep) {
        goto avaliar;
      }
      continue;
    }
    if (mpdE(&g, "Period")) {
      if (mpdAttr(&g, "start", v, sizeof v)) inicioS = mpdDuracao(v);
    } else if (mpdE(&g, "BaseURL") && !g.vazio) {
      const char *f = memchr(g.depois, '<', (size_t)(fim - g.depois));
      char rel[1024], *dst = noRep ? w->rep.base : noAs ? baseAs : basePer;
      const char *de = noRep ? baseAs : noAs ? basePer : baseMpd;
      mpdTexto(g.depois, f ? f : fim, rel, sizeof rel);
      if (*rel) mpdJuntar(de, rel, dst, 1024);
    } else if (mpdE(&g, "AdaptationSet")) {
      noAs = 1; conjunto++;
      w->as = w->per;
      snprintf(baseAs, sizeof baseAs, "%s", basePer);
      w->asMime[0] = w->asTipo[0] = w->asCodecs[0] = 0;
      mpdAttr(&g, "mimeType", w->asMime, sizeof w->asMime);
      mpdAttr(&g, "contentType", w->asTipo, sizeof w->asTipo);
      mpdAttr(&g, "codecs", w->asCodecs, sizeof w->asCodecs);
    } else if (mpdE(&g, "SegmentTemplate")) {
      MpdModelo *t = noRep ? &w->rep.tpl : noAs ? &w->as : &w->per;
      mpdModelo(t, &g);
      alvoS = g.vazio ? NULL : t;
    } else if (mpdE(&g, "SegmentTimeline") && alvoS) {
      alvoS->temTimeline = 1; alvoS->nS = 0; alvoS->tProx = 0; alvoS->idxProx = 0;
    } else if (mpdE(&g, "S") && alvoS && alvoS->temTimeline) {
      mpdS(alvoS, &g);
    } else if (mpdE(&g, "Representation")) {
      memset(&w->rep, 0, sizeof w->rep);
      w->rep.tpl = noAs ? w->as : w->per;
      snprintf(w->rep.base, sizeof w->rep.base, "%s", noAs ? baseAs : basePer);
      mpdAttr(&g, "id", w->rep.id, sizeof w->rep.id);
      w->rep.banda = (long)mpdNum(&g, "bandwidth", 0);
      w->rep.largura = (int)mpdNum(&g, "width", 0);
      w->rep.altura = (int)mpdNum(&g, "height", 0);
      if (!mpdAttr(&g, "codecs", w->rep.codecs, sizeof w->rep.codecs))
        snprintf(w->rep.codecs, sizeof w->rep.codecs, "%s", w->asCodecs);
      if (!mpdAttr(&g, "mimeType", tipo, sizeof tipo)) snprintf(tipo, sizeof tipo, "%s", w->asMime);
      w->rep.conjunto = conjunto;
      w->rep.tipo = !strncmp(tipo, "video", 5) ? 1 : !strncmp(tipo, "audio", 5) ? 2 :
                    !strcmp(w->asTipo, "video") ? 1 : !strcmp(w->asTipo, "audio") ? 2 :
                    !strncmp(w->rep.codecs, "avc", 3) || !strncmp(w->rep.codecs, "hvc", 3) ||
                    !strncmp(w->rep.codecs, "hev", 3) ? 1 :
                    !strncmp(w->rep.codecs, "mp4a", 4) || !strncmp(w->rep.codecs, "ac-3", 4) ||
                    !strncmp(w->rep.codecs, "ec-3", 4) ? 2 : 0;
      noRep = 1;
      if (g.vazio) goto avaliar;
    }
    continue;
  avaliar:
    noRep = 0;
    if (w->rep.tipo == 1 && (!temV || mpdMelhorVideo(&w->rep, &w->video, alturaAlvo))) { w->video = w->rep; temV = 1; }
    else if (w->rep.tipo == 2 && (!temA || mpdMelhorAudio(&w->rep, &w->audio))) { w->audio = w->rep; temA = 1; }
  }
  if (!temV) { snprintf(m->erro, sizeof m->erro, "MPD sem Representation de video"); free(w); return 0; }
  if (!mpdLista(&w->video, &m->video, m->dinamico, astMs, inicioS, agoraMs, m->modelo, sizeof m->modelo,
                m->erro, sizeof m->erro)) { free(w); return 0; }
  m->temVideo = 1;
  if (temA) {
    char modelo[16], erro[112];
    m->temAudio = mpdLista(&w->audio, &m->audio, m->dinamico, astMs, inicioS, agoraMs, modelo, sizeof modelo,
                           erro, sizeof erro);
    if (!m->temAudio) snprintf(m->erro, sizeof m->erro, "audio: %s", erro);
  }
  m->alvo = (int)(m->video.duracao + 0.999);
  if (m->alvo < 1) m->alvo = 1;
  if (m->alvo > 10) m->alvo = 10;
  free(w);
  return 1;
}

void mpd_descrever(const Mpd *m, char *dst, size_t n) {
  int u = snprintf(dst, n, "video %s %dx%d %ld kbps (rep %s)", m->video.codecs[0] ? m->video.codecs : "?",
                   m->video.largura, m->video.altura, m->video.banda / 1000, m->video.rep);
  if (u < 0 || (size_t)u >= n) return;
  if (m->temAudio)
    u += snprintf(dst + u, n - (size_t)u, " | audio %s %ld kbps (rep %s)", m->audio.codecs[0] ? m->audio.codecs : "?",
                  m->audio.banda / 1000, m->audio.rep);
  else u += snprintf(dst + u, n - (size_t)u, " | sem audio a parte");
  if (u < 0 || (size_t)u >= n) return;
  snprintf(dst + u, n - (size_t)u, " | %s, %s, %d periodo(s), segmento %.1f s, janela %d", m->modelo,
           m->dinamico ? "ao vivo" : "estatico", m->periodos, m->video.duracao, m->video.n);
}
