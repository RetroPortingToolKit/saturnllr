/* The saved state of a whole machine, without a game. The machine's own file is included for its structs and tables. */
#include "../engine/machine.c"

#include "../runner/pad_replay.h"
#include "saturnllr/state_slots.h"

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test); return 1; } } while (0)

static uint8_t bios[SATURN_BIOS_SIZE];

/* No field may be missing from a table. A missing number that fits in the padding before the next field is found by
   tests/tools/test_save_state.py alone; a pointer never fits. */
static int check_shape(const SaturnStateShape *shape)
{
    size_t end = 0;
    for (size_t i = 0; i < shape->count; ++i) {
        const SaturnStateField *field = &shape->fields[i];
        if (field->offset < end || field->offset - end >= 8 ||
            (field->shape && (field->decision != SATURN_STATE_SAVED || field->bytes % field->shape->bytes))) {
            fprintf(stderr, "The saved-state table of %s is wrong or has a gap at %s\n", shape->name, field->name);
            return 1;
        }
        end = field->offset + field->bytes;
        if (field->shape && check_shape(field->shape))
            return 1;
    }
    if (end > shape->bytes || shape->bytes - end >= 8) {
        fprintf(stderr, "The saved-state table of %s ends too early\n", shape->name);
        return 1;
    }
    return 0;
}

static uint32_t noise = 1;
static uint8_t noise_bit(void)
{
    noise ^= noise << 13;
    noise ^= noise >> 17;
    noise ^= noise << 5;
    return noise & 1;
}

/* Bytes of zero and one, which are valid in numbers and in bools. */
static void fill_bytes(uint8_t *bytes, size_t size, uint8_t flip)
{
    for (size_t i = 0; i < size; ++i)
        bytes[i] = noise_bit() ^ flip;
}

static void fill(const SaturnStateShape *shape, uint8_t *object, uint8_t flip)
{
    for (size_t i = 0; i < shape->count; ++i) {
        const SaturnStateField *field = &shape->fields[i];
        if (field->decision != SATURN_STATE_SAVED)
            continue;
        if (!field->shape)
            fill_bytes(object + field->offset, field->bytes, flip);
        for (size_t n = 0; field->shape && n < field->bytes; n += field->shape->bytes)
            fill(field->shape, object + field->offset + n, flip);
    }
}

static int check_kept(const SaturnStateShape *shape, const uint8_t *before, const uint8_t *after)
{
    for (size_t i = 0; i < shape->count; ++i) {
        const SaturnStateField *field = &shape->fields[i];
        if (field->decision == SATURN_STATE_KEPT && memcmp(before + field->offset, after + field->offset, field->bytes)) {
            fprintf(stderr, "A load changed %s.%s\n", shape->name, field->name);
            return 1;
        }
        for (size_t n = 0; field->shape && n < field->bytes; n += field->shape->bytes)
            if (check_kept(field->shape, before + field->offset + n, after + field->offset + n))
                return 1;
    }
    return 0;
}

static uint8_t sector_change; /* Of another disc. */
static uint32_t sector_changed;
static bool read_disc(void *user, uint32_t fad, uint8_t sector[SATURN_CD_RAW_BYTES])
{
    (void)user;
    memset(sector, (int)(fad & 0x7f), SATURN_CD_RAW_BYTES);
    if (fad == sector_changed)
        sector[100] ^= sector_change;
    return fad >= 150 && fad < 1150;
}
static const uint8_t *view_disc(void *user, uint32_t fad)
{
    static uint8_t views[1000][4];
    (void)user;
    return fad >= 150 && fad < 1150 ? views[fad - 150] : NULL;
}
static bool read_disc_directory(void *user, const SaturnDiscFileInfo *directory, unsigned first, SaturnDiscFileInfo *entries,
                                unsigned *count, bool *more)
{
    (void)user;
    (void)directory;
    (void)first;
    memset(entries, 0, SATURN_DISC_DIRECTORY_WINDOW * sizeof(*entries));
    entries[2] = (SaturnDiscFileInfo){.fad = 400, .size = 5000};
    *count = 1;
    *more = false;
    return true;
}
static const SaturnDiscSource disc = {
    .layout = {.track_count = 1, .start_fad = {150}, .leadout_fad = 1150, .data_track = {true}},
    .read_sector = read_disc, .read_directory = read_disc_directory, .view_sector = view_disc
};

