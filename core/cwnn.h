/*
 * cwnn.h - DeepCW's neural network (narrow model), in plain C
 *
 * This file is part of TWIST (GPL v3); the network's weights are DeepCW's
 * (e04/deepcw-engine, MIT licence, see third_party/deepcw/LICENSE).
 */
#ifndef CWNN_H
#define CWNN_H

#define CWNN_CLASSES 42          /* 41 characters, then the CTC blank */
#define CWNN_BLANK   41
extern const char CWNN_CHARS[CWNN_CLASSES + 1];   /* the characters, index 0..40 (40: space) */

/* The network on a normalised spectrogram spec[T][3] (frames every 15 ms:
 * bins tone - 12.5, tone, tone + 12.5 Hz): log-probabilities logp[To][42],
 * one frame every 30 ms; returns To = (T - 1) / 2 + 1, -1 out of memory. */
int cwnn_run(const float *spec, int T, float *logp);

/* x (n samples at fs) brought to baseband at the tone f: one complex sum a
 * millisecond, z[2 j], z[2 j + 1] (n * 1000 / fs of them) */
void cwnn_baseband(const float *x, long n, int fs, double f, float *z);

/* The network's input for len ms of that baseband from ms a (z: nz ms):
 * spec[K][3], K = 1 + len * 3.2 / 48 frames, frame k centred at a + 15 k
 * ms; returns K, 0 if too short, -1 out of memory. */
int cwnn_spectrogram(const float *z, long nz, long a, long len, int fs, float *spec);

/* A signal followed (one tone): the network's frames, averaged over the
 * windows that saw them, kept from pass to pass (DeepCW's stitching). */
typedef struct {
    double tone;        /* Hz */
    int    fs;
    double start, last; /* absolute times (s): the first window's start, the last window's end */
    long   frozen, covered;   /* absolute frames: settled before, seen before */
    long   g0, n, cap;  /* frames g0 .. g0 + n - 1 (absolute index, 30 ms) */
    float *sum;         /* [n][CWNN_CLASSES] weighted sums of log-probabilities */
    float *wt;          /* [n] their weights (0: no window saw it) */
} cwnn_track_t;

/* x: the audio kept (n samples at fs), x[0] at absolute time t0 (s): a
 * window for each second of audio not read yet (from a start: of the last
 * 2 minutes, 12 s after a change of tone); frames before keep_from
 * dropped; a tone moved by more than 3 Hz starts afresh. 0, -1 out of
 * memory. */
int  cwnn_track_update(cwnn_track_t *k, const float *x, long n, int fs, double tone, double t0, double keep_from);
/* What it reads (greedy CTC): text and each character's absolute time;
 * returns its length. */
int  cwnn_track_text(const cwnn_track_t *k, char *text, double *times, int max);
void cwnn_track_free(cwnn_track_t *k);

#endif
