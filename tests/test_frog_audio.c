#include "frog_audio.h"
#include "pet_volume.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    assert(pet_volume_adjust(0, -1) == 0);
    assert(pet_volume_adjust(PET_VOLUME_MAX, 1) == PET_VOLUME_MAX);
    assert(pet_volume_sample(30000, 0) == 0);
    assert(pet_volume_sample(30000, 1) < 500);
    assert(pet_volume_sample(-32768, PET_VOLUME_MAX) == -32768);
    for (unsigned level = 1; level <= PET_VOLUME_MAX; ++level)
    {
        assert(pet_volume_adjust(level - 1, 1) == level);
        assert(pet_volume_adjust(level, -1) == level - 1);
        assert(pet_volume_sample(30000, level) > pet_volume_sample(30000, level - 1));
    }

    FILE *output = argc == 2 ? fopen(argv[1], "wb") : NULL;
    assert(argc != 2 || output);
    FrogAudio clip = {0}, restarted = {0};
    int16_t samples[640], first[640];
    unsigned total = 0, peak = 0;
    for (unsigned count; (count = frog_audio_render(&clip, samples, 320, PET_VOLUME_MAX)); )
    {
        if (!total) memcpy(first, samples, sizeof(first));
        total += count;
        for (unsigned i = 0; i < count; ++i)
        {
            assert(samples[2 * i] == samples[2 * i + 1]);
            unsigned magnitude = (unsigned)abs(samples[2 * i]);
            if (magnitude > peak) peak = magnitude;
            if (output) assert(fwrite(samples + 2 * i, sizeof(int16_t), 1, output) == 1);
        }
        for (unsigned i = 2 * count; i < 640; ++i) assert(samples[i] == 0);
    }
    if (output) fclose(output);
    assert(total == FROG_LAUGH_SAMPLES && peak > 4096);
    for (unsigned i = 0; i < 640; ++i) assert(samples[i] == 0);
    assert(frog_audio_render(&restarted, samples, 320, PET_VOLUME_MAX) == 320);
    assert(memcmp(first, samples, sizeof(first)) == 0);
    restarted.sample = 0;
    assert(frog_audio_render(&restarted, samples, 320, 0) == 320);
    for (unsigned i = 0; i < 640; ++i) assert(samples[i] == 0);
    printf("PASS all volume levels and %u decoded laugh samples, peak=%u, restart and silence\n", total, peak);
    return 0;
}