#ifdef SATURNLLR_GPU_VIDEO
static uint8_t pictures[2 * SATURN_VDP1_FRAME_SIZE];
static bool picture_refused;
static const uint8_t *read_pictures(void *user) { (void)user; return pictures; }
static bool write_pictures(void *user, const uint8_t *frames)
{
    (void)user;
    if (!picture_refused)
        memcpy(pictures, frames, sizeof(pictures));
    return !picture_refused;
}
static void reset_pictures(void *user) { (void)user; }
static bool erase_pictures(void *user, const SaturnVdp1 *sprites, unsigned buffer, const SaturnVdp1Erase *area)
{
    (void)user;(void)sprites;(void)buffer;(void)area;
    return true;
}
static const SaturnGpuVideoOps video = {.reset = reset_pictures, .erase = erase_pictures, .framebuffers = read_pictures, .restore = write_pictures};
#endif

/* Other contents in every section, with each index in its range. */
static void change_machine(SaturnMachine *machine, unsigned seed, uint8_t flip)
{
    noise = seed;
    for (unsigned section = 0; section < STATE_TITLE_RAM; ++section) {
        const StateSectionInfo *info = &state_sections[section];
        if (info->shape)
            fill(info->shape, (uint8_t *)machine + info->offset, flip);
        else if (section != STATE_WIDE_SCENE)
            fill_bytes((uint8_t *)machine + info->offset, info->bytes, flip);
    }
    fill_bytes(machine->title_ram, SATURN_TITLE_RAM_SIZE, flip);
    fill(&saturn_state_added, (uint8_t *)machine->vdp1.added, flip);
#ifdef SATURNLLR_GPU_VIDEO
    fill_bytes(pictures, sizeof(pictures), flip);
#else
    fill_bytes(machine->vdp1.wide_frames, 2 * SATURN_VDP1_WIDE_FRAME_SIZE, flip);
#endif
    machine->wide_scene = flip ? &machine->wide_title->scenes[1] : NULL;
    machine->next_speed = 1;
#ifdef SATURNLLR_FUNCTION_CPU
    for (unsigned i = 0; i < 2; ++i) {
        machine->cpu[i].episode_reason = machine->cpu[i].episode_origin = machine->cpu[i].caller_origin = SATURN_MISS_NO_ENTRY;
        machine->cpu[i].miss_reason = SATURN_MISS_NO_ENTRY;
    }
#endif
    SaturnCdBlock *cd = &machine->cd;
    for (unsigned p = 0; p < SATURN_CD_SELECTORS; ++p)
        cd->partitions[p].count = 0;
    cd->partitions[3].count = 2;
    cd->partitions[3].slots[0] = 7;
    cd->partitions[3].slots[1] = 9;
    for (unsigned i = 0; i < SATURN_CD_BUFFERS; ++i)
        cd->sectors[i].fad = 200 + i + 300 * flip;
    cd->free_count = SATURN_CD_BUFFERS - 2;
    cd->audio_head = 1;
    cd->audio_count = 1;
#ifdef SATURNLLR_DIRECT_DISC
    cd->audio_fad[1] = 600 + flip;
    saturn_cd_view_again(cd);
#endif
}

static int same_state(const SaturnMachineState *left, const SaturnMachineState *right)
{
    CHECK(left && right && left->size == right->size);
    for (size_t at = 0; at < left->size;) {
        uint32_t bytes;
        memcpy(&bytes, left->bytes + at + 8, sizeof(bytes));
        if (memcmp(left->bytes + at, right->bytes + at, STATE_HEADER + bytes)) {
            fprintf(stderr, "The section %.8s is not the same\n", (const char *)left->bytes + at);
            return 1;
        }
        at += STATE_HEADER + bytes;
    }
    return 0;
}

