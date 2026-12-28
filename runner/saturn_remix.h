/* SPDX-License-Identifier: MIT
 * Optional dynamic visual remix plugin adapter for saturnllr (MODE_3D).
 * Zero overhead when RECOMP_REMIX_LIB is unset.
 */
#ifndef SATURNLLR_RUNNER_SATURN_REMIX_H
#define SATURNLLR_RUNNER_SATURN_REMIX_H

#include "saturnllr/machine.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SaturnRemix SaturnRemix;

typedef struct SaturnRemixFrame {
    const uint32_t *argb;
    unsigned width;
    unsigned height;
    int scale;
} SaturnRemixFrame;

/* Load optional plugin from RECOMP_REMIX_LIB. Returns NULL when inactive. */
SaturnRemix *saturn_remix_create(const char *game_id, const char *display_name);
void saturn_remix_destroy(SaturnRemix *remix);
bool saturn_remix_is_active(const SaturnRemix *remix);

/* Submit VDP1 draw-call metadata + RGB24 frame and retrieve ARGB8888 output.
 * Returns true when out->argb contains valid remixed pixels. */
bool saturn_remix_process_frame(SaturnRemix *remix, const SaturnMachine *machine,
                                const uint8_t *rgb24, unsigned width, unsigned height,
                                SaturnRemixFrame *out);

#ifdef __cplusplus
}
#endif

#endif /* SATURNLLR_RUNNER_SATURN_REMIX_H */
