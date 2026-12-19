/* keil.h -- the project as a Keil µVision 5 project (NAME.uvprojx), one µVision target per hxide target.
 *
 * Each target gets its own file list (the project's sources for that variant, grouped by folder), and
 * its defines, include folders and C flags in the fields µVision has for them: Define, Include Paths and
 * Misc Controls under Options for Target > C/C++. Tests aren't exported: they run on the host.
 *
 * Exporting again updates the file in place. What µVision keeps that hxide doesn't know (the device, its
 * pack, memory, debugger, flash and linker settings, RTE components) is left as it is. A target the file
 * doesn't have yet, or one with no device picked, becomes a copy of the first target with a device (with
 * its RTE components): pick the device for one target in µVision, export again, and every variant has it.
 * A µVision target hxide doesn't have is kept. */
#ifndef HXIDE_KEIL_H
#define HXIDE_KEIL_H

#include "util.h"

typedef struct {
    char *file;       /* the .uvprojx written, absolute */
    int   created;    /* 1: a new file; 0: an existing one updated */
    strv  targets;    /* the µVision targets hxide wrote, in order */
    strv  added;      /* ... of those, the ones the file didn't have */
    strv  notes;      /* what didn't carry over, and why: one line each */
} keil_result;

/* proj_file: the .hxproj; config: whose flags (debug, release, ...); out: the .uvprojx to write (NULL:
   NAME.uvprojx beside the project file). 0 ok; else err says why and nothing is written. */
int  keil_export(const char *proj_file, const char *config, const char *out, keil_result *r, char *err, size_t nerr);
void keil_result_free(keil_result *r);

#endif
