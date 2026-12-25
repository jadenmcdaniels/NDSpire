/* W1.2: the ARMv5TE geometry kernels that replace whole Gpu3D handlers (geom_arm.cpp), and the packed operands they
 * read. A pack is a 16-bit copy of engine state, valid while its owner is the engine asking: every writer of that state
 * says GEOM_LIGHT_STALE() / GEOM_DIR_STALE(). Not state: nothing saves it, and a stale one is rebuilt. */
#pragma once
#include <cstdint>

#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_PROBE) && !defined(GEOM_S0PROBE) && !defined(GEOM_ARM_C)
#define GEOM_ARM 1
#endif

#ifdef GEOM_ARM
// The kernels' data, before the command tables they jump through (one base register for both). One enabled light: its
// vector and half vector negated, and the colour products. The direction and clip matrices are read where they are (a
// 32-bit entry's low half is the entry when it fits): dirOwner and clipOwner say that this was checked
struct GeomArmData {
    const void *owner;    // the engine whose light this is, or null
    uint32_t key;         // enabledLights; with GEOM_PACK_BAD, those lights do not fit the pack
    const void *dirOwner; // the engine whose direction matrix fits, or null
    uint32_t round;       // 4095: -(v >> 12) == (4095 - v) >> 12
    int16_t lx, ly, lz;   // the negated light vector
    uint16_t hasSpec;
    int16_t diff[4];
    uint32_t base[3];     // (emission + ambient product) << 18
    int16_t hx, hy, hz;   // the negated half vector
    uint16_t useShin;
    int16_t spec[4];
    uint32_t pad;
    const char *clipOwner; // the engine whose clip matrix fits 16 bits (plus 1: checked, and does not), or null
    uint32_t v35High;     // live35's high (v35_prefix.inc), which every vertex reads
    uint32_t on;          // nds_geomarm (its symbol is this word)
    uint32_t pad2[13];
    const void *direct[256], *replay[256]; // the two loops' handlers by command
};
enum { GEOM_PACK_BAD = 0x100 };
extern "C" GeomArmData geom_arm_data;
#define GEOM_LIGHT_STALE() (geom_arm_data.owner = nullptr)
#define GEOM_DIR_STALE() (geom_arm_data.dirOwner = nullptr)
#define GEOM_CLIP_STALE() (geom_arm_data.clipOwner = nullptr)
#define GEOM_V35_HIGH geom_arm_data.v35High
// The C++ handler a kernel replaces: out of the hot code, and a weak symbol so that the kernel's definition wins. GCC
// must not look through it (it would believe the kernel keeps the registers and memory this body keeps); not a volatile
// asm: that is an exit edge to gcov, and the function would lose its profile
#define GEOM_ARM_STATIC // (data the kernels name)
// (with the replaced bodies out of the way GCC has room to inline more: kept as it was, so that nothing after it moves)
#define GEOM_NOINLINE __attribute__((noinline))
#define GEOM_REPLACED __attribute__((noinline, section(".palext")))
#define GEOM_REPLACED_WEAK __attribute__((noinline, weak, section(".palext")))
#define GEOM_OPAQUE(v) __asm__("" : "+r"(v) :: "r1", "r2", "r3", "r12", "lr", "cc", "memory")
// The next command of a recording for the C++ loop: the common ones before it are run (geom_replay_hot), cp and w moved
// past them; END_VTXS, which does nothing, at the end or when a vertex opened a skim
#define GEOM_REPLAY_NEXT(gpu, cp, w, seg) ({ \
    register uint32_t r0_ __asm__("r0") = (uint32_t)(gpu); \
    register const uint8_t *r1_ __asm__("r1") = (cp); \
    register const uint32_t *r2_ __asm__("r2") = (w); \
    register const uint8_t *r3_ __asm__("r3") = (seg); \
    __asm__("bl geom_replay_hot" : "+r"(r0_), "+r"(r1_), "+r"(r2_), "+r"(r3_) :: "r12", "lr", "cc", "memory"); \
    (cp) = r1_; (w) = r2_; r0_; })
#else
#define GEOM_LIGHT_STALE() ((void)0)
#define GEOM_DIR_STALE() ((void)0)
#define GEOM_CLIP_STALE() ((void)0)
#define GEOM_V35_HIGH geomV35High
static uint32_t geomV35High __attribute__((unused)) = ~0u;
#define GEOM_ARM_STATIC static
#define GEOM_NOINLINE
#define GEOM_REPLACED
#define GEOM_REPLACED_WEAK
#define GEOM_OPAQUE(v) ((void)0)
#define GEOM_REPLAY_NEXT(gpu, cp, w, seg) (*(cp)++)
#endif
