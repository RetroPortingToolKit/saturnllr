#include "saturnllr/state_slots.h"

#include "recomp_persistence/sha256.hpp"
#include "recomp_persistence/slot_store.hpp"

#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>

namespace {

void append(void *user, const void *bytes, std::size_t size)
{
    static_cast<std::string *>(user)->append(static_cast<const char *>(bytes), size);
}

std::string digest(const std::string &bytes)
{
    return retro::runner::sha256_hex(bytes.data(), bytes.size());
}

} // namespace

struct SaturnStateSlots {
    SaturnMachine *machine;
    std::string reason;
    SaturnMachineState *state = nullptr; /* While the store copies it. */
    std::unique_ptr<recomp::persistence::SlotStore> store;
    bool writing = false; /* A save whose result nobody has asked for yet. */

    void drop()
    {
        saturn_machine_free_state(state);
        state = nullptr;
    }
    bool fail(const std::string &why)
    {
        reason = why.empty() ? "unknown error" : why;
        return false;
    }
};

SaturnStateSlots *saturn_state_slots_open(SaturnMachine *machine, const char *folder, const SaturnStateIdentity *identity)
try {
    if (!machine || !folder || !identity || !identity->engine || !identity->title || !identity->build)
        return nullptr;
    std::string media, build;
    if (!saturn_machine_visit_media(machine, append, &media)) {
        std::fputs("Could not read the disc for the identity of its saved states\n", stderr);
        return nullptr;
    }
    for (const char *part : {identity->engine, identity->title, identity->build, SATURNLLR_STATE_PROVIDERS})
        build.append(part, std::strlen(part) + 1);
    saturn_machine_describe_state(append, &build);

    retro::state::StateIdentity expected;
    expected.core_id = "saturnllr";
    expected.core_sha256 = digest(build);
    expected.content_sha256 = digest(media);

    auto slots = std::make_unique<SaturnStateSlots>();
    SaturnStateSlots *const self = slots.get();
    self->machine = machine;
    const recomp::persistence::Serializer serializer = {
        [self]() -> std::uint64_t {
            std::size_t size = 0;
            if (self->state)
                saturn_machine_state_bytes(self->state, &size);
            return size;
        },
        [self](void *out, std::size_t capacity, std::string &error) {
            std::size_t size = 0;
            const void *bytes = self->state ? saturn_machine_state_bytes(self->state, &size) : nullptr;
            if (!bytes || size != capacity) {
                error = "the machine could not be saved";
                return false;
            }
            std::memcpy(out, bytes, size);
            return true;
        },
        [self](const void *bytes, std::size_t size, std::string &error) {
            const char *why = saturn_machine_restore_state(self->machine, bytes, size);
            if (why)
                error = why;
            return !why;
        }
    };
    recomp::persistence::Limits limits;
    limits.max_snapshot_bytes = 64ull * 1024 * 1024;
    limits.slot_count = SATURN_STATE_SLOTS;
    self->store = std::make_unique<recomp::persistence::SlotStore>(std::filesystem::u8path(folder), std::move(expected), serializer, limits);
    return slots.release();
} catch (const std::exception &error) {
    std::fprintf(stderr, "Could not open the saved states: %s\n", error.what());
    return nullptr;
}

bool saturn_state_slots_finish(SaturnStateSlots *slots)
try {
    if (!slots->writing)
        return true;
    slots->writing = false;
    const recomp::persistence::Result result = slots->store->wait();
    return result.ok || slots->fail(result.detail);
} catch (const std::exception &error) {
    return slots->fail(error.what());
}

bool saturn_state_slots_save(SaturnStateSlots *slots, unsigned slot)
try {
    if (!saturn_state_slots_finish(slots))
        std::fprintf(stderr, "The state before this one was not written: %s\n", slots->reason.c_str());
    slots->state = saturn_machine_save_state(slots->machine);
    if (!slots->state)
        return slots->fail("the machine could not be saved");
    std::string error;
    slots->writing = slots->store->submit(slot, saturn_machine_frame_count(slots->machine), {},
                                          recomp::persistence::Compression::zlib, error);
    slots->drop();
    return slots->writing || slots->fail(error);
} catch (const std::exception &error) {
    slots->drop();
    return slots->fail(error.what());
}

bool saturn_state_slots_load(SaturnStateSlots *slots, unsigned slot)
try {
    if (!saturn_state_slots_finish(slots))
        return false;
    std::string error;
    return slots->store->load(slot, error) || slots->fail(error);
} catch (const std::exception &error) {
    return slots->fail(error.what());
}

const char *saturn_state_slots_reason(const SaturnStateSlots *slots)
{
    return slots->reason.c_str();
}

void saturn_state_slots_close(SaturnStateSlots *slots)
{
    if (!slots)
        return;
    saturn_state_slots_finish(slots);
    delete slots;
}
