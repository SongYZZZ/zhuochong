#include "pet_voice_trim.h"

void pet_voice_trim_add(PetVoiceTrim *trim, const int16_t *frame)
{
    if (trim->count == PET_VOICE_LEVELS) return;
    int bias = 0;
    for (unsigned i = 0; i < PET_VOICE_FRAME_SAMPLES; ++i) bias += frame[i];
    bias /= PET_VOICE_FRAME_SAMPLES;

    unsigned energy = 0;
    for (unsigned i = 0; i < PET_VOICE_FRAME_SAMPLES; ++i)
    {
        int sample = frame[i] - bias;
        energy += (unsigned)(sample < 0 ? -sample : sample);
    }
    trim->levels[trim->count++] = (uint16_t)(energy / PET_VOICE_FRAME_SAMPLES);
}

PetVoiceSlice pet_voice_trim_slice(const PetVoiceTrim *trim)
{
    enum { QUIET_FRAMES = 6, GUARD_FRAMES = 12, MIN_REMOVED = 4 };
    PetVoiceSlice whole = {0, trim->count * PET_VOICE_FRAME_BYTES};
    if (trim->count <= GUARD_FRAMES) return whole;

    /* Use the quietest sustained interval, not a single quiet sample. */
    unsigned floor = UINT16_MAX;
    for (unsigned start = 0; start + QUIET_FRAMES <= trim->count; ++start)
    {
        unsigned ceiling = 0;
        for (unsigned i = start; i < start + QUIET_FRAMES; ++i)
            if (trim->levels[i] > ceiling) ceiling = trim->levels[i];
        if (ceiling < floor) floor = ceiling;
    }
    unsigned quiet_margin = floor / 2 > 12 ? floor / 2 : 12;
    unsigned quiet = floor + quiet_margin;
    unsigned first = trim->count, last = 0, strong = 0;
    for (unsigned i = 0; i < trim->count; ++i)
    {
        unsigned level = trim->levels[i];
        if (level <= quiet) continue;
        if (first == trim->count) first = i;
        last = i + 1;
        if (level >= floor * 3 + 24) ++strong;
    }
    /* Keep the original on silence, weak input or isolated clicks. */
    if (strong < 3) return whole;

    unsigned start = first >= GUARD_FRAMES + MIN_REMOVED ? first - GUARD_FRAMES : 0;
    unsigned end = trim->count - last >= GUARD_FRAMES + MIN_REMOVED ? last + GUARD_FRAMES : trim->count;
    PetVoiceSlice result = {start * PET_VOICE_FRAME_BYTES, (end - start) * PET_VOICE_FRAME_BYTES};
    return result;
}
