#ifndef SATURNLLR_SAVE_STATE_H
#define SATURNLLR_SAVE_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A saved machine is a row of sections, one for each memory and device. A section holds the fields that its struct's table
   names, one after the other: no padding and no host address. Every field of every struct is in a table with a decision, and
   tests/save_state.c and tests/tools/test_save_state.py fail for one that is not. */
typedef enum {
    SATURN_STATE_SAVED,
    SATURN_STATE_KEPT,      /* The running machine's own, such as the host's callbacks: a load leaves it as it is. */
    SATURN_STATE_REBUILT,   /* Follows from saved fields, and a load sets it again. */
    SATURN_STATE_ELSEWHERE  /* In a section of its own. */
} SaturnStateDecision;

typedef struct SaturnStateShape SaturnStateShape;
typedef struct {
    const char *name;
    size_t offset, bytes;
    SaturnStateDecision decision;
    const SaturnStateShape *shape; /* Of a struct or an array of structs. NULL for plain numbers. */
} SaturnStateField;
struct SaturnStateShape {
    const char *name;
    size_t bytes;
    const SaturnStateField *fields;
    size_t count;
};

/* For a table, whose struct is T. */
#define SATURN_STATE_FIELD(field, decision, shape) {#field, offsetof(T, field), sizeof(((T *)0)->field), decision, shape}
#define SAVED(field) SATURN_STATE_FIELD(field, SATURN_STATE_SAVED, NULL)
#define STRUCT(field, shape) SATURN_STATE_FIELD(field, SATURN_STATE_SAVED, &(shape))
#define KEPT(field) SATURN_STATE_FIELD(field, SATURN_STATE_KEPT, NULL)
#define REBUILT(field) SATURN_STATE_FIELD(field, SATURN_STATE_REBUILT, NULL)
#define ELSEWHERE(field) SATURN_STATE_FIELD(field, SATURN_STATE_ELSEWHERE, NULL)
#define SATURN_STATE_SHAPE(type, table) {#type, sizeof(type), table, sizeof(table) / sizeof(*(table))}

extern const SaturnStateShape saturn_state_sh2, saturn_state_sh2_context, saturn_state_bsc, saturn_state_system, saturn_state_cache,
    saturn_state_divu, saturn_state_dmac, saturn_state_frt, saturn_state_cpu_stats, saturn_state_digital_pad, saturn_state_bus_fault,
    saturn_state_scu, saturn_state_smpc, saturn_state_cd, saturn_state_scsp, saturn_state_vdp1, saturn_state_vdp2, saturn_state_added;

size_t saturn_state_bytes(const SaturnStateShape *shape);
/* Both return the place after the section. */
uint8_t *saturn_state_write(const SaturnStateShape *shape, const void *object, uint8_t *out);
const uint8_t *saturn_state_read(const SaturnStateShape *shape, void *object, const uint8_t *in);

typedef void (*SaturnStateVisit)(void *user, const void *bytes, size_t size);
/* What the sections of this build look like: a state of another build's tables does not fit. */
void saturn_state_describe(const SaturnStateShape *shape, SaturnStateVisit visit, void *user);

#endif
