#ifndef SPARKLIFE_FROG_AUDIO_H
#define SPARKLIFE_FROG_AUDIO_H

#include "frog_laugh_asset.h"

typedef struct {
    unsigned sample;
    int predictor, step_index;
} FrogAudio;

unsigned frog_audio_render(FrogAudio *clip, int16_t *stereo, unsigned frames, unsigned volume);

#endif