static int test_every_section(void)
{
    static const SaturnWideScene scenes[2];
    static const SaturnWideTitle title = {.scenes = scenes, .scene_count = 2};
    SaturnMachine *machine = saturn_machine_create(bios, sizeof(bios), NULL, NULL, 0);
    CHECK(machine && saturn_machine_power_on(machine) == SH2_STEP_OK);
    machine->disc = disc;
    machine->cd.source = &machine->disc;
    machine->wide_title = &title;
    CHECK(saturn_machine_title_ram(machine) && saturn_machine_added_polygons(machine));
#ifdef SATURNLLR_GPU_VIDEO
    machine->vdp1.gpu = &video;
#else
    CHECK((machine->vdp1.wide_frames = calloc(2, SATURN_VDP1_WIDE_FRAME_SIZE)));
#endif

    change_machine(machine, 5, 0);
    SaturnMachineState *first = saturn_machine_save_state(machine);
    change_machine(machine, 5, 1);
    SaturnMachineState *second = saturn_machine_save_state(machine);
    CHECK(first && second && first->size == second->size);
    size_t at = 0;
    for (unsigned section = 0; section < STATE_SECTIONS; ++section) {
        uint32_t bytes;
        CHECK(!memcmp(first->bytes + at, state_sections[section].tag, 8));
        memcpy(&bytes, first->bytes + at + 8, sizeof(bytes));
        CHECK(bytes == section_bytes(section));
        at += STATE_HEADER;
        size_t same = 0;
        for (uint32_t i = 0; i < bytes; ++i)
            same += first->bytes[at + i] == second->bytes[at + i];
        if (same * 2 > bytes && section != STATE_WIDE_SCENE) {
            fprintf(stderr, "The test left most of the section %s alone\n", state_sections[section].tag);
            return 1;
        }
        CHECK(same != bytes);
        at += bytes;
    }
    CHECK(at == first->size);

    SaturnMachine *before = malloc(sizeof(*before));
    CHECK(before);
    *before = *machine;
    const uint64_t backup_writes = machine->backup_writes;
    CHECK(saturn_machine_load_state(machine, first));
    for (unsigned section = 0; section < STATE_TITLE_RAM; ++section)
        if (state_sections[section].shape)
            CHECK(!check_kept(state_sections[section].shape, (uint8_t *)before + state_sections[section].offset,
                              (uint8_t *)machine + state_sections[section].offset));
    CHECK(machine->title_ram == before->title_ram && machine->vdp1.added == before->vdp1.added);
    CHECK(machine->backup_writes != backup_writes); /* The battery file is written again. */
#ifdef SATURNLLR_DIRECT_DISC
    CHECK(machine->cd.sectors[7].raw == view_disc(NULL, 207) && machine->cd.sectors[9].raw == view_disc(NULL, 209));
    CHECK(!machine->cd.sectors[8].raw && machine->cd.audio[1] == view_disc(NULL, 600) && !machine->cd.audio[0]);
#endif
    SaturnMachineState *again = saturn_machine_save_state(machine);
    CHECK(!same_state(first, again));
    saturn_machine_free_state(again);

    /* A refusal changes nothing. */
    for (size_t cut = 1; cut < first->size; cut = cut * 7 + 1)
        CHECK(saturn_machine_restore_state(machine, second->bytes, second->size - cut));
#ifdef SATURNLLR_DIRECT_DISC
    change_machine(machine, 5, 1);
    for (unsigned i = 0; i < SATURN_CD_BUFFERS; ++i)
        machine->cd.sectors[i].fad = 5000; /* Not on the disc. */
    SaturnMachineState *other_disc = saturn_machine_save_state(machine);
    CHECK(saturn_machine_load_state(machine, first));
    CHECK(!saturn_machine_load_state(machine, other_disc));
    saturn_machine_free_state(other_disc);
#endif
#ifdef SATURNLLR_GPU_VIDEO
    picture_refused = true;
    CHECK(!saturn_machine_load_state(machine, second));
    picture_refused = false;
#endif
    CHECK(saturn_machine_mod_begin(machine));
    CHECK(!saturn_machine_save_state(machine) && !saturn_machine_load_state(machine, second));
    saturn_machine_mod_finish(machine, false);
    again = saturn_machine_save_state(machine);
    CHECK(!same_state(first, again));
    saturn_machine_free_state(again);

    /* Memory that a title asked for since the save is as new, and that of a saved title is there in a new machine. */
    SaturnMachine *fresh = saturn_machine_create(bios, sizeof(bios), NULL, NULL, 0);
    CHECK(fresh && saturn_machine_power_on(fresh) == SH2_STEP_OK);
    SaturnMachineState *plain = saturn_machine_save_state(fresh);
    CHECK(plain && plain->size < first->size);
    fresh->disc = disc;
    fresh->cd.source = &fresh->disc;
    fresh->wide_title = &title;
#ifdef SATURNLLR_GPU_VIDEO
    CHECK(!saturn_machine_load_state(fresh, first)); /* Without a device to take the picture. */
    fresh->vdp1.gpu = &video;
#endif
    CHECK(saturn_machine_load_state(fresh, first));
    CHECK(!memcmp(fresh->title_ram, machine->title_ram, SATURN_TITLE_RAM_SIZE) && fresh->vdp1.added);
#ifdef SATURNLLR_GPU_VIDEO
    fresh->vdp1.gpu = NULL;
#endif
    CHECK(saturn_machine_load_state(fresh, plain));
    CHECK(fresh->title_ram && !fresh->title_ram[0] && !memcmp(fresh->title_ram, fresh->title_ram + 1, SATURN_TITLE_RAM_SIZE - 1));

    saturn_machine_free_state(plain);
    saturn_machine_free_state(first);
    saturn_machine_free_state(second);
    saturn_machine_destroy(fresh);
    free(before);
#ifdef SATURNLLR_GPU_VIDEO
    machine->vdp1.gpu = NULL;
#endif
    saturn_machine_destroy(machine);
    return 0;
}

