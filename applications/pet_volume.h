#ifndef SPARKLIFE_VOLUME_H
#define SPARKLIFE_VOLUME_H

enum { PET_VOLUME_MAX = 10, PET_VOLUME_DEFAULT = 6 };

static inline unsigned pet_volume_adjust(unsigned level, int change)
{
    int next = (int)level + change;
    if (next < 0) return 0;
    if (next > PET_VOLUME_MAX) return PET_VOLUME_MAX;
    return (unsigned)next;
}

static inline int pet_volume_sample(int sample, unsigned level)
{
    /* 4 dB between audible levels. The first level is about -36 dB. */
    static const unsigned gain[] = {0, 65, 103, 163, 258, 410, 649, 1029, 1631, 2584, 4096};
    return sample * (int)gain[level <= PET_VOLUME_MAX ? level : PET_VOLUME_MAX] / 4096;
}

#endif
