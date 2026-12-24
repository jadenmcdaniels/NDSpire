#pragma once
#include <stdint.h>

// Arguments passed from v35_same.inc (gpu_3d.cpp) into Gpu3D::replayPrefixFast35
// (geom_v35_fast.cpp). Keeping replayPrefixFast35 in its own translation unit
// preserves gpu_3d.o's PGO inline-unit-growth budget.
struct Fast35Block {
    uint16_t n, m;
    const uint8_t *start;
};
struct Fast35Witness {
    uint16_t n, m, flags, ch;
    const uint8_t *at;
};
struct Fast35Args {
    const uint16_t *offset;
    const uint8_t *initState;
    const Fast35Block *blocks;
    const Fast35Witness *files;
    const uint16_t *slots;
    void *snapScratch;
    uint32_t vn;
    uint32_t vpre;
    uint32_t vstat;
    bool bankOk;
};