static SaturnMachine *counting_machine(void)
{
    /* mov.l @(8,pc), r1; loop: mov.l r0, @r1; add #1, r0; bra loop; nop. R1 is in work RAM. */
    static const uint8_t program[] = {0xd1, 0x02, 0x21, 0x02, 0x70, 0x01, 0xaf, 0xfc, 0x00, 0x09, 0, 0, 0x06, 0x01, 0x00, 0x00};
    memset(bios, 0, sizeof(bios));
    bios[0] = 0x20;
    bios[3] = 0x10;
    bios[4] = 0x06;
    bios[6] = 0x20;
    memcpy(bios + 0x10, program, sizeof(program));
    SaturnMachine *machine = saturn_machine_create(bios, sizeof(bios), NULL, NULL, 0);
#ifdef SATURNLLR_GPU_VIDEO
    if (machine)
        saturn_machine_set_gpu_video(machine, &video, NULL);
#endif
    return machine && saturn_machine_power_on(machine) == SH2_STEP_OK ? machine : NULL;
}

static bool run(SaturnMachine *machine, unsigned fields)
{
    while (fields--)
        if (saturn_machine_run_frame(machine) != SH2_STEP_OK)
            return false;
    return true;
}

static int test_going_on(void)
{
    SaturnMachine *machine = counting_machine();
    CHECK(machine && run(machine, 3));
    SaturnMachineState *start = saturn_machine_save_state(machine);
    CHECK(start && run(machine, 5));
    SaturnMachineState *end = saturn_machine_save_state(machine);
    CHECK(saturn_read_be(machine->high_ram + 0x10000, 4) > 1000);
    CHECK(saturn_machine_load_state(machine, start) && run(machine, 5));
    SaturnMachineState *again = saturn_machine_save_state(machine);
    CHECK(!same_state(end, again));
    saturn_machine_free_state(again);
    /* In another machine too, as after a new start of the program. */
    SaturnMachine *other = counting_machine();
    CHECK(other && saturn_machine_load_state(other, start) && run(other, 5));
    again = saturn_machine_save_state(other);
    CHECK(!same_state(end, again));
    saturn_machine_free_state(again);
    saturn_machine_free_state(start);
    saturn_machine_free_state(end);
    saturn_machine_destroy(other);
    saturn_machine_destroy(machine);
    return 0;
}

