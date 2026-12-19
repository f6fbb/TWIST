/*
 * libcw.c - libcw (libcw.h): the audio kept, decimated, and the decoder
 * of cwdec.c run over it.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libcw.h"
#include "cwdec.h"
#include "twdefs.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define CW_LIB_VERSION TW_VERSION

struct cwl_decoder {
    /* decimation: fs_in -> fs_in / dec, low-pass FIR (taps), its history */
    int    fs_in, dec, ntaps, phase;
    double *h;
    float  *hist;               /* the last ntaps - 1 input samples */
    /* the audio kept: a ring at fs = fs_in / dec */
    int    fs;
    double keep;
    float  *ring;
    long   cap, w, count;
    /* per zone searched (its centre): the samples pushed since its last
     * deep decode, the carriers' SNR and tone found then */
    struct { double fc; long fresh; double c_snr, c_freq; } z[4];
    int    nz;
    /* the last decode */
    cwl_text_t texts[1 + CW_MAX_TEXTS];
    int    ntexts;
    char   err[160];
};

TWL_API int         cwl_api_version(void) { return CWL_API_VERSION; }
TWL_API const char *cwl_version(void) { return CW_LIB_VERSION; }

TWL_API void cwl_settings_default(cwl_settings_t *s)
{
    s->f_center = 800;
    s->tol = 300;
    s->keep = 600;
}

TWL_API cwl_decoder *cwl_create(void)
{
    cwl_decoder *d = calloc(1, sizeof *d);
    if (d) d->keep = 600;
    return d;
}

static void release(cwl_decoder *d)
{
    free(d->h); free(d->hist); free(d->ring);
    d->h = NULL; d->hist = NULL; d->ring = NULL;
    d->fs_in = d->fs = 0; d->cap = d->w = d->count = 0; d->phase = 0;
}

TWL_API void cwl_destroy(cwl_decoder *d)
{
    if (!d) return;
    release(d);
    free(d);
}

TWL_API void cwl_clear(cwl_decoder *d)
{
    if (!d) return;
    d->w = d->count = 0; d->phase = 0; d->nz = 0;
    if (d->hist) memset(d->hist, 0, (d->ntaps - 1) * sizeof *d->hist);
    d->ntexts = 0;
}

TWL_API double cwl_held(const cwl_decoder *d)
{
    return d && d->fs ? (double)d->count / d->fs : 0;
}

TWL_API const char *cwl_last_error(const cwl_decoder *d) { return d ? d->err : ""; }

TWL_API const char *cwl_proto_name(int proto) { return proto == TWL_PROTO_CW ? "CW" : ""; }

/* a new input rate: the decimation and the ring for it */
static int setup(cwl_decoder *d, int fs_in)
{
    release(d);
    int dec = 1;
    if (fs_in > 12000) {                       /* the largest divisor <= fs/8000 */
        for (dec = fs_in / 8000; dec > 1 && fs_in % dec; dec--) ;
    }
    d->fs_in = fs_in; d->dec = dec; d->fs = fs_in / dec;
    if (dec > 1) {
        /* windowed sinc (Blackman), cut at 0.42 of the new rate */
        d->ntaps = 16 * dec + 1;
        d->h = malloc(d->ntaps * sizeof *d->h);
        d->hist = calloc(d->ntaps - 1, sizeof *d->hist);
        if (!d->h || !d->hist) goto oom;
        double fc = 0.42 / dec, sum = 0;
        int M = d->ntaps - 1;
        for (int i = 0; i <= M; i++) {
            double x = i - M / 2.0;
            double s = x == 0 ? 2 * fc : sin(2 * M_PI * fc * x) / (M_PI * x);
            double w = 0.42 - 0.5 * cos(2 * M_PI * i / M) + 0.08 * cos(4 * M_PI * i / M);
            d->h[i] = s * w; sum += d->h[i];
        }
        for (int i = 0; i <= M; i++) d->h[i] /= sum;
    } else d->ntaps = 1;
    d->cap = (long)(d->keep * d->fs);
    d->ring = malloc(d->cap * sizeof *d->ring);
    if (!d->ring) goto oom;
    d->w = d->count = 0; d->phase = 0; d->nz = 0;
    return 0;
oom:
    release(d);
    snprintf(d->err, sizeof d->err, "out of memory");
    return -1;
}

