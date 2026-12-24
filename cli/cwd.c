/*
 * cwd.c - CW beacon decoder, command-line tool: the CW message of a
 * beacon that also sends a long carrier in each cycle (TWIST-Keyer,
 * FbBalise), decoded from a WAV file by libcw - the copies of the
 * message added up over the cycles of the file (several minutes: 8
 * cycles reach about -18 dB in 2500 Hz at 15 wpm).
 *
 *   cwd [options] file.wav
 *
 * Output (stdout), one line per result, sorted by DT:
 *   HHMMSS SNR   DT   DF MODE : TEXT
 *   MODE CW : the beacon's CALLSIGN LOCATOR (its last copy at DT)
 *   MODE CW+: the other words of a cycle (telemetry...), DT its start
 * Only sure results, unless -a (doubtful characters in lower case, the
 * line ending with " ?").
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "libcw.h"
#include "cwdec.h"             /* -D: the steps of the decoder */
#include "wavread.h"
#include "twdefs.h"
#include "versions.h"

#define PROG "cwd"

static void usage(FILE *out, const char *argv0)
{
    fprintf(out, PROG " %s (TWIST Console %s) - %s - CW beacon decoder command-line tool\n\n",
            CWD_VERSION, TW_VERSION, TW_BUILD_INFO);
    fprintf(out, "Usage: %s [options] file.wav\n\n", argv0);
    fprintf(out, "For beacons that send a CW message, repeated, and a long carrier\n");
    fprintf(out, "(3 s or more) in each cycle - the TWIST-Keyer, FbBalise - alone or\n");
    fprintf(out, "with TWIST, OPERA, PI4 frames. The copies of the message are added\n");
    fprintf(out, "up over all the cycles of the file: give it several minutes.\n\n");
    fprintf(out, "Options:\n");
    fprintf(out, "  -f FREQ    Expected tone of the CW, Hz (default 800)\n");
    fprintf(out, "  -t TOL     Half-width of the search for the tone, Hz (default 300)\n");
    fprintf(out, "  -a         Also the doubtful results (lower case: doubtful\n");
    fprintf(out, "             characters; the line ends with \" ?\")\n");
    fprintf(out, "  -T HHMMSS  UTC timestamp to display (default: system time)\n");
    fprintf(out, "  -D         Diagnostic mode: the steps of the decoder on stderr\n");
    fprintf(out, "  -E sec     A decode every sec seconds of the file (default 10; TWIST\n");
    fprintf(out, "             Console: 3)\n");
    fprintf(out, "  -L         After each decode (every -E seconds of the file): what the fast\n");
    fprintf(out, "             reading reads, and CALL LOC rebuilt from its copies, on\n");
    fprintf(out, "             stderr (as the application's CW line)\n");
    fprintf(out, "  -v         Prints \"" PROG " %s (TWIST Console %s) - %s\" and exits\n",
            CWD_VERSION, TW_VERSION, TW_BUILD_INFO);
    fprintf(out, "  -V         Prints the version number and exits\n");
    fprintf(out, "  -h         Prints this help and exits\n\n");
    fprintf(out, "Output (stdout): HHMMSS SNR   DT   DF MODE : TEXT, sorted by DT (s from\n");
    fprintf(out, "the start of the file). MODE CW: CALLSIGN LOCATOR, DT its last copy;\n");
    fprintf(out, "MODE CW+: the other words of one cycle (telemetry...), decoded from that\n");
    fprintf(out, "cycle alone, DT the cycle's start. SNR: dB in 2500 Hz, the carrier-on\n");
    fprintf(out, "power minus 3 dB, as twistd and operad give it for a frame (same\n");
    fprintf(out, "transmitter, same SNR). DF: the tone, Hz. A result is given only when every character\n");
    fprintf(out, "is sure and, for CW, the cycles agree.\n");
}


/* the results of every decode (as the application gets them), times
 * from the file's start; the sure ones once (the same text: the newest
 * reading, its last copy), the doubtful ones only if nothing sure, from
 * the last decode */
static cwl_text_t g_t[512];
static int g_nt;
static void collect(const cwl_decoder *d, double now)
{
    cwl_text_t t[1 + 64];
    int n = cwl_texts(d, t, 1 + 64);
    double off = now - cwl_held(d);
    /* the doubtful ones of the decode before: replaced */
    int k = 0;
    for (int i = 0; i < g_nt; i++) if (g_t[i].ok) g_t[k++] = g_t[i];
    g_nt = k;
    for (int i = 0; i < n; i++) {
        t[i].start += off; t[i].end += off;
        int j;
        for (j = 0; j < g_nt; j++)
            if (g_t[j].kind == t[i].kind && !strcmp(g_t[j].text, t[i].text) && (t[i].kind == 0 || fabs(g_t[j].start - t[i].start) < 5)) break;
        if (j < g_nt) { if (t[i].ok) g_t[j] = t[i]; continue; }
        if (!t[i].ok && t[i].kind == 0) {         /* doubtful: not if sure already */
            int sure = 0;
            for (int q = 0; q < g_nt; q++) if (g_t[q].kind == 0 && g_t[q].ok) sure = 1;
            if (sure) continue;
        }
        if (g_nt < 512) g_t[g_nt++] = t[i];
    }
}

/* the fast reading of the last decode, and CALL LOC rebuilt (marks: 2
 * sure, 1 read once, 0 never read, x read differently) */
static void show_live(const cwl_decoder *d, double t)
{
    cwl_live_t l;
    if (cwl_live(d, &l) || !l.freq) return;
    const char *tx = l.text;
    size_t n = strlen(tx);
    if (n > 70) tx += n - 70;
    fprintf(stderr, "%5.0f s  %4.0f Hz  %-70s | %-14s [%s] %d copies%s\n", t, l.freq, tx,
            l.call, l.marks, l.ncopies, l.sure ? " OK" : "");
}