static int test_slots(void)
{
    static const SaturnStateIdentity identity = {"engine", "title", "build"}, other_build = {"engine", "title", "another build"};
    static const char folder[] = "states", file[] = "states/slot001.rstate";
    SaturnMachine *machine = counting_machine();
    CHECK(machine && run(machine, 3));
    machine->disc = disc;
    machine->cd.source = &machine->disc;
    SaturnStateSlots *slots = saturn_state_slots_open(machine, folder, &identity);
    CHECK(slots);
    SaturnMachineState *saved = saturn_machine_save_state(machine);
    CHECK(saturn_state_slots_save(slots, 0) && saturn_state_slots_save(slots, 1) && saturn_state_slots_finish(slots));
    CHECK(run(machine, 2));
    CHECK(saturn_state_slots_load(slots, 0));
    SaturnMachineState *now = saturn_machine_save_state(machine);
    CHECK(!same_state(saved, now));
    saturn_machine_free_state(now);
    saturn_state_slots_close(slots);

    CHECK(run(machine, 2));
    saturn_machine_free_state(saved);
    saved = saturn_machine_save_state(machine);
    /* Another build, another disc with the same tracks (a byte of its first program, or of a sampled sector), another BIOS. */
    for (unsigned other = 0; other < 4; ++other) {
        sector_change = other == 1 || other == 2;
        sector_changed = other == 1 ? 401 : 150;
        bios[0x1000] = other == 3;
        slots = saturn_state_slots_open(machine, folder, other ? &identity : &other_build);
        CHECK(slots && !saturn_state_slots_load(slots, 0) && *saturn_state_slots_reason(slots));
        CHECK(!saturn_state_slots_load(slots, 5) && !saturn_state_slots_load(slots, SATURN_STATE_SLOTS));
        saturn_state_slots_close(slots);
    }
    bios[0x1000] = 0;
    sector_change = 0;
    /* A damaged file. */
    FILE *damaged = fopen(file, "r+b");
    CHECK(damaged && !fseek(damaged, -200, SEEK_END));
    const int byte = fgetc(damaged);
    CHECK(!fseek(damaged, -200, SEEK_END) && fputc(byte ^ 1, damaged) != EOF && !fclose(damaged));
    slots = saturn_state_slots_open(machine, folder, &identity);
    CHECK(slots && !saturn_state_slots_load(slots, 0));
    now = saturn_machine_save_state(machine);
    CHECK(!same_state(saved, now));
    CHECK(saturn_state_slots_load(slots, 1)); /* The other slot still is good. */
    saturn_state_slots_close(slots);
    saturn_machine_free_state(now);
    saturn_machine_free_state(saved);
    saturn_machine_destroy(machine);
    return 0;
}

/* A replayed recording goes back and ahead with the poll number of a loaded machine. */
static int test_replayed_pads(void)
{
    static const char path[] = "pads.csv";
    FILE *file = fopen(path, "w");
    CHECK(file);
    fputs("poll,field,ports,pad1_connected,pad1_buttons,pad2_connected,pad2_buttons\n", file);
    for (unsigned row = 0; row < 6; ++row)
        fprintf(file, "%u,%u,3,1,%04x,0,0000\n", row, row * 2, (row + 1) * 8);
    CHECK(fclose(file) == 0);
    SaturnMachine *machine = saturn_machine_create(bios, sizeof(bios), NULL, NULL, 0);
    SaturnPadReplay replay;
    CHECK(machine && saturn_pad_replay_open(&replay, machine, path, NULL));
    static const unsigned polls[] = {0, 1, 2, 3, 1, 2, 5, 6, 7, 4, 5, 9, 0};
    for (unsigned i = 0; i < sizeof(polls) / sizeof(*polls); ++i) {
        SaturnDigitalPad pads[2] = {{0}};
        saturn_pad_replay_poll(&replay, polls[i], 3, pads);
        /* After the last row the buttons are up. */
        CHECK(!replay.failed && pads[0].connected && pads[0].pressed == (polls[i] < 6 ? (polls[i] + 1) * 8 : 0));
    }
    CHECK(saturn_pad_replay_close(&replay));
    remove(path);
    saturn_machine_destroy(machine);
    return 0;
}

int main(void)
{
    for (unsigned section = 0; section < STATE_SECTIONS; ++section)
        if (state_sections[section].shape)
            CHECK(!check_shape(state_sections[section].shape));
    memset(bios, 0, sizeof(bios));
    bios[0] = 0x20;
    bios[3] = 0x10;
    CHECK(!test_every_section());
    CHECK(!test_going_on());
    CHECK(!test_slots());
    CHECK(!test_replayed_pads());
    return 0;
}
