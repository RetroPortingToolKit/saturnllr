#include "saturnllr/disc_layout.h"

enum { SAMPLES = 17, SYSTEM_SECTORS = 16, DATA_BYTES = 2048 };

typedef void (*Visit)(void *user, const void *bytes, size_t size);

static bool visit_sector(const SaturnDiscSource *disc, uint32_t fad, Visit visit, void *user)
{
    uint8_t sector[SATURN_CD_RAW_BYTES];
    if (!disc->read_sector(disc->user, fad, sector))
        return false;
    visit(user, sector, sizeof(sector));
    return true;
}

bool saturn_disc_visit_samples(const SaturnDiscSource *disc, Visit visit, void *user)
{
    const SaturnDiscLayout *layout = &disc->layout;
    for (unsigned i = 0; i < layout->track_count; ++i) {
        const uint32_t first = layout->start_fad[i];
        const uint32_t end = i + 1 < layout->track_count ? layout->start_fad[i + 1] : layout->leadout_fad;
        const unsigned samples = layout->data_track[i] && end - first >= SAMPLES ? SAMPLES : 1;
        const char key[] = {(char)(first >> 16), (char)(first >> 8), (char)first,
                            (char)(end >> 16), (char)(end >> 8), (char)end, (char)layout->data_track[i]};
        visit(user, key, sizeof(key));
        for (unsigned n = 0; n < samples; ++n)
            if (!visit_sector(disc, first + (end - first - 1) * n / samples, visit, user))
                return false;
    }
    return true;
}

bool saturn_disc_visit_program(const SaturnDiscSource *disc, Visit visit, void *user)
{
    const SaturnDiscLayout *layout = &disc->layout;
    if (!layout->data_track[0]) /* An audio disc starts none. */
        return true;
    const uint32_t first = layout->start_fad[0], end = layout->track_count > 1 ? layout->start_fad[1] : layout->leadout_fad;
    for (uint32_t fad = first; fad < end && fad < first + SYSTEM_SECTORS; ++fad)
        if (!visit_sector(disc, fad, visit, user))
            return false;
    SaturnDiscFileInfo files[SATURN_DISC_DIRECTORY_WINDOW];
    unsigned count;
    bool more;
    if (!disc->read_directory || !disc->read_directory(disc->user, NULL, 2, files, &count, &more) || !count)
        return true; /* The samples stand for a disc without files. */
    const SaturnDiscFileInfo *file = &files[2];
    const uint32_t sectors = file->size / DATA_BYTES + (file->size % DATA_BYTES != 0);
    if (file->fad < first || file->fad > end || sectors > end - file->fad)
        return true;
    for (uint32_t n = 0; n < sectors; ++n)
        if (!visit_sector(disc, file->fad + n, visit, user))
            return false;
    return true;
}
