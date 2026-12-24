/*
 * cwdec.h - The CW decoder of beacons (libcw, cwd): for beacons that send
 * a CW message, repeated, and a long carrier ("tune", 3 s or more) in
 * each cycle - the TWIST-Keyer and FbBalise do. The carriers are the
 * anchors of time and of level; the copies of the message, within a
 * cycle and from cycle to cycle, are added up (sums of log-likelihoods)
 * before decoding with the syntax of a beacon (CALL LOC), and the result
 * is checked: every character must be sure, the cycles must agree.
 * Words that change from one cycle to the next (telemetry) are decoded
 * from their own cycle only.
 *
 * Internal to the library and to cwd; the API is libcw.h.
 */
#ifndef CWDEC_H
#define CWDEC_H

#include <stdio.h>

#define CW_MAX_TEXTS 64
#define CW_TEXT_LEN  48

typedef struct {
    double t0;                   /* the cycle's start (end of its carrier), s */
    char   text[CW_TEXT_LEN];    /* its other words; doubtful ones in lower case */
    int    ok;                   /* every character sure */
} cw_text_t;

#define CW_MAX_COPIES 32
#define CW_LIVE_LEN   400
typedef struct {
    double t, t1;                /* the copy's start and end, s               */
    char   cl[CW_TEXT_LEN];      /* "CALL LOC", '?' where not read            */
    int    clean;                /* read without a doubt (cw_fast)            */
} cw_copy_t;

typedef struct {
    double freq;                 /* the beacon's tone, Hz (0: none found)     */
    double snr;                  /* the carriers' level, dB in 2500 Hz        */
    double unit;                 /* the Morse unit, s (1.2 / wpm)             */
    int    ncarriers;
    char   fixed[CW_TEXT_LEN];   /* "CALL LOC" (doubtful characters in lower
                                    case), "" if none                         */
    int    fixed_ok;             /* accepted: sure and confirmed by the cycles */
    int    by_cycles;            /* accepted from cycles read alone, sure in
                                    two or more (independent readings)        */
    double t0, t1;               /* the last copy of the fixed words, s       */
    int    ntext;
    cw_text_t text[CW_MAX_TEXTS];/* the other words, cycle by cycle           */
    /* cw_fast only: */
    int    ncopy;
    cw_copy_t copy[CW_MAX_COPIES];/* each copy of CALL LOC read               */
    char   live[CW_LIVE_LEN];    /* the end of the text read ('=': a carrier) */
    double live_end;             /* the time of its last character, s         */
} cw_result_t;

/* Analyses n samples x (mono, any scale) at fs Hz, the tone searched in
 * fc +/- tol Hz. log: details of each step, or NULL. Times are in seconds
 * from x[0]. Returns 0 (r->fixed[0] == 0 if nothing was decoded), -1 if
 * out of memory. Reentrant. */
int cw_analyse(const float *x, long n, int fs, double fc, double tol,
               cw_result_t *r, FILE *log);

/* The fast reading, as the ear does, for a signal heard well (8 dB and
 * more over the noise in the Morse's band): no carriers needed, each copy
 * read alone; r->fixed_ok when the same CALL LOC is read whole twice or
 * more, and more often than any other. Same arguments and returns. */
int cw_fast(const float *x, long n, int fs, double fc, double tol,
            cw_result_t *r, FILE *log);

/* t is "CALL LOC" exactly (the syntax of the decoder) */
int cw_is_call_loc(const char *t);
/* t could be "CALL LOC" ('?': a character not read, any) */
int cw_is_call_loc_wild(const char *t);

#endif