static int cmp_start(const void *a, const void *b)
{
    double x = ((const cwl_text_t *)a)->start, y = ((const cwl_text_t *)b)->start;
    return x < y ? -1 : x > y;
}

int main(int argc, char **argv)
{
    cwl_settings_t s;
    cwl_settings_default(&s);
    int all = 0, diag = 0, live = 0;
    double every = 10;            /* a decode every so many seconds of the file */
    char hhmmss[8] = "";
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) { path = a; continue; }
        const char *val = i + 1 < argc ? argv[i + 1] : NULL;
        switch (a[1]) {
        case 'f': if (!val) goto missing; s.f_center = atof(val); i++; break;
        case 't': if (!val) goto missing; s.tol = atof(val); i++; break;
        case 'T':
            if (!val) goto missing;
            if (strlen(val) != 6 || strspn(val, "0123456789") != 6) {
                fprintf(stderr, "%s: -T expects 6 digits (HHMMSS), got '%s'\n", argv[0], val);
                return 2;
            }
            memcpy(hhmmss, val, 7); i++; break;
        case 'a': all = 1; break;
        case 'D': diag = 1; break;
        case 'L': live = 1; break;
        case 'E': if (!val) goto missing; every = atof(val); if (every < 1) every = 1; i++; break;
        case 'v': printf(PROG " %s (TWIST Console %s) - %s\n", CWD_VERSION, TW_VERSION, TW_BUILD_INFO); return 0;
        case 'V': printf("%s\n", CWD_VERSION); return 0;
        case 'h': usage(stdout, argv[0]); return 0;
        default:
            fprintf(stderr, "%s: unknown option '%s' (-h for help)\n", argv[0], a);
            return 2;
        missing:
            fprintf(stderr, "%s: option '%s' expects a value\n", argv[0], a);
            return 2;
        }
    }
    if (!path) { usage(stderr, argv[0]); return 2; }
    if (s.tol <= 0 || s.f_center - s.tol < 50) {
        fprintf(stderr, "%s: the search zone %.0f +/- %.0f Hz is not valid\n", argv[0], s.f_center, s.tol);
        return 2;
    }
    if (!hhmmss[0]) {
        time_t now = time(NULL);
#ifdef _WIN32
        struct tm tmv_buf; gmtime_s(&tmv_buf, &now); struct tm *tmv = &tmv_buf;
#else
        struct tm *tmv = gmtime(&now);
#endif
        snprintf(hhmmss, sizeof hhmmss, "%02d%02d%02d", tmv->tm_hour, tmv->tm_min, tmv->tm_sec);
    }

    wavfile_t w;
    if (wav_read(path, &w) != 0) return 1;
    long nx = w.nsamples;
    int fs = w.sample_rate;
    float *x = malloc((nx ? nx : 1) * sizeof *x);
    if (!x) { fprintf(stderr, "%s: out of memory\n", argv[0]); return 1; }
    for (long i = 0; i < nx; i++) x[i] = (float)w.samples[i];
    wav_free(&w);
    double dur = (double)nx / fs;

    if (diag) {                       /* the same decoder, its steps on stderr */
        cw_result_t r;
        cw_fast(x, nx, fs, s.f_center, s.tol, &r, stderr);
        cw_analyse(x, nx, fs, s.f_center, s.tol, &r, stderr);
    }
    /* through the library, as the application uses it: the file pushed
     * in blocks of 10 s, decoded after each (the fast reading keeps its
     * copies from pass to pass), all of it kept (30 minutes at most) */
    s.keep = dur + 1 < 60 ? 60 : dur + 1 > 1800 ? 1800 : dur + 1;
    if (dur > 1800) fprintf(stderr, "%s: only the last 30 minutes of the file are decoded\n", argv[0]);
    cwl_decoder *d = cwl_create();
    if (!d) { fprintf(stderr, "%s: out of memory\n", argv[0]); return 1; }
    twl_spot_t sp[2];
    cwl_decode(d, &s, sp, 2);                         /* (sets the length kept) */
    long blk = (long)(every * fs);
    for (long i = 0; i < nx; i += blk) {
        int m = (int)(nx - i < blk ? nx - i : blk);
        if (cwl_push(d, x + i, m, fs)) { fprintf(stderr, "%s: %s\n", argv[0], cwl_last_error(d)); return 1; }
        if (i + m >= nx || cwl_held(d) < 10) continue;
        if (cwl_decode(d, &s, sp, 2) < 0) { fprintf(stderr, "%s: %s\n", argv[0], cwl_last_error(d)); return 1; }
        if (live) show_live(d, (double)(i + m) / fs);
        collect(d, (double)(i + m) / fs);
    }
    free(x);
    if (cwl_decode(d, &s, sp, 2) < 0) { fprintf(stderr, "%s: %s\n", argv[0], cwl_last_error(d)); return 1; }
    if (live) show_live(d, dur);
    collect(d, dur);
    cwl_text_t *t = g_t;
    int nt = g_nt;
    qsort(t, nt, sizeof *t, cmp_start);
    for (int i = 0; i < nt; i++) {
        if (!t[i].ok && !all) continue;
        printf("%s %3.0f %5.1f %4.0f %-3s : %s%s\n", hhmmss, t[i].snr, t[i].start, t[i].freq,
               t[i].kind == 0 ? "CW" : "CW+", t[i].text, t[i].ok ? "" : " ?");
    }
    cwl_destroy(d);
    return 0;
}
