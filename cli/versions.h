/*
 * versions.h - the versions of the command-line decoders, each its own:
 * raised only when that decoder changes - its source in cli/, or the part
 * of core/ it is built from (the CI warns of a change without a new
 * version: tools/check-versions.sh). The version of TWIST Console and of
 * the libraries is TW_VERSION (core/twdefs.h); the decoders come with it
 * (its "outils" folder) and show it too: "operad 1.0.1 (TWIST Console
 * 1.2.0) - F6FBB 2026".
 */
#ifndef CLI_VERSIONS_H
#define CLI_VERSIONS_H

#define TWISTD_VERSION "1.0.1"
#define OPERAD_VERSION "1.0.1"
#define PI4D_VERSION   "1.6.0"   /* its own line, from the pi4d project (1.6.0 when it came in) */
#define CWD_VERSION    "1.0.0"

#endif