static void put(cwl_decoder *d, float v)
{
    d->ring[d->w] = v;
    d->w = (d->w + 1) % d->cap;
    if (d->count < d->cap) d->count++;
    for (int i = 0; i < d->nz; i++) d->z[i].fresh++;
}

TWL_API int cwl_push(cwl_decoder *d, const float *x, int n, int fs)
{
    if (!d) return -1;
    d->err[0] = 0;
    if (fs < 2000 || fs > 400000 || n < 0 || (n > 0 && !x)) {
        snprintf(d->err, sizeof d->err, "bad audio: %d samples at %d Hz", n, fs);
        return -1;
    }
    if (fs != d->fs_in || !d->ring) if (setup(d, fs)) return -1;
    if (d->dec == 1) {
        for (int i = 0; i < n; i++) put(d, x[i]);
        return 0;
    }
    /* the output sample k uses the ntaps inputs ending at k * dec */
    int H = d->ntaps - 1;
    for (int i = 0; i < n; i++) {
        if (++d->phase == d->dec) {
            d->phase = 0;
            double acc = d->h[0] * x[i];
            for (int j = 1; j <= H; j++) {
                int k = i - j;
                acc += d->h[j] * (k >= 0 ? x[k] : d->hist[H + k]);
            }
            put(d, (float)acc);
        }
    }
    /* the history: the last H input samples */
    if (n >= H) memcpy(d->hist, x + n - H, H * sizeof *x);
    else {
        memmove(d->hist, d->hist + n, (H - n) * sizeof *d->hist);
        memcpy(d->hist + H - n, x, n * sizeof *x);
    }
    return 0;
}

