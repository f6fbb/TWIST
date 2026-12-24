/*
 * libcw.h - libcw: CW beacons - the CW message of a beacon that also
 * sends a long carrier ("tune", 3 s or more) in each cycle, as the
 * TWIST-Keyer and FbBalise do (alone, or with TWIST, OPERA, PI4 frames).
 * The copies of the message are added up over several cycles before
 * decoding: about -18 dB (2500 Hz) at 15 wpm with 8 cycles, where a
 * classic CW decoder needs about -10 dB. The decoder of cwd.
 * Built as libcw.dll / libcw.so / libcw.dylib.
 * Types: twltypes.h. Depends on no other library of TWIST Console.
 *
 * Unlike the frame decoders, which are given a block of audio at each
 * pass, it keeps the audio itself (several minutes are needed): the
 * caller gives it the new samples as they come (cwl_push), and asks for
 * a decode from time to time (cwl_decode, every 30 s or so: it reads
 * all the audio kept, about a second of computing for ten minutes).
 */

#ifndef LIBCW_H
#define LIBCW_H

#include "twltypes.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped whenever a signature below or a type of twltypes.h changes:
 * the application checks it at start-up. */
#define CWL_API_VERSION 1

TWL_API int         cwl_api_version(void);
TWL_API const char *cwl_version(void);          /* TWIST Console's: "1.1.0" */

/* Its own settings (the tone of the CW is not that of the frames). */
typedef struct {
    double f_center;     /* centre of the search for the tone, Hz (800)     */
    double tol;          /* half-width of the search, Hz (300)              */
    double keep;         /* seconds of audio kept (600; 60 to 1800)         */
} cwl_settings_t;

TWL_API void cwl_settings_default(cwl_settings_t *s);

typedef struct cwl_decoder cwl_decoder;

/* Creates / destroys a decoder; cwl_create returns NULL if out of memory. */
TWL_API cwl_decoder *cwl_create(void);
TWL_API void cwl_destroy(cwl_decoder *d);

/* The new audio: n mono samples (float, any scale) at fs Hz, following
 * the previous ones. Above 12 kHz it is decimated (to 8 kHz or a little
 * more). A change of fs, or of s->keep at the next decode, clears what
 * was kept. Returns 0, or -1 on error (cwl_last_error). */
TWL_API int cwl_push(cwl_decoder *d, const float *samples, int n, int fs);

/* Forgets the audio kept (a new source, a gap in the capture). */
TWL_API void cwl_clear(cwl_decoder *d);

/* Seconds of audio kept now (the newest sample is at that time). */
TWL_API double cwl_held(const cwl_decoder *d);

/* Decodes the audio kept. Two readings: a fast one, as the ear does,
 * over the last 2 minutes (a signal heard well: the same CALL LOC read
 * whole twice), from 10 s of audio; and the deep one (the copies of
 * several cycles added: weak signals), over all of it, from 60 s and then
 * every 30 s of new audio, its CALL LOC given when sure in two of them in
 * a row - call this as often as wished (every 3 s in TWIST Console), not
 * once at the end.
 * Fills at most max_spots entries of spots (0 or 1: the beacon's
 * CALL LOC, only when sure) and returns their number, or -1 on error.
 * Times are in seconds from the oldest sample kept (the newest:
 * cwl_held), the spot's those of the last copy of CALL LOC; proto
 * TWL_PROTO_CW; snr: dB in 2500 Hz, the carrier-on power minus 3 dB -
 * the convention of the OOK frames (TWIST, OPERA: average power over a
 * frame), so that one transmitter shows the same SNR in CW and in them. */
TWL_API int cwl_decode(cwl_decoder *d, const cwl_settings_t *s,
                       twl_spot_t *spots, int max_spots);

/* What the last decode read, for display (its zone: f_center): the end
 * of the text read by the fast reading ('=': a carrier, '?': a letter
 * not read), and CALL LOC as rebuilt from all the copies read so far -
 * its passes' results are kept, as one listening does: marks, one per
 * character of call: '2' sure (read the same twice or more), '1' read
 * once, '0' never read, 'x' read differently, ' ' between the words.
 * Returns 0, -1 if d or live is NULL. */
typedef struct {
    char   text[400];
    char   call[48];
    char   marks[48];
    int    ncopies;      /* the copies of CALL LOC voting */
    int    sure;         /* every character sure: the spot */
    double freq;         /* the tone read, Hz (0: nothing read) */
    double f_center;     /* the zone of that decode */
} cwl_live_t;
TWL_API int cwl_live(const cwl_decoder *d, cwl_live_t *live);

/* The texts of the last decode, for display: the first, kind 0, its
 * CALL LOC even when not sure (doubtful characters in lower case); then,
 * kind 1, the other words of each cycle (telemetry...) decoded from that
 * cycle only. Times as cwl_decode's; start: the cycle's start (the end
 * of its carrier). Fills at most max entries, returns their number. */
typedef struct {
    int    kind;         /* 0: CALL LOC; 1: the other words of a cycle      */
    int    ok;           /* 1: every character sure (and, kind 0, the
                            cycles agreeing)                                */
    double start, end;   /* s                                               */
    double freq;         /* Hz                                              */
    double snr;          /* dB in 2500 Hz (carrier-on - 3 dB, as the frames) */
    double wpm;          /* speed of the CW                                 */
    char   text[48];     /* NUL-terminated                                  */
} cwl_text_t;

TWL_API int cwl_texts(const cwl_decoder *d, cwl_text_t *texts, int max);

/* Message of the last error of this decoder ("" if none). */
TWL_API const char *cwl_last_error(const cwl_decoder *d);

/* Display label of a protocol of this library ("CW"); "" if not one of
 * its protocols. */
TWL_API const char *cwl_proto_name(int proto);

#ifdef __cplusplus
}
#endif

#endif
