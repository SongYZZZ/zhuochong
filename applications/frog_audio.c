#include "frog_audio.h"
#include "pet_volume.h"

/* IMA WAV mono blocks start with a signed seed, an index and a reserved byte. */
unsigned frog_audio_render(FrogAudio *clip, int16_t *stereo, unsigned frames, unsigned volume)
{
    static const uint16_t steps[] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
        34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
        157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
        598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707,
        1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
        5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
        15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
    };
    static const int8_t index_change[] = {-1, -1, -1, -1, 2, 4, 6, 8};
    enum { SAMPLES_PER_BLOCK = 1 + 2 * (FROG_LAUGH_BLOCK_BYTES - 4) };
    unsigned count = clip->sample < FROG_LAUGH_SAMPLES ? FROG_LAUGH_SAMPLES - clip->sample : 0;
    if (count > frames) count = frames;
    for (unsigned i = 0; i < count; ++i, ++clip->sample)
    {
        unsigned index = clip->sample % SAMPLES_PER_BLOCK;
        const uint8_t *block = frog_laugh_data + clip->sample / SAMPLES_PER_BLOCK * FROG_LAUGH_BLOCK_BYTES;
        if (index == 0)
        {
            clip->predictor = (int16_t)((unsigned)block[1] << 8 | block[0]);
            clip->step_index = block[2] < 89 ? block[2] : 88;
        }
        else
        {
            unsigned nibble = index - 1;
            unsigned code = block[4 + nibble / 2] >> (4 * (nibble & 1)) & 15;
            int delta = (2 * (int)(code & 7) + 1) * steps[clip->step_index] / 8;
            clip->predictor += code & 8 ? -delta : delta;
            if (clip->predictor < -32768) clip->predictor = -32768;
            if (clip->predictor > 32767) clip->predictor = 32767;
            clip->step_index += index_change[code & 7];
            if (clip->step_index < 0) clip->step_index = 0;
            if (clip->step_index > 88) clip->step_index = 88;
        }
        stereo[2 * i] = stereo[2 * i + 1] = (int16_t)pet_volume_sample(clip->predictor, volume);
    }
    for (unsigned i = 2 * count; i < 2 * frames; ++i) stereo[i] = 0;
    return count;
}