TWL_API int cwl_decode(cwl_decoder *d, const cwl_settings_t *s, twl_spot_t *spots, int max_spots)
{
    if (!d) return -1;
    d->err[0] = 0;
    d->ntexts = 0;
    cwl_settings_t def;
    if (!s) { cwl_settings_default(&def); s = &def; }
    double keep = s->keep < 60 ? 60 : s->keep > 1800 ? 1800 : s->keep;
    if (keep != d->keep) {                     /* a new length: start again */
        d->keep = keep;
        if (d->fs_in) { int f = d->fs_in; if (setup(d, f)) return -1; }
        return 0;
    }
    if (!d->ring || d->count < 10L * d->fs) return 0;
    float *a = malloc(d->count * sizeof *a);
    cw_result_t *r = malloc(sizeof *r), *rf = malloc(sizeof *rf);
    if (!a || !r || !rf) { free(a); free(r); free(rf); snprintf(d->err, sizeof d->err, "out of memory"); return -1; }
    long first = (d->w - d->count + d->cap) % d->cap, n1 = d->cap - first;
    if (n1 > d->count) n1 = d->count;
    memcpy(a, d->ring + first, n1 * sizeof *a);
    memcpy(a + n1, d->ring, (d->count - n1) * sizeof *a);
    /* 1. the fast reading (as the ear: a signal heard well, each copy
     * alone) over the last 2 minutes; 2. the deep decoding (the copies
     * of several cycles added: weak signals) over all of it, once 60 s
     * are kept and every 30 s of new audio */
    long nf = d->count < 120L * d->fs ? d->count : 120L * d->fs, off = d->count - nf;
    int rc = cw_fast(a + off, nf, d->fs, s->f_center, s->tol, rf, NULL);
    if (rc == 0 && rf->fixed_ok) { rf->t0 += (double)off / d->fs; rf->t1 += (double)off / d->fs; }
    memset(r, 0, sizeof *r);
    int zi = 0;
    while (zi < d->nz && d->z[zi].fc != s->f_center) zi++;
    if (zi == d->nz) {                          /* a new zone: decoded deep at once */
        if (d->nz < 4) d->nz++; else { memmove(d->z, d->z + 1, 3 * sizeof d->z[0]); zi = 3; }
        d->z[zi].fc = s->f_center; d->z[zi].fresh = d->count; d->z[zi].c_snr = d->z[zi].c_freq = 0;
    }
    if (rc == 0 && d->count >= 60L * d->fs && d->z[zi].fresh >= 30L * d->fs) {
        rc = cw_analyse(a, d->count, d->fs, s->f_center, s->tol, r, NULL);
        d->z[zi].fresh = 0;
        if (rc == 0) { d->z[zi].c_snr = r->ncarriers > 0 ? r->snr : 0; d->z[zi].c_freq = r->ncarriers > 0 ? r->freq : 0; }
    }
    free(a);
    if (rc < 0) { free(r); free(rf); snprintf(d->err, sizeof d->err, "out of memory"); return -1; }
    /* the fast reading's CALL LOC first; the deep one's against it: none */
    if (rf->fixed_ok) {
        if (r->fixed_ok && strcmp(r->fixed, rf->fixed)) { r->fixed_ok = 0; rf->fixed_ok = 0; }
        else {
            snprintf(r->fixed, sizeof r->fixed, "%s", rf->fixed);
            r->fixed_ok = 1; r->t0 = rf->t0; r->t1 = rf->t1;
            /* (the SNR: the carriers' when the deep decoding found them - the
             * convention; else the fast reading's, on the elements) */
            r->snr = d->z[zi].c_freq > 0 && fabs(d->z[zi].c_freq - rf->freq) < 3 ? d->z[zi].c_snr : rf->snr;
            r->freq = rf->freq; r->unit = rf->unit;
        }
    }
    free(rf);
    int ns = 0;
    if (r->fixed[0]) {
        cwl_text_t *t = &d->texts[d->ntexts++];
        memset(t, 0, sizeof *t);
        t->kind = 0; t->ok = r->fixed_ok; t->start = r->t0; t->end = r->t1;
        t->freq = r->freq; t->snr = r->snr; t->wpm = r->unit > 0 ? 1.2 / r->unit : 0;
        snprintf(t->text, sizeof t->text, "%s", r->fixed);
        if (r->fixed_ok && max_spots > 0 && spots) {
            twl_spot_t *p = &spots[ns++];
            memset(p, 0, sizeof *p);
            const char *sp = strchr(r->fixed, ' ');
            int lc = sp ? (int)(sp - r->fixed) : (int)strlen(r->fixed);
            if (lc > (int)sizeof p->call - 1) lc = sizeof p->call - 1;
            memcpy(p->call, r->fixed, lc);
            if (sp) snprintf(p->loc, sizeof p->loc, "%s", sp + 1);
            p->proto = TWL_PROTO_CW;
            p->start = r->t0; p->end = r->t1;
            p->freq = r->freq; p->snr = r->snr;
        }
    }
    for (int i = 0; i < r->ntext; i++) {
        cwl_text_t *t = &d->texts[d->ntexts++];
        memset(t, 0, sizeof *t);
        t->kind = 1; t->ok = r->text[i].ok; t->start = r->text[i].t0; t->end = r->text[i].t0;
        t->freq = r->freq; t->snr = r->snr; t->wpm = r->unit > 0 ? 1.2 / r->unit : 0;
        snprintf(t->text, sizeof t->text, "%s", r->text[i].text);
    }
    free(r);
    return ns;
}

TWL_API int cwl_texts(const cwl_decoder *d, cwl_text_t *texts, int max)
{
    if (!d || !texts) return 0;
    int n = d->ntexts < max ? d->ntexts : max;
    memcpy(texts, d->texts, n * sizeof *texts);
    return n;
}
