#ifndef SATURNLLR_STATE_SLOTS_H
#define SATURNLLR_STATE_SLOTS_H

#include "saturnllr/machine.h"

/* Saved states in files of one folder, through recomp-persistence-core's slot store. A file is refused, with a reason, and the
 * machine left alone when it is damaged or was made by another build, for another title, BIOS or disc. */
#ifdef __cplusplus
extern "C" {
#endif
enum { SATURN_STATE_SLOTS = 10 };
typedef struct {
    const char *engine, *title, *build; /* This program: the commits it was built from, and how. */
} SaturnStateIdentity;
typedef struct SaturnStateSlots SaturnStateSlots;
/* Reads the disc's part of the identity, so open it with the disc mounted. The folder is made at the first save. NULL with the
 * reason on stderr. */
SaturnStateSlots *saturn_state_slots_open(SaturnMachine *machine, const char *folder, const SaturnStateIdentity *identity);
/* Takes the state now and writes the file in the background. One still being written is waited for first. */
bool saturn_state_slots_save(SaturnStateSlots *slots, unsigned slot);
/* Waits for the last save's file. True without one. */
bool saturn_state_slots_finish(SaturnStateSlots *slots);
bool saturn_state_slots_load(SaturnStateSlots *slots, unsigned slot);
/* Why the last call returned false. */
const char *saturn_state_slots_reason(const SaturnStateSlots *slots);
/* Waits like saturn_state_slots_finish. */
void saturn_state_slots_close(SaturnStateSlots *slots);
#ifdef __cplusplus
}
#endif
#endif
