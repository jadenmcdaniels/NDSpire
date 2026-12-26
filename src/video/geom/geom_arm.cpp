/* W1.2: ARMv5TE kernels of the geometry engine: NORMAL and the vertex (transform, list and polygon count), and the two
 * loops that run command streams, the direct mode's packed words (Gpu3D::directFast) and a recording (Gpu3D::replay),
 * with those and the other common commands in line. A kernel defines a Gpu3D member whose C++ body in gpu_3d.cpp is
 * weak: it does the usual case and goes to that body (geom_c_*) for every other, so no rule is written twice. Matrix
 * entries that were seen to fit 16 bits are read as halfwords, for the single-cycle multiplies. Offsets come from
 * offsetof: the member order stays free. */
#include <cstddef>
#include "geom_arm.h"
#include "geom_kernels.h"
#include "../../noods/core/settings.h"
#ifdef GEOM_CHECK
#include "geom_check.h"
#endif

#ifdef GEOM_ARM
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
extern "C" {
extern int nds_geomarm; // (headless geomarm=0|1: 0 runs the C++ bodies; in geom_arm_data, read once a chunk)
void geom_c_normalCmd(Gpu3D *gpu, uint32_t param);
bool geom_c_replayQuads(Gpu3D *gpu, void *ch, const uint8_t *cmd, const uint32_t *word);
void geom_replay_quads_arm(Gpu3D *gpu, const void *q, const void *end);
}

static inline bool fits(int32_t v) { return (uint32_t)v + 21840u <= 43680u; }

// NORMAL's miss: pack the light and run the kernel again, or run the C++ body (warm: every change of light comes here)
__attribute__((noinline)) void Gpu3D::geomNormalSlow(uint32_t param) {
    GeomArmData &p = geom_arm_data;
    const uint32_t lights = enabledLights, one = lights & 0xF;
    if (!one || (one & (one - 1)) || textureCoordMode == 2 || !nds_geomarm ||
        (p.owner == this && (p.key == lights || p.key == (lights | GEOM_PACK_BAD)))) // (packed: the matrix did not fit)
        return geom_c_normalCmd(this, param);
    if (lightDiffMask & LIGHT_DIRTY) updateLightTerms();
    const int i = __builtin_ctz(one);
    const Vector &l = lightVector[i], &h = halfVector[i];
    const LightTerm &lt = lightTerm[i];
    p.round = 4095;
    p.lx = (int16_t)-l.x; p.ly = (int16_t)-l.y; p.lz = (int16_t)-l.z;
    p.hx = (int16_t)-h.x; p.hy = (int16_t)-h.y; p.hz = (int16_t)-h.z;
    p.useShin = shininessEnabled;
    p.hasSpec = (lightSpecMask >> i) & 1;
    p.diff[0] = lt.diff[0]; p.diff[1] = lt.diff[1]; p.diff[2] = lt.diff[2]; // (0 without the light's lightDiffMask bit)
    p.spec[0] = lt.spec[0]; p.spec[1] = lt.spec[1]; p.spec[2] = lt.spec[2];
    const uint32_t e = emissionColor;
    p.base[0] = ((e & 0x3F) + (uint32_t)lt.amb[0]) << 18;
    p.base[1] = (((e >> 6) & 0x3F) + (uint32_t)lt.amb[1]) << 18;
    p.base[2] = (((e >> 12) & 0x3F) + (uint32_t)lt.amb[2]) << 18;
    // The transformed normal's components are below 2^15 (the kernel's check of the matrix): with these, the dot
    // products and 4095 stay in 32 bits (3 x 21840 x 2^15 < 2^31 - 4096)
    const bool ok = fits(l.x) && fits(l.y) && fits(l.z) && fits(h.x) && fits(h.y) && fits(h.z);
    p.key = ok ? lights : lights | GEOM_PACK_BAD;
    p.owner = this;
    if (ok) normalCmd(param);
    else geom_c_normalCmd(this, param);
}

extern "C" void geom_c_vertexSlow(Vertex *v, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t xm, uint16_t ym);
// A vertex processVertices' kernel leaves: W out of its range, or outside the clip volume
__attribute__((section(".palext"), noinline)) void Gpu3D::geomVertexSlow(Vertex *v) {
    const int r = Settings::highRes3D != 0;
    geom_c_vertexSlow(v, (uint16_t)(viewport[0] << r), (uint16_t)(viewport[1] << r), (uint16_t)(viewport[2] << r),
                      (uint16_t)(viewport[3] << r), (uint16_t)((0x200 << r) - 1), (uint16_t)((0x100 << r) - 1));
}

__attribute__((noinline)) bool Gpu3D::replayQuads(DlChunk *ch, const uint8_t *cmd, const uint32_t *word) {
    if (!nds_geomarm) return geom_c_replayQuads(this, ch, cmd, word);
    const int32_t *m = clip.data;
    if (textureCoordMode || geomFlags || skimPlane || !(ch->exit.flags & DLE_VALID) ||
        (ch->nVtx & 3) || ((ch->exit.flags & DLE_BEGIN) ? ch->exit.begin != 1 :
            (polygonType != 1 || (vertexCount & 3))) ||
        (m[1] | m[2] | m[3] | m[4] | m[8]) ||
        vertexCountIn + GEOM_CLIP_MAX * (ch->nVtx / 4) > 6144 ||
        polygonCountIn + ch->nVtx / 4 > 2048) return false;
    if (!ch->quad && !compileQuads(ch, cmd, word)) return false;
    if (ch->exit.flags & DLE_BEGIN) beginVtxsCmd(1);
    const DlQuad *q = &quadBank()->data[ch->quad - 1];
    const DlQuad *end = q + ch->nVtx / 4;
    uint8_t arm = skimArm;
    skimArm = 0;
    geom_replay_quads_arm(this, q, end);
    vertexCount += ch->nVtx;
#ifdef GEOM_CHECK
    geomCheckStats.submitted += ch->nVtx;
#endif
    skimArm = arm;
    savedVertex.x = ch->exit.x; savedVertex.y = ch->exit.y; savedVertex.z = ch->exit.z;
    texCoordCmd(ch->exit.tex);
    return true;
}

#define O(name, ...) [name] "i"(offsetof(Gpu3D, __VA_ARGS__))
#define D(name, field) [name] "i"(offsetof(GeomArmData, field) - offsetof(GeomArmData, direct))

// Everything in assembly: one function for the compiler (never called; its operands are the offsets), the kernels in
// sections of their own. In all of them r11 = the engine, r7 = the loop's command table (the data lies \P bytes before
// it), r0-r6, r12, lr free
__attribute__((naked, used, section(".palext"))) void Gpu3D::geomArmCode() {
    static_assert(offsetof(GeomArmData, round) == 12 && offsetof(GeomArmData, lx) == 16 &&
                  offsetof(GeomArmData, diff) == 24 && offsetof(GeomArmData, base) == 32 &&
                  offsetof(GeomArmData, hx) == 44 && offsetof(GeomArmData, spec) == 52, "NORMAL's ldm order");
    static_assert(offsetof(GeomArmData, direct) == 80 && offsetof(GeomArmData, replay) == 1104, "the tables' places");
    static_assert(offsetof(Gpu3D, viewport) == offsetof(Gpu3D, shininess) + 128,
                  "a specular level of 1.0 reads the byte after the table (lightOfSpec)");
    static_assert(offsetof(Gpu3D, t) == offsetof(Gpu3D, s) + 2 && offsetof(Gpu3D, s) % 4 == 0, "TEXCOORD stores a word");
    static_assert(sizeof(_Polygon) == 32 && offsetof(_Polygon, paletteAddr) == 4 && offsetof(_Polygon, textureFmt) == 12 &&
                  offsetof(_Polygon, vertices) == 18 && offsetof(_Polygon, size) == 20 && offsetof(_Polygon, crossed) == 23 &&
                  offsetof(_Polygon, clockwise) == 24, "geom_poly's words of a polygon");
    static_assert(sizeof(Vertex) == 24 && sizeof(savedPolygon.paletteAddr) == 4 && sizeof(matrixMode) == 1 &&
                  sizeof(polygonType) == 4 && sizeof(vertexCount) == 4 && sizeof(vertexCountIn) == 2 &&
                  sizeof(gxDone) == 2 && sizeof(Entry) == 8 && offsetof(Entry, param) == 4 && sizeof(clockwise) == 1 &&
                  sizeof(polygonCountIn) == 2 && sizeof(processCount) == 2 &&
                  sizeof(viewport) == 8 && offsetof(Gpu3D, viewport) % 4 == 0 && offsetof(Gpu3D, viewportNext) % 4 == 0 &&
                  GF_SKIP == 1 && sizeof(Settings::highRes3D) == 4 && sizeof(fifo.count) == 4 && sizeof(stretchCmds) == 4 &&
                  GEOM_CLIP_MAX == 64 && offsetof(Vertex, x) == 0 && offsetof(Vertex, y) == 4 &&
                  offsetof(Vertex, z) == 8 && offsetof(Vertex, w) == 12 && offsetof(Vertex, s) == 16 &&
                  offsetof(Vertex, t) == 18 && offsetof(Vertex, color) == 20 &&
                  sizeof(DlQuad) == 32 && offsetof(DlQuad, x0) == 0 && offsetof(DlQuad, x1) == 2 &&
                  offsetof(DlQuad, y0) == 4 && offsetof(DlQuad, z0) == 6 && offsetof(DlQuad, y1) == 8 &&
                  offsetof(DlQuad, z1) == 10 && offsetof(DlQuad, normal) == 12 && offsetof(DlQuad, tex) == 16, "the widths below");
    __asm__(
R"(
    .equ oLIGHTS, %c[lights]
    .equ oTCM,    %c[tcm]
    .equ oCOLOR,  %c[sv] + 20
    .equ oSV,     %c[sv]
    .equ oSHIN,   %c[shin]
    .equ oDIR,    %c[dir]
    .equ oCLIP,   %c[clip]
    .equ oTEX,    %c[tex]
    .equ oST,     %c[st]
    .equ oCD,     %c[clipDirty]
    .equ oGF,     %c[geomFlags]
    .equ oSKIM,   %c[skimPlane]
    .equ oVIN,    %c[verticesIn]
    .equ oVCI,    %c[vertexCountIn]
    .equ oVC,     %c[vertexCount]
    .equ oPT,     %c[polygonType]
    .equ oARM,    %c[arm]
    .equ oPC,     %c[pc]
    .equ oVP,     %c[vp]
    .equ oVPN,    %c[vpn]
    .equ oEMI,    %c[emi]
)"
        :: O(lights, enabledLights), O(tcm, textureCoordMode), O(sv, savedVertex), O(shin, shininess), O(dir, direction),
           O(clip, clip), O(tex, texture), O(st, s), O(clipDirty, clipDirty), O(geomFlags, geomFlags),
           O(skimPlane, skimPlane), O(verticesIn, verticesIn), O(vertexCountIn, vertexCountIn),
           O(vertexCount, vertexCount), O(polygonType, polygonType), O(arm, skimArm), O(pc, processCount),
           O(vp, viewport), O(vpn, viewportNext), O(emi, emissionColor));
    __asm__( // (an asm takes 30 operands)
R"(
    .equ oTR,     %c[triRem]
    .equ oPA,     %c[polygonAttr]
    .equ oPAL,    %c[pal]
    .equ oMM,     %c[matrixMode]
    .equ oGX,     %c[gxFifo]
    .equ oGXN,    %c[gxFifoCount]
    .equ oFC,     %c[fifoCount]
    .equ oSC,     %c[stretch]
    .equ oDONE,   %c[gxDone]
    .equ ARMRUN,  %c[armrun]
    .equ oFBUF,   %c[fbuf]
    .equ oFCAP,   %c[fcap]
    .equ oFHEAD,  %c[fhead]
    .equ oCOORD,  %c[coord]
    .equ oPROJ,   %c[proj]
    .equ oPIN,    %c[pin]
    .equ oPCI,    %c[pci]
    .equ oSP,     %c[sp]
    .equ oCW,     %c[cw]
    .equ oRF,     %c[rf]
    .equ oRB,     %c[rb]
    .equ V35,     %c[v35]
    .equ CHECK,   %c[check]
    .equ P_D, 80
    .equ P_R, 1104
    .equ dDIROWN, 8
    .equ dCLIP,  %c[clipOwner] + 80
    .equ dHIGH,  %c[high] + 80
    .equ dON,    %c[on] + 80

    .macro fn name
    .section .text.\name,"ax",%%progbits
    .align  5
    .global \name
    .type   \name, %%function
\name:
    .endm

    .macro  addo d, n, off              @ (one instruction in the emulator's build; the check build's offsets differ)
    .if ((\off) & ~0x3FC) && ((\off) & ~0xFF0)
    add     \d, \n, #((\off) & 0xFF)
    add     \d, \d, #((\off) & 0xF00)
    .else
    add     \d, \n, #(\off)
    .endif
    .endm

    .macro clamp6 a, b, c
    cmp     \a, #63
    movgt   \a, #63
    cmp     \b, #63
    movgt   \b, #63
    cmp     \c, #63
    movgt   \c, #63
    .endm

    @ (a, b, c) += or = row . n, the entries' low halves
    .macro in8192 a, b, c, k, acc
    add     \a, \a, \k
    add     \b, \b, \k
    add     \c, \c, \k
    orr     \acc, \acc, \a
    orr     \acc, \acc, \b
    orr     \acc, \acc, \c
    .endm

    @ ---- NORMAL: r1 = the word. A component n has 10 bits: (8 n . m) >> 12 == n . m >> 9. A level times a colour
    @ product needs 24 bits; the base << 18 rides along. On a miss to \slow with r1 as it came
    .macro  NORMAL P, slow, done
    sub     r12, r7, #\P
    ldrb    r0, [r11, #oLIGHTS]
    ldr     r6, [r11, #oTCM]
    ldmia   r12, {r2, r3, r4}           @ owner key dirOwner
    cmp     r2, r11
    cmpeq   r3, r0
    bne     \slow
    cmp     r6, #2
    beq     \slow
    cmp     r4, r11
    addo    r2, r11, oDIR
    bne     25f
21:
    ldmia   r2!, {r3, r4, r5, r6}
    mov     r0, r1, lsl #22
    mov     r0, r0, asr #22
    smulbb  r3, r3, r0
    smulbb  r4, r4, r0
    smulbb  r5, r5, r0
    ldmia   r2, {r6, r12, lr}
    mov     r0, r1, lsl #12
    mov     r0, r0, asr #22
    smlabb  r3, r6, r0, r3
    smlabb  r4, r12, r0, r4
    smlabb  r5, lr, r0, r5
    add     r2, r2, #16
    ldmia   r2, {r6, r12, lr}
    mov     r0, r1, lsl #2
    mov     r0, r0, asr #22
    smlabb  r3, r6, r0, r3
    smlabb  r4, r12, r0, r4
    smlabb  r5, lr, r0, r5
    sub     r12, r7, #\P - 12 - 4       @ (P - 12 has no immediate for every P)
    ldr     r0, [r12, #-4]              @ 4095
    ldmia   r12!, {r1, r2}              @ lx|ly lz|hasSpec
    mov     r3, r3, asr #9
    mov     r4, r4, asr #9
    mov     r5, r5, asr #9
    smlabb  r0, r1, r3, r0
    smlatb  r0, r1, r4, r0
    smlabb  r0, r2, r5, r0
    mov     r0, r0, asr #12
    bic     r0, r0, r0, asr #31
    cmp     r0, #4096
    movgt   r0, #4096
    tst     r2, #0x10000
    bne     23f
    ldmia   r12, {r1, r2, r3, r4, r5}   @ dr|dg db base[3]
    smlabb  r3, r1, r0, r3
    smlatb  r4, r1, r0, r4
    smlabb  r5, r2, r0, r5
    mov     r3, r3, lsr #18
    mov     r4, r4, lsr #18
    mov     r5, r5, lsr #18
22:
    clamp6  r3, r4, r5
    orr     r3, r3, r4, lsl #6
    orr     r3, r3, r5, lsl #12
    str     r3, [r11, #oCOLOR]
    \done
23: @ with a specular product
    add     r6, r12, #20
    ldr     lr, [r12, #-12]             @ 4095
    ldmia   r6!, {r1, r2}               @ hx|hy hz|useShin
    smlabb  lr, r1, r3, lr
    smlatb  lr, r1, r4, lr
    smlabb  lr, r2, r5, lr
    mov     lr, lr, asr #12
    bic     lr, lr, lr, asr #31
    cmp     lr, #4096
    movgt   lr, #4096
    smulbb  lr, lr, lr
    tst     r2, #0x10000
    addne   r2, r11, lr, lsr #17        @ (level >> 12) >> 5
    mov     lr, lr, lsr #12
    ldrneb  lr, [r2, #oSHIN]
    movne   lr, lr, lsl #4
    ldmia   r12, {r1, r2, r3, r4, r5}
    smlabb  r3, r1, r0, r3
    smlatb  r4, r1, r0, r4
    smlabb  r5, r2, r0, r5
    ldmia   r6, {r1, r2}                @ sr|sg sb
    mov     r3, r3, lsr #18
    mov     r4, r4, lsr #18
    mov     r5, r5, lsr #18
    smulbb  r0, r1, lr
    smultb  r12, r1, lr
    smulbb  r2, r2, lr
    add     r3, r3, r0, lsr #18
    add     r4, r4, r12, lsr #18
    add     r5, r5, r2, lsr #18
    b       22b
25: @ a new direction matrix: with each entry in [-8192, 8191] a component stays below 2^15
    mov     r0, #0
    mov     r6, #8192
    ldmia   r2!, {r3, r4, r5, lr}
    in8192  r3, r4, r5, r6, r0
    ldmia   r2!, {r3, r4, r5, lr}
    in8192  r3, r4, r5, r6, r0
    ldmia   r2, {r3, r4, r5}
    in8192  r3, r4, r5, r6, r0
    sub     r2, r2, #32
    cmp     r0, #16384
    bhs     \slow
    str     r11, [r7, #-(\P - dDIROWN)]
    b       21b
    .endm

    @ ---- TEXCOORD: r1 = the word. Mode 1: the sum's bits 12-27 are the coordinate, so 32 bits of it are enough
    .macro  TEXCOORD done
    ldr     r6, [r11, #oTCM]
    str     r1, [r11, #oST]
    cmp     r6, #1
    beq     31f
    str     r1, [r11, #oSV + 16]
    \done
31:
    addo    r2, r11, oTEX
    mov     r0, r1, lsl #16
    mov     r1, r1, asr #16
    mov     r0, r0, asr #16
    ldmia   r2, {r5, r6}                @ m[0], m[1]
    add     r12, r2, #32
    ldmia   r12, {r3, r4}               @ m[8], m[9]
    add     r12, r2, #48
    ldmia   r12, {r12, lr}              @ m[12], m[13]
    add     r3, r3, r12
    add     r4, r4, lr
    add     r2, r2, #16
    ldmia   r2, {r12, lr}               @ m[4], m[5]
    mla     r3, r5, r0, r3
    mla     r4, r6, r0, r4
    mla     r3, r12, r1, r3
    mla     r4, lr, r1, r4
    mov     r3, r3, lsl #4
    mov     r4, r4, lsl #4
    mov     r3, r3, lsr #16
    mov     r4, r4, lsr #16
    orr     r3, r3, r4, lsl #16
    str     r3, [r11, #oSV + 16]
    \done
    .endm

    .macro  COLOR done
    ands    r2, r1, #0x1F
    movne   r2, r2, lsl #1
    orrne   r2, r2, #1
    ands    r3, r1, #0x3E0
    orrne   r2, r2, r3, lsl #2
    orrne   r2, r2, #1 << 6
    ands    r3, r1, #0x7C00
    orrne   r2, r2, r3, lsl #3
    orrne   r2, r2, #1 << 12
    str     r2, [r11, #oCOLOR]
    \done
    .endm

    @ VTX_DIFF's sums can leave 16 bits, and the commands of two coordinates keep the third: \r there, else to \big
    .macro  isin16 r, big
    mov     r0, \r, lsl #16
    cmp     \r, r0, asr #16
    bne     \big
    .endm
    @ the coordinates a command leaves (the others from the last vertex), stored: r1 x, r2 y, r3 z
    .macro  XYZ cmd, big
    .if \cmd == 0x23                    @ (r1 = x|y, r3 = z)
    mov     r2, r1, asr #16
    mov     r1, r1, lsl #16
    mov     r3, r3, lsl #16
    mov     r1, r1, asr #16
    mov     r3, r3, asr #16
    .elseif \cmd == 0x24
    mov     r2, r1, lsl #12
    mov     r3, r1, lsl #2
    mov     r1, r1, lsl #22
    mov     r2, r2, asr #16
    mov     r3, r3, asr #16
    mov     r1, r1, asr #16
    bic     r2, r2, #0x3F
    bic     r3, r3, #0x3F
    .elseif \cmd == 0x25
    ldr     r3, [r11, #oSV + 8]
    mov     r2, r1, asr #16
    mov     r1, r1, lsl #16
    mov     r1, r1, asr #16
    .elseif \cmd == 0x26
    ldr     r2, [r11, #oSV + 4]
    mov     r3, r1, asr #16
    mov     r1, r1, lsl #16
    mov     r1, r1, asr #16
    .elseif \cmd == 0x28
    addo    r0, r11, oSV
    ldmia   r0, {r4, r5, r6}
    mov     r2, r1, lsl #12
    mov     r3, r1, lsl #2
    mov     r1, r1, lsl #22
    add     r2, r5, r2, asr #22
    add     r3, r6, r3, asr #22
    add     r1, r4, r1, asr #22
    .else
    mov     r3, r1, asr #16
    mov     r2, r1, lsl #16
    ldr     r1, [r11, #oSV]
    mov     r2, r2, asr #16
    .endif
    addo    r0, r11, oSV
    stmia   r0, {r1, r2, r3}
    .if \cmd == 0x25
    isin16  r3, \big
    .elseif \cmd == 0x26
    isin16  r2, \big
    .elseif \cmd == 0x27
    isin16  r1, \big
    .elseif \cmd == 0x28
    isin16  r1, \big
    isin16  r2, \big
    isin16  r3, \big
    .endif
    .endm

    @ ---- a vertex: r1, r2, r3 = its coordinates, stored. \skim: where a polygon that opened a skim goes
    .macro  VERTEX P, skim, done, chkgf=1
41:
    ldrb    r4, [r11, #oCD]
    ldr     r5, [r7, #-(\P - dCLIP)]
    .if \chkgf
    ldrb    r12, [r11, #oGF]
    .endif
    ldr     r6, [r11, #oTCM]
    cmp     r4, #0
    .if \chkgf
    cmpeq   r12, #0
    .endif
    bne     46f
    cmp     r6, #3
    beq     48f
    cmp     r5, r11
    bne     45f
    addo    lr, r11, oCLIP
    ldmia   lr!, {r4, r5, r6, r12}
    smulbb  r4, r4, r1
    smulbb  r5, r5, r1
    smulbb  r6, r6, r1
    smulbb  r12, r12, r1
    ldmia   lr!, {r0, r1}
    smlabb  r4, r0, r2, r4
    smlabb  r5, r1, r2, r5
    ldmia   lr!, {r0, r1}
    smlabb  r6, r0, r2, r6
    smlabb  r12, r1, r2, r12
    ldmia   lr!, {r0, r1}
    smlabb  r4, r0, r3, r4
    smlabb  r5, r1, r3, r5
    ldmia   lr!, {r0, r1}
    smlabb  r6, r0, r3, r6
    smlabb  r12, r1, r3, r12
    ldmia   lr, {r0, r1, r2, r3}
    add     r4, r0, r4, asr #12
    add     r5, r1, r5, asr #12
    add     r6, r2, r6, asr #12
    add     r12, r3, r12, asr #12
42: @ r4, r5, r6, r12 = the vertex: into the list, with the coordinates and the colour as they are
    addo    lr, r11, oVIN
    ldr     r2, [lr]
    ldrh    r3, [lr, #oVCI - oVIN]
    ldr     r0, [r11, #oSV + 16]
    ldr     r1, [r11, #oSV + 20]
    cmp     r3, #6144
    bhs     49f
    add     r2, r2, r3, lsl #4
    add     r2, r2, r3, lsl #3
    stmia   r2!, {r4, r5, r6, r12}
    add     r3, r3, #1
    stmia   r2, {r0, r1}
    strh    r3, [lr, #oVCI - oVIN]
    .if CHECK
    ldr     r2, =geomCheckStats + %c[submitted]
    ldmia   r2, {r0, r1}
    adds    r0, r0, #1
    adc     r1, r1, #0
    stmia   r2, {r0, r1}
    .endif
    .if V35
    ldr     r0, [r7, #-(\P - dHIGH)]
    cmp     r3, r0
    bhi     47f
    .endif
43:
    ldr     r2, [r11, #oVC]
    ldr     r0, [r11, #oPT]
    add     r2, r2, #1
    cmp     r0, #1
    str     r2, [r11, #oVC]
    beq     431f
    bhi     432f
    ldrb    r1, [r11, #oTR]             @ triangles
    subs    r1, r1, #1
    moveq   r1, #3
    strb    r1, [r11, #oTR]
    beq     44f
    \done
431:
    tst     r2, #3                      @ quads
    beq     44f
    \done
432:
    cmp     r0, #2
    bne     433f
    cmp     r2, #3                      @ a triangle strip
    bge     44f
    \done
433:
    cmp     r2, #4                      @ a quad strip
    blt     434f
    tst     r2, #1
    beq     44f
434:
    \done
44:
    bl      geom_poly
441:
    ldrb    r0, [r11, #oSKIM]
    cmp     r0, #0
    bne     \skim
    \done
45: @ the clip matrix is not known to fit: known not to, or to be looked at (wide 64-bit, scheduled with zero load-use stalls)
    sub     r5, r5, #1
    cmp     r5, r11
    bne     461f
    ldr     r5, [r11, #oCLIP + 0]
    ldr     r6, [r11, #oCLIP + 16]
    ldr     r12, [r11, #oCLIP + 32]
    ldr     r4, [r11, #oCLIP + 48]
    smull   r0, lr, r5, r1
    smlal   r0, lr, r6, r2
    smlal   r0, lr, r12, r3
    mov     r0, r0, lsr #12
    orr     r0, r0, lr, lsl #20
    add     r4, r4, r0
    ldr     r6, [r11, #oCLIP + 4]
    ldr     r12, [r11, #oCLIP + 20]
    ldr     r5, [r11, #oCLIP + 36]
    smull   r0, lr, r6, r1
    ldr     r6, [r11, #oCLIP + 52]
    smlal   r0, lr, r12, r2
    smlal   r0, lr, r5, r3
    mov     r0, r0, lsr #12
    orr     r0, r0, lr, lsl #20
    add     r5, r6, r0
    ldr     r12, [r11, #oCLIP + 8]
    ldr     r6, [r11, #oCLIP + 24]
    smull   r0, lr, r12, r1
    ldr     r12, [r11, #oCLIP + 40]
    smlal   r0, lr, r6, r2
    ldr     r6, [r11, #oCLIP + 56]
    smlal   r0, lr, r12, r3
    mov     r0, r0, lsr #12
    orr     r0, r0, lr, lsl #20
    ldr     r12, [r11, #oCLIP + 12]
    add     r6, r6, r0
    smull   r0, lr, r12, r1
    ldr     r1, [r11, #oCLIP + 28]
    ldr     r12, [r11, #oCLIP + 44]
    smlal   r0, lr, r1, r2
    ldr     r2, [r11, #oCLIP + 60]
    smlal   r0, lr, r12, r3
    mov     r0, r0, lsr #12
    orr     r0, r0, lr, lsl #20
    add     r12, r2, r0
    b       42b
46: @ the clip matrix is out of date, or skip mode
    .if \chkgf
    cmp     r12, #0
    bne     48f
    .endif
461:
    bl      geom_clip_check
    addo    r0, r11, oSV
    ldmia   r0, {r1, r2, r3}
    b       41b
    .if V35
47: @ (live35::note)
    sub     r0, r3, r0
    cmp     r0, #1
    mvnhi   r3, #0
    str     r3, [r7, #-(\P - dHIGH)]
    b       43b
    .endif
48:
    mov     r0, r11
    bl      geom_c_addVertex
    b       441b
49: @ a full list
    .if CHECK
    ldr     r2, =geomCheckStats + %c[submitted]
    ldmia   r2, {r0, r1}
    adds    r0, r0, #1
    adc     r1, r1, #0
    stmia   r2, {r0, r1}
    .endif
    b       441b
    .endm

    @ ================ the handlers as functions
    .macro  RET_N
    ldmia   sp!, {r4-r7, r11, pc}
    .endm
    fn      _ZN5Gpu3D9normalCmdEj
    stmdb   sp!, {r4-r7, r11, lr}
    ldr     r7, 1f
    mov     r11, r0
    NORMAL  P_D, 2f, RET_N
2:
    cmp     r0, #0
    bne     3f
    cmp     r6, #2
    ldrne   r3, [r11, #oEMI]
    strne   r3, [r11, #oCOLOR]
    ldmneia sp!, {r4-r7, r11, pc}
3:
    mov     r0, r11
    ldmia   sp!, {r4-r7, r11, lr}
    b       _ZN5Gpu3D14geomNormalSlowEj
1:  .word   geom_arm_data + P_D
    .size   _ZN5Gpu3D9normalCmdEj, . - _ZN5Gpu3D9normalCmdEj

    fn      _ZN5Gpu3D9addVertexEv
    stmdb   sp!, {r4-r7, r11, lr}
    ldr     r7, 1f
    mov     r11, r0
    addo    r0, r0, oSV
    ldr     r4, [r7, #-(P_D - dON)]
    ldmia   r0, {r1, r2, r3}
    cmp     r4, #1
    bne     3f
    isin16  r1, 3f
    isin16  r2, 3f
    isin16  r3, 3f
    VERTEX  P_D, 2f, RET_N
2:
    RET_N
3:
    mov     r0, r11
    ldmia   sp!, {r4-r7, r11, lr}
    b       geom_c_addVertex
1:  .word   geom_arm_data + P_D
    .ltorg
    .size   _ZN5Gpu3D9addVertexEv, . - _ZN5Gpu3D9addVertexEv

    @ ---- the clip matrix made if it is out of date, and clipOwner: do its first three rows fit the 16-bit products (a
    @ sum of three, each below 2^15 x 21841, in 32 bits)? r11 = the engine; clobbers r0-r6, r12, lr
    fn      geom_clip_check
    ldrb    r0, [r11, #oCD]
    str     lr, [sp, #-8]!
    cmp     r0, #0
    addo    r0, r11, oCLIP
    beq     1f
    mov     r1, #0
    strb    r1, [r11, #oCD]
    addo    r1, r11, oCOORD
    addo    r2, r11, oPROJ
    bl      geom_matmul_arm
    addo    r0, r11, oCLIP
1:
    ldr     r12, =21840
    mov     lr, r12, lsl #1
    ldmia   r0!, {r1-r6}
    add     r1, r1, r12
    add     r2, r2, r12
    cmp     r1, lr
    cmpls   r2, lr
    add     r3, r3, r12
    add     r4, r4, r12
    cmpls   r3, lr
    cmpls   r4, lr
    add     r5, r5, r12
    add     r6, r6, r12
    cmpls   r5, lr
    cmpls   r6, lr
    bhi     2f
    ldmia   r0!, {r1-r6}
    add     r1, r1, r12
    add     r2, r2, r12
    cmp     r1, lr
    cmpls   r2, lr
    add     r3, r3, r12
    add     r4, r4, r12
    cmpls   r3, lr
    cmpls   r4, lr
    add     r5, r5, r12
    add     r6, r6, r12
    cmpls   r5, lr
    cmpls   r6, lr
2:
    ldr     r1, =geom_arm_data
    movls   r0, r11
    addhi   r0, r11, #1
    str     r0, [r1, #dCLIP]
    ldr     pc, [sp], #8
    .ltorg

    @ ================ Gpu3D::addPolygon: the last 3 or 4 vertices of the list are one: its winding, culled or not, wholly
    @ inside or not. The C++ body when a W is not in [0, 2^30). geom_poly: r11 = the engine; clobbers r0-r6, r12, lr
    .macro  inside out                  @ the vertex at r1; r2 = the largest W
    ldmia   r1!, {r3, r4, r5, r6}
    add     r1, r1, #8
    tst     r6, #0xC0000000
    bne     .Lp_bigw
    cmp     r6, r2
    movhi   r2, r6
    add     r3, r3, r6
    add     r4, r4, r6
    add     r5, r5, r6
    cmp     r3, r6, lsl #1
    cmpls   r4, r6, lsl #1
    cmpls   r5, r6, lsl #1
    bhi     \out
    .endm
    .macro  vcopy from, to              @ a vertex, by its place from the list's end (lr)
    sub     r1, lr, #24 * \from
    ldmia   r1, {r3-r8}
    sub     r1, lr, #24 * \to
    stmia   r1, {r3-r8}
    .endm
    .size   geom_clip_check, . - geom_clip_check

    fn      _ZN5Gpu3D10addPolygonEv
    ldr     r1, =nds_geomarm
    ldr     r1, [r1]
    cmp     r1, #1
    bne     geom_c_addPolygon
    stmdb   sp!, {r4-r6, r11, r12, lr}
    mov     r11, r0
    bl      geom_poly
    ldmia   sp!, {r4-r6, r11, r12, pc}
    .ltorg
    .align  5
    .global geom_poly
geom_poly:
    addo    r12, r11, oVIN              @ verticesIn, vertexCountIn, polygonsIn, polygonCountIn
    ldrh    r2, [r12, #oPCI - oVIN]
    ldr     r1, [r11, #oPT]
    ldr     r0, [r12]
    cmp     r2, #2048
    bxhs    lr
    ldrh    r3, [r12, #oVCI - oVIN]
    stmdb   sp!, {r7-r10, r12, lr}
    and     r4, r1, #1
    add     r4, r4, #3                  @ the size
    sub     r3, r3, r4
    add     r0, r0, r3, lsl #4
    add     r0, r0, r3, lsl #3          @ r0 = the first vertex
    cmp     r1, #3
    add     r2, r0, #48
    addeq   r2, r2, #24                 @ (a quad strip's third corner is its last vertex)
    orr     r3, r4, r3, lsl #8
    orr     r3, r3, r1, lsl #28
    stmdb   sp!, {r0, r3}               @ the first vertex; type << 28 | its number << 8 | size
    ldr     r3, [r0]
    ldr     r4, [r0, #4]
    ldr     r5, [r0, #12]
    ldr     r6, [r0, #24]
    ldr     r7, [r0, #28]
    ldr     r8, [r0, #36]
    ldr     r9, [r2]
    ldr     r10, [r2, #4]
    ldr     r12, [r2, #12]
    sub     r6, r6, r3                  @ x1 y1 w1
    sub     r7, r7, r4
    sub     r8, r8, r5
    sub     r9, r9, r3                  @ x2 y2 w2
    sub     r10, r10, r4
    sub     r12, r12, r5
    smull   r1, r2, r7, r12             @ geomPolyDot's cross product
    smull   r3, r4, r8, r10
    subs    r1, r1, r3
    sbc     r2, r2, r4
    smull   r3, r4, r8, r9
    smull   r5, lr, r6, r12
    subs    r3, r3, r5
    sbc     r4, r4, lr
    smull   r5, lr, r6, r10
    smull   r8, r12, r7, r9
    subs    r5, r5, r8
    sbc     lr, lr, r12
    eor     r6, r2, r1, asr #31         @ shifted right by fours until all three fit 32 bits
    eor     r7, r4, r3, asr #31
    eor     r8, lr, r5, asr #31
    orr     r6, r6, r7
    orrs    r6, r6, r8
    beq     1f
    eor     r6, r2, r2, asr #31
    eor     r7, r4, r4, asr #31
    eor     r8, lr, lr, asr #31
    orr     r6, r6, r7
    orr     r6, r6, r8
    clz     r6, r6
    rsb     r6, r6, #36
    bic     r6, r6, #3
    rsb     r7, r6, #32
    mov     r1, r1, lsr r6
    orr     r1, r1, r2, lsl r7
    mov     r3, r3, lsr r6
    orr     r3, r3, r4, lsl r7
    mov     r5, r5, lsr r6
    orr     r5, r5, lr, lsl r7
1:
    ldr     r6, [r0]
    ldr     r7, [r0, #4]
    ldr     r8, [r0, #12]
    smull   r9, r10, r1, r6
    ldr     r4, [sp, #4]
    smlal   r9, r10, r3, r7
    smlal   r9, r10, r5, r8
    @ r8 = 0, 1 or 2 for a dot product of zero, above and below; r12 = savedPolygon.clockwise; r9 = the strip's parity
    orrs    r8, r9, r10
    movne   r8, #1
    movs    r12, r10, lsr #31
    movne   r8, #2
    mov     r5, r4, lsr #28
    cmp     r5, #2
    bne     2f
    ldrb    r9, [r11, #oCW]
    cmp     r9, #0
    cmpne   r8, #0
    eorne   r8, r8, #3
    eor     r9, r9, #1
2:
    cmp     r8, #1
    ldreqb  r3, [r11, #oRF]
    ldrhib  r3, [r11, #oRB]
    movlo   r3, #1
    cmp     r3, #0
    beq     .Lp_culled
    mov     r1, r0
    mov     r2, #0
    inside  .Lp_out
    inside  .Lp_out
    inside  .Lp_out
    ldr     r3, [sp, #4]
    tst     r3, #4
    beq     3f
    inside  .Lp_out
3:
    @ kept as it is: savedPolygon with its vertices, size and winding, and the copy with crossed and the palette's place
    ldr     lr, [sp, #4]
    str     r2, [sp]
    mov     r0, lr, lsr #28
    cmp     r0, #2
    streqb  r9, [r11, #oCW]
    addo    r2, r11, oSP
    ldmia   r2!, {r3-r10}
    and     r1, lr, #0xFF
    mov     lr, lr, lsl #4
    mov     lr, lr, lsr #12             @ the vertices' number
    mov     r7, r7, lsl #16
    mov     r7, r7, lsr #16
    orr     r7, r7, lr, lsl #16
    bic     r8, r8, #0xFF
    orr     r8, r8, r1
    bic     r9, r9, #0xFF
    orr     r9, r9, r12
    sub     r2, r2, #16
    stmia   r2, {r7, r8, r9}
    bic     r8, r8, #0xFF000000
    cmp     r0, #3
    orreq   r8, r8, #0x01000000
    and     r0, r6, #0xFF
    cmp     r0, #2
    movne   r4, r4, lsl #4
    moveq   r4, r4, lsl #3
    addo    r12, r11, oPIN
    ldr     r1, [r12]
    ldrh    r2, [r12, #oPCI - oPIN]
    add     lr, r1, r2, lsl #5
    stmia   lr, {r3-r10}
    @ wsNote(polygonsIn, polygonsOut, polygonCountIn, wShiftOf(the largest W))
    ldr     r3, =wsSide
    ldr     r0, [sp]
    ldmia   r3!, {r4, r5, r6, r7}
    cmp     r4, r1
    beq     4f
    cmp     r5, r1
    bne     .Lp_wsadd
    mov     r6, r7
    add     r3, r3, #2048
    mov     r4, #4
    b       5f
4:
    mov     r4, #0
5:
    cmp     r2, r6
    bhi     6f
    clz     r5, r0
    rsb     r5, r5, #32
    cmp     r0, #0x10000
    subhs   r5, r5, #13
    bichs   r5, r5, #3
    rsblo   r5, r5, #16
    biclo   r5, r5, #3
    rsblo   r5, r5, #0
    cmp     r0, #0
    moveq   r5, #0
    strb    r5, [r3, r2]
    ldr     r3, =wsSide + 8
    add     r5, r2, #1
    str     r5, [r3, r4]
6:
    add     r2, r2, #1
    strh    r2, [r12, #oPCI - oPIN]
    add     sp, sp, #8
    ldmia   sp!, {r7-r10, r12, pc}
.Lp_wsadd:
    mov     r0, r11
    bl      _ZN5Gpu3D5wsAddEv
    addo    r12, r11, oPIN
    ldrh    r2, [r12, #oPCI - oPIN]
    b       6b
.Lp_bigw: @ a W outside [0, 2^30): no x has -x >= -W and x >= -W for one below 0 (but -2^31, its own negative)
    cmp     r6, #0
    bpl     .Lp_odd
    cmp     r6, #0x80000000
    bne     .Lp_out
.Lp_odd: @ nothing is written yet
    mov     r0, r11
    bl      geom_c_addPolygon
    add     sp, sp, #8
    ldmia   sp!, {r7-r10, r12, pc}
.Lp_out: @ a vertex is outside
    mov     r7, #0
    b       1f
.Lp_culled:
    mov     r7, #1
1:
    ldr     r4, [sp, #4]
    addo    r2, r11, oSP
    and     r0, r4, #0xFF
    mov     r3, r4, lsl #4
    mov     r3, r3, lsr #12
    strh    r3, [r2, #18]
    strb    r0, [r2, #20]
    strb    r12, [r2, #24]
    mov     r5, r4, lsr #28
    cmp     r5, #2
    streqb  r9, [r11, #oCW]
    cmp     r7, #0
    bne     .Lp_discard
    @ Inline geomOutsideXY(u = [sp], count = r0). r2 = &savedPolygon, r7 = 0.
    ldr     r1, [sp]
    ldr     r6, [r1, #12]
    ldr     r3, [r1]
    ldr     r4, [r1, #4]
    cmp     r6, #0
    blt     .Lp_doclip
    rsb     r5, r6, #0
    sub     r8, r0, #1
    cmp     r3, r5
    blt     .Lp_oxl
    cmp     r3, r6
    bgt     .Lp_oxr
    cmp     r4, r5
    blt     .Lp_oyl
    cmp     r4, r6
    ble     .Lp_doclip
.Lp_oyr:
    add     r1, r1, #24
    ldr     r6, [r1, #12]
    ldr     r3, [r1]
    ldr     r4, [r1, #4]
    cmp     r6, #0
    blt     .Lp_doclip
    rsb     r5, r6, #0
    cmp     r3, r5
    blt     .Lp_doclip
    cmp     r3, r6
    bgt     .Lp_doclip
    cmp     r4, r6
    ble     .Lp_doclip
    subs    r8, r8, #1
    bne     .Lp_oyr
    b       .Lp_isout
.Lp_oyl:
    add     r1, r1, #24
    ldr     r6, [r1, #12]
    ldr     r3, [r1]
    ldr     r4, [r1, #4]
    cmp     r6, #0
    blt     .Lp_doclip
    rsb     r5, r6, #0
    cmp     r3, r5
    blt     .Lp_doclip
    cmp     r3, r6
    bgt     .Lp_doclip
    cmp     r4, r5
    bge     .Lp_doclip
    subs    r8, r8, #1
    bne     .Lp_oyl
    b       .Lp_isout
.Lp_oxl:
    add     r1, r1, #24
    ldr     r6, [r1, #12]
    ldr     r3, [r1]
    cmp     r6, #0
    blt     .Lp_doclip
    rsb     r5, r6, #0
    cmp     r3, r5
    bge     .Lp_doclip
    subs    r8, r8, #1
    bne     .Lp_oxl
    b       .Lp_isout
.Lp_oxr:
    add     r1, r1, #24
    ldr     r6, [r1, #12]
    ldr     r3, [r1]
    cmp     r6, #0
    blt     .Lp_doclip
    cmp     r3, r6
    ble     .Lp_doclip
    subs    r8, r8, #1
    bne     .Lp_oxr
.Lp_isout:
    mov     r1, #0
    strb    r1, [r2, #20]
    ldr     r4, [sp, #4]
    b       .Lp_discard
.Lp_doclip:
    mov     r1, r0
    mov     r0, r11
    bl      _ZN5Gpu3D15clipPolygonSlowEi
    add     sp, sp, #8
    ldmia   sp!, {r7-r10, r12, pc}
.Lp_discard:
    addo    r12, r11, oVIN
    ldrh    r2, [r12, #oVCI - oVIN]
    movs    r5, r4, lsr #29
    bne     .Lp_strip
    and     r0, r4, #0xFF
    sub     r2, r2, r0
    strh    r2, [r12, #oVCI - oVIN]
    cmp     r7, #0                      @ (one beyond a plane may start a skim of those that follow)
    bne     1f
    ldrb    r0, [r11, #oARM]
    cmp     r0, #1
    subhi   r0, r0, #1
    strhib  r0, [r11, #oARM]
    moveq   r0, r11
    bleq    _ZN5Gpu3D9skimEnterEv
1:
    add     sp, sp, #8
    ldmia   sp!, {r7-r10, r12, pc}
.Lp_strip:
    ldr     lr, [r12]
    ldr     r0, [r11, #oVC]
    add     lr, lr, r2, lsl #4
    add     lr, lr, r2, lsl #3          @ the end of the list
    mov     r9, #2
    tst     r4, #1 << 28
    bne     2f
    cmp     r0, #3
    bne     1f
    str     r9, [r11, #oVC]             @ the first triangle of a strip: its first vertex goes
    vcopy   2, 3
    vcopy   1, 2
    sub     r2, r2, #1
    strh    r2, [r12, #oVCI - oVIN]
    b       4f
1:
    cmp     r2, #6144                   @ a later one: a new strip with the last two vertices
    bhs     4f
    str     r9, [r11, #oVC]
    vcopy   1, 0
    vcopy   2, 1
    add     r2, r2, #1
    strh    r2, [r12, #oVCI - oVIN]
    .if V35
    ldr     r1, =geom_arm_data
    ldr     r0, [r1, #dHIGH]
    cmp     r2, r0
    bls     4f
    sub     r0, r2, r0
    cmp     r0, #1
    mvnhi   r2, #0
    str     r2, [r1, #dHIGH]
    .endif
    b       4f
2:
    str     r9, [r11, #oVC]             @ a quad strip: a new strip with the last two vertices
    cmp     r0, #4
    bne     4f
    vcopy   2, 4
    vcopy   1, 3
    sub     r2, r2, #2
    strh    r2, [r12, #oVCI - oVIN]
4:
    add     sp, sp, #8
    ldmia   sp!, {r7-r10, r12, pc}
    .ltorg

    @ ================ Gpu3D::processVertices: the new vertices to the screen. For 1 <= W < 2^30 and a vertex inside, with
    @ d = 2 W: x = (X + W) w / d, y = (W - Y) h / d, z = 2^15 |Z| / d, floors below 2^15. m = 2^63 / (d << clz d) from
    @ recipTable and one Newton step, below the true value by less than 2^-16 + 2^-30 of it: each quotient by it is the
    @ floor or one less, so the remainder is below 2 d < 2^32: 32 bits of it are enough, and one correction
    .macro  screen n, size, add, mask   @ \n = its numerator / size
    ldr     r8, [sp, #\size]
    mov     r12, \n, lsl r6
    umull   lr, r9, r5, r12
    mul     r12, \n, r8
    mov     r9, r9, lsr #15
    mul     lr, r9, r8
    ldr     r8, [sp, #\add]
    mov     r9, lr, lsr #16
    mla     lr, r7, r9, r12
    ldr     r12, [sp, #\mask]
    add     r8, r8, r9
    cmp     lr, r4
    addhs   r8, r8, #1
    and     \n, r8, r12
    .endm
    .size   _ZN5Gpu3D10addPolygonEv, . - _ZN5Gpu3D10addPolygonEv
    fn      _ZN5Gpu3D15processVerticesEv
    ldr     r1, =geom_arm_data
    ldrb    r2, [r0, #oGF]
    ldr     r3, [r1, #dON]
    tst     r2, #1                      @ (GF_SKIP)
    bne     geom_c_processVertices
    cmp     r3, #1
    bne     geom_c_processVertices
    addo    r12, r0, oVIN
    ldrh    r2, [r12, #oVCI - oVIN]
    .if V35
    ldr     r3, [r1, #dHIGH]
    cmp     r2, r3
    mvnhi   r3, #0
    strhi   r3, [r1, #dHIGH]
    .endif
    ldrh    r3, [r12, #oPC - oVIN]
    cmp     r3, r2
    blo     .Lv_work
    strh    r2, [r12, #oPC - oVIN]
    addo    r1, r0, oVPN
    ldmia   r1, {r2, r3}
    addo    r1, r0, oVP
    stmia   r1, {r2, r3}
    bx      lr
.Lv_work:
    stmdb   sp!, {r4-r11, lr}
    sub     sp, sp, #36
    mov     r4, r2
    mov     r5, r3
    ldr     r6, [r12]
    strh    r4, [r12, #oPC - oVIN]
    str     r0, [sp, #28]
    add     r1, r4, r4, lsl #1
    add     r1, r6, r1, lsl #3          @ the end
    str     r1, [sp]
    addo    r2, r0, oVP
    ldr     r3, =_ZN8Settings9highRes3DE
    ldmia   r2, {r7, r8}                @ vp[0]|vp[1]<<16, vp[2]|vp[3]<<16
    ldr     r3, [r3]
    ldr     r11, =0x00C00100            @ vp[2] == 256, vp[3] == 192
    add     r5, r5, r5, lsl #1
    add     r0, r6, r5, lsl #3
    ldr     r10, =_ZN8ExactDiv10recipTableE
    orrs    r9, r3, r7                  @ highRes3D == 0 && vp[0] == 0 && vp[1] == 0
    cmpeq   r8, r11
    bne     geom_proc_gen
.Lv_fast: @ standard {0, 0, 256, 192} low-res viewport: zero muls for X/Y, zero viewport stack loads
    ldmia   r0, {r1, r2, r3, r4}
    cmp     r4, #0x40000000
    bhs     .Lv_fslow
    cmp     r4, #0
    beq     .Lv_fnext
    add     r1, r1, r4
    sub     r2, r4, r2
    movs    r11, r3
    rsbmi   r3, r3, #0
    cmp     r3, r4
    mov     r4, r4, lsl #1
    cmpls   r1, r4
    cmpls   r2, r4
    bhi     .Lv_fslow
    clz     r6, r4
    mov     r7, r4, lsl r6
    mov     r8, r7, lsl #1
    mov     r8, r8, lsr #24
    ldr     r5, [r10, r8, lsl #2]
    mov     r9, r3, lsl r6
    umull   r12, r8, r7, r5
    rsb     r7, r4, #0
    mvn     r8, r8                      @ (2^31 - 1 - the product's high word) twice
    mov     r8, r8, lsl #1
    umull   r12, lr, r5, r8
    mov     r3, r3, lsl #15
    add     r5, r5, lr
    umull   r12, r8, r5, r9
    mov     r8, r8, lsr #16
    mla     r9, r7, r8, r3
    cmp     r9, r4
    addhs   r8, r8, #1
    cmp     r11, #0
    rsblt   r8, r8, #0
    add     r8, r8, #0x4000
    sub     r8, r8, #1
    mov     r3, r8, lsl #9
    @ X: w = 256, x = 0, xMask = 511 (0 <= qx <= 256 <= 511)
    mov     r12, r1, lsl r6
    umull   lr, r9, r5, r12
    mov     r12, r1, lsl #8
    mov     r9, r9, lsr #23
    mla     lr, r7, r9, r12
    cmp     lr, r4
    addhs   r9, r9, #1
    mov     r1, r9
    @ Y: h = 192, y = 0, yMask = 255 (0 <= qy <= 192 <= 255)
    mov     r12, r2, lsl r6
    umull   lr, r9, r5, r12
    add     r12, r2, r2, lsl #1
    mov     r9, r9, lsr #15
    mov     r12, r12, lsl #6
    add     r9, r9, r9, lsl #1
    mov     r9, r9, lsr #10
    mla     lr, r7, r9, r12
    cmp     lr, r4
    addhs   r9, r9, #1
    mov     r2, r9
    stmia   r0, {r1, r2, r3}
.Lv_fnext:
    ldr     r1, [sp]
    add     r0, r0, #24
    cmp     r0, r1
    blo     .Lv_fast
.Lv_end:
    ldr     r0, [sp, #28]
    addo    r1, r0, oVPN
    ldmia   r1, {r2, r3}
    addo    r1, r0, oVP
    stmia   r1, {r2, r3}
    add     sp, sp, #36
    ldmia   sp!, {r4-r11, pc}
.Lv_fslow:
    str     r0, [sp, #32]
    mov     r1, r0
    ldr     r0, [sp, #28]
    bl      _ZN5Gpu3D14geomVertexSlowEP6Vertex
    ldr     r0, [sp, #32]
    ldr     r10, =_ZN8ExactDiv10recipTableE
    b       .Lv_fnext
    .ltorg
    .size   _ZN5Gpu3D15processVerticesEv, . - _ZN5Gpu3D15processVerticesEv

    @ Non-default viewport or highRes3D != 0 fallback (kept in .palext out of SRAM hot stretch)
    .section .palext,"ax",%%progbits
    .align  5
geom_proc_gen:
    ldrh    r7, [r2]
    ldrh    r8, [r2, #2]
    ldrh    r9, [r2, #4]
    ldrh    r10, [r2, #6]
    cmp     r3, #0
    movne   r3, #1
    mov     r7, r7, lsl r3
    mov     r8, r8, lsl r3
    mov     r9, r9, lsl r3
    mov     r10, r10, lsl r3
    ldr     r1, =0xFFFF
    mov     r11, #0x200
    mov     r12, #0x100
    and     r7, r7, r1
    and     r8, r8, r1
    and     r9, r9, r1
    and     r10, r10, r1
    rsb     r11, r1, r11, lsl r3        @ (0x200 << shift) - 0xFFFF, and 0xFFFE more: - 1
    rsb     r12, r1, r12, lsl r3
    sub     r1, r1, #1
    add     r11, r11, r1
    add     r12, r12, r1
    add     r3, sp, #4
    stmia   r3, {r7-r12}                @ [sp, 4] x y w h xMask yMask
    ldr     r10, =_ZN8ExactDiv10recipTableE
.Lv_loop:
    ldmia   r0, {r1, r2, r3, r4}
    cmp     r4, #0x40000000
    bhs     .Lv_slow
    cmp     r4, #0
    beq     .Lv_next
    add     r1, r1, r4
    sub     r2, r4, r2
    movs    r11, r3
    rsbmi   r3, r3, #0
    cmp     r3, r4
    mov     r4, r4, lsl #1
    cmpls   r1, r4
    cmpls   r2, r4
    bhi     .Lv_slow
    clz     r6, r4
    mov     r7, r4, lsl r6
    mov     r8, r7, lsl #1
    mov     r8, r8, lsr #24
    ldr     r5, [r10, r8, lsl #2]
    mov     r9, r3, lsl r6
    umull   r12, r8, r7, r5
    rsb     r7, r4, #0
    mvn     r8, r8                      @ (2^31 - 1 - the product's high word) twice
    mov     r8, r8, lsl #1
    umull   r12, lr, r5, r8
    mov     r3, r3, lsl #15
    add     r5, r5, lr
    umull   r12, r8, r5, r9
    mov     r8, r8, lsr #16
    mla     r9, r7, r8, r3
    cmp     r9, r4
    addhs   r8, r8, #1
    cmp     r11, #0
    rsblt   r8, r8, #0
    add     r8, r8, #0x4000
    sub     r8, r8, #1
    mov     r3, r8, lsl #9
    screen  r1, 12, 4, 20
    screen  r2, 16, 8, 24
    stmia   r0, {r1, r2, r3}
.Lv_next:
    ldr     r1, [sp]
    add     r0, r0, #24
    cmp     r0, r1
    blo     .Lv_loop
    ldr     r0, [sp, #28]
    addo    r1, r0, oVPN
    ldmia   r1, {r2, r3}
    addo    r1, r0, oVP
    stmia   r1, {r2, r3}
    add     sp, sp, #36
    ldmia   sp!, {r4-r11, pc}
.Lv_slow:
    str     r0, [sp, #32]
    mov     r1, r0
    ldr     r0, [sp, #28]
    bl      _ZN5Gpu3D14geomVertexSlowEP6Vertex
    ldr     r0, [sp, #32]
    ldr     r10, =_ZN8ExactDiv10recipTableE
    b       .Lv_next
    .ltorg

    @ ================ Gpu3D::directFast(p, end, elim, live). r10 = p, r9 = the commands left of the packed word, r8 = q:
    @ where p would be with no entry left before elim (p + 4 * left: a parameter word leaves it, a command word and an
    @ entry without a word move it). A command word is run without looking at the limits when 8 words more are inside
    @ both (its four commands of up to two); near them (TAIL) one command at a time, the rest of its word in [sp].
    @ [sp] that rest (0 before the tail), [sp, 4] end, [sp, 8] elim, [sp, 48] &live
    .macro  NEXT_D
    and     r0, r9, #0xFF
    mov     r9, r9, lsr #8
    ldr     pc, [r7, r0, lsl #2]
    .endm
    .macro  VTX_D cmd
.Ld_\cmd:
    .if \cmd == 0x23
    ldmia   r10!, {r1, r3}
    ldr     r0, [r11, #oSC]
    sub     r0, r0, #1
    str     r0, [r11, #oSC]
.Ld_vtx16:
    .else
    ldr     r1, [r10], #4
    .endif
    XYZ     \cmd, .Ld_vbig
    .endm
    .macro  FLUSH                       @ (r9 = the packed state)
    ldr     r3, [sp, #8]
    sub     r2, r8, r10
    ldr     r1, [r11, #oFC]
    sub     r3, r3, r2, asr #2
    ldr     r2, [r11, #oSC]
    str     r3, [r11, #oFC]
    sub     r1, r3, r1
    add     r2, r2, r1
    str     r2, [r11, #oSC]
    str     r9, [r11, #oGX]
    .endm

    fn      _ZN5Gpu3D10directFastEPKjS1_jRb
    stmdb   sp!, {r1-r11, lr}
    ldr     r7, .Ld_table
    ldrb    r4, [r0, #oGXN]
    ldrb    r5, [r0, #oSKIM]
    ldrb    r12, [r0, #oGF]
    ldr     r6, [r7, #-(P_D - dON)]
    ldr     lr, [r0, #oFC]
    orr     r5, r5, r12
    cmp     r6, #1
    cmpeq   r5, #0                      @ on, no skim, and geomFlags == 0
    bne     .Ld_none
    ldr     r9, [r0, #oGX]
    sub     r3, r3, lr
    add     r8, r1, r3, lsl #2
    cmp     r4, #0
    bne     .Ld_begun
    mov     r11, r0
    mov     r10, r1
    mov     r0, #0
    str     r0, [sp]
.Ld_recheck: @ is a whole word's worth still inside the limits?
    ldr     r2, [sp, #4]
    add     r3, r10, #32
    cmp     r3, r2
    cmpls   r3, r8
    bhi     1f
    NEXT_D
1:
    ldr     r3, [sp]
    orr     r9, r9, r3
    str     r9, [sp]
    b       .Ld_tail
.Ld_begun: @ a command partly in the ring: a VTX_16 (its first word there) is made whole here
    and     r5, r9, #0xFF
    add     r3, r1, #36
    cmp     r5, #0x23
    cmpeq   r4, #1
    bne     .Ld_none
    cmp     r3, r2
    cmpls   r3, r8
    bhi     .Ld_none
    ldr     r5, [r0, #oFHEAD]
    ldr     r6, [r0, #oFCAP]
    add     r5, r5, lr
    ldr     r4, [r0, #oFBUF]
    sub     r5, r5, #1
    sub     r6, r6, #1
    and     r5, r5, r6
    add     r4, r4, r5, lsl #3
    mov     r10, r1
    mov     r11, r0
    ldr     r1, [r4, #4]
    ldr     r3, [r10], #4
    mov     r0, #0
    str     r0, [sp]
    strb    r0, [r11, #oGXN]
    mov     r9, r9, lsr #8
    b       .Ld_vtx16
.Ld_none:
    ldmia   sp!, {r1-r11, lr}
    b       geom_c_directFast

.Ld_0x00: @ the word is done (or a mid-word NOP byte)
    cmp     r9, #0
    subne   r8, r8, #4
    bne     1f
    ldr     r2, [sp, #4]
    add     r3, r10, #36
    cmp     r3, r2
    cmpls   r3, r8
    bhi     .Ld_tail
    ldr     r9, [r10], #4
    add     r8, r8, #4
1:
    NEXT_D

.Ld_0x20:
    ldr     r1, [r10], #4
    COLOR   NEXT_D
.Ld_0x21:
    ldr     r1, [r10], #4
    NORMAL  P_D, .Ld_nslow, NEXT_D
.Ld_nslow:
    cmp     r0, #0
    bne     1f
    cmp     r6, #2
    ldrne   r3, [r11, #oEMI]
    strne   r3, [r11, #oCOLOR]
    bne     2f
1:
    mov     r0, r11
    bl      _ZN5Gpu3D14geomNormalSlowEj
2:
    NEXT_D
.Ld_0x22:
    ldr     r1, [r10], #4
    TEXCOORD NEXT_D
    VTX_D   0x24
    b       .Ld_vertex
    VTX_D   0x25
    b       .Ld_vertex
    VTX_D   0x26
    b       .Ld_vertex
    VTX_D   0x27
    b       .Ld_vertex
    VTX_D   0x28
    b       .Ld_vertex
    VTX_D   0x23
.Ld_vertex:
    VERTEX  P_D, .Ld_stop, NEXT_D, 0
    .ltorg
.Ld_vbig:
    mov     r0, r11
    bl      geom_c_addVertex
    ldrb    r0, [r11, #oSKIM]
    cmp     r0, #0
    bne     .Ld_stop
    NEXT_D
.Ld_0x29:
    ldr     r1, [r10], #4
    str     r1, [r11, #oPA]
    NEXT_D
.Ld_0x2B:
    ldr     r1, [r10], #4
    mov     r1, r1, lsl #19
    mov     r1, r1, lsr #19
    str     r1, [r11, #oPAL]
    NEXT_D
.Ld_0x10:
    ldr     r1, [r10], #4
    and     r1, r1, #3
    strb    r1, [r11, #oMM]
    NEXT_D
.Ld_0x11:
    .if ARMRUN
    ldr     r2, [sp]
    orrs    r2, r2, r9
    beq     1f
    and     r1, r2, #0xFF
    ldr     r3, =_ZN5Gpu3D11paramCountsE
    ldrb    r3, [r3, r1]
    cmp     r3, #0
    beq     .Ld_c
    .endif
    sub     r8, r8, #4
    mov     r0, r11
    mov     r1, #0x11
    mov     r2, #0
    bl      _ZN5Gpu3D10directSlowEjj
    NEXT_D
    .if ARMRUN
1:
    sub     r8, r8, #4
    mov     r0, r11
    mov     r1, #0x11
    mov     r2, #0
    bl      _ZN5Gpu3D10directSlowEjj
    b       .Ld_out
    .endif
.Ld_0x13:
    ldr     r1, [r10], #4
    mov     r0, r11
    bl      _ZN5Gpu3D11mtxStoreCmdEj
    NEXT_D
.Ld_0x14:
    ldr     r1, [r10], #4
    mov     r0, r11
    bl      _ZN5Gpu3D13mtxRestoreCmdEj
    NEXT_D
.Ld_0x15:
    sub     r8, r8, #4
    mov     r0, r11
    bl      _ZN5Gpu3D14mtxIdentityCmdEv
    NEXT_D
.Ld_0x40:
    ldr     r1, [r10], #4
    mov     r0, r11
    bl      _ZN5Gpu3D12beginVtxsCmdEj
    NEXT_D
.Ld_0x41:
    sub     r8, r8, #4
    NEXT_D
.Ld_slow1: @ the other commands of one word: directSlow says when the engine halts
    ldr     r2, [r10], #4
    mov     r1, r0
    mov     r0, r11
    bl      _ZN5Gpu3D10directSlowEjj
    cmp     r0, #0
    bne     .Ld_stop
    NEXT_D
.Ld_m3:
    mov     r6, #3
    b       .Ld_matrix
.Ld_m9:
    mov     r6, #9
    b       .Ld_matrix
.Ld_m12:
    mov     r6, #12
    b       .Ld_matrix
.Ld_m16:
    mov     r6, #16
.Ld_matrix: @ a matrix command of r6 words, all here and before the limit
    ldr     r2, [sp, #4]
    add     r12, r10, r6, lsl #2
    cmp     r12, r2
    cmpls   r12, r8
    bhi     .Ld_c
    ldr     r2, [r11, #oSC]
    mov     r3, r10
    mov     r10, r12
    sub     r2, r2, r6
    add     r2, r2, #1
    str     r2, [r11, #oSC]
    mov     r1, r0
    mov     r2, #0
    mov     r0, r11
    bl      _ZN5Gpu3D15execCommandSlowEjjPKj
    b       .Ld_recheck

.Ld_tail:
    ldr     r9, [sp]
    ldr     r2, [sp, #4]
    cmp     r9, #0
    bne     2f
    cmp     r10, r2
    cmplo   r10, r8
    bhs     .Ld_out
    ldr     r9, [r10], #4
    add     r8, r8, #4
    .if ARMRUN  @ (directFast: four one-word commands with their words here are taken whole)
    sub     r3, r8, r10
    cmp     r3, #16
    bhs     1f
    add     r12, r10, #16
    cmp     r12, r2
    bhi     1f
    ldr     r1, =0xF8F8F8F8
    ldr     r4, =0x20202020
    and     r1, r1, r9
    cmp     r1, r4
    bne     1f
    ldr     r4, =0x23232323
    ldr     r5, =0x01010101
    eor     r1, r9, r4
    sub     r4, r1, r5
    bic     r4, r4, r1
    tst     r4, r5, lsl #7
    bne     1f
    ldr     r1, [sp, #8]
    rsb     r3, r3, #16
    add     r1, r1, r3, asr #2
    str     r1, [sp, #8]
    mov     r8, r12
    .endif
1:
    cmp     r9, #0
    streq   r9, [sp]
    beq     .Ld_tail
2:
    cmp     r2, r8
    movhi   r2, r8
    and     r0, r9, #0xFF
    cmp     r0, #0x41
    beq     3f
    cmp     r0, #0
    beq     .Ld_tailc
    cmp     r10, r2
    bhs     .Ld_nowords
    cmp     r0, #0x23
    bne     3f
    add     r1, r10, #8
    cmp     r1, r2
    bhi     .Ld_partial
3:
    mov     r3, r9, lsr #8
    mov     r9, #0
    str     r3, [sp]
    ldr     pc, [r7, r0, lsl #2]

.Ld_nowords: @ no word for this command: the pass ends before it, if it takes any
    ldr     r3, =_ZN5Gpu3D11paramCountsE
    ldrb    r3, [r3, r0]
    cmp     r3, #0
    bne     .Ld_out
    b       .Ld_tailc
.Ld_partial: @ the first word of a VTX_16 and no more: into the ring (directFast's partial)
    ldr     r3, [sp, #8]
    sub     r2, r8, r10
    sub     r3, r3, r2, asr #2          @ the count
    ldr     r5, [r11, #oFHEAD]
    ldr     r6, [r11, #oFCAP]
    add     r5, r5, r3
    ldr     r4, [r11, #oFBUF]
    sub     r6, r6, #1
    and     r5, r5, r6
    ldr     r1, [r10], #4
    add     r4, r4, r5, lsl #3
    strb    r0, [r4]
    str     r1, [r4, #4]
    ldr     r1, [r11, #oFC]
    ldr     r2, [r11, #oSC]
    sub     r1, r3, r1
    add     r2, r2, r1
    str     r2, [r11, #oSC]
    str     r9, [r11, #oGX]
    strh    r3, [r11, #oDONE]
    add     r3, r3, #1
    str     r3, [r11, #oFC]
    mov     r1, #1
    strb    r1, [r11, #oGXN]
    mov     r0, r10
    add     sp, sp, #12
    ldmia   sp!, {r4-r11, pc}
.Ld_c: @ a command for the C++ loop, from its first word: r0 = the command, r9 (and [sp]) those after it
    ldr     r3, [sp]
    orr     r9, r9, r3
    orr     r9, r0, r9, lsl #8
.Ld_tailc:
    FLUSH
    str     r10, [sp]
    mov     r0, r11
    ldmia   sp!, {r1-r11, lr}
    b       geom_c_directFast
.Ld_stop: @ the engine halted or a skim opened: directPass goes on into the ring
    ldr     r3, [sp]
    orr     r9, r9, r3
    FLUSH
    strh    r3, [r11, #oDONE]
    ldr     r1, [sp, #48]
    mov     r12, #0
    ldmib   sp, {r2, r3}
    strb    r12, [r1]
    mov     r12, #1
    stmdb   sp!, {r1, r12}
    mov     r0, r11
    mov     r1, r10
    bl      _ZN5Gpu3D10directPassEPKjS1_jRbb
    add     sp, sp, #20
    ldmia   sp!, {r4-r11, pc}
.Ld_out:
    FLUSH
    strh    r3, [r11, #oDONE]
    mov     r0, r10
    add     sp, sp, #12
    ldmia   sp!, {r4-r11, pc}
.Ld_table: .word geom_arm_data + P_D
    .ltorg

    @ ================ geom_replay_hot(engine, cp, w, seg): a recording's commands from cp up to seg, for Gpu3D::replay:
    @ r0 = the first it leaves to the C++ loop (cp past its byte, w at its words), or END_VTXS with w one word back (it
    @ does nothing and the loop steps it over) at seg or when a skim opened. r9 = cp, r10 = w, r8 = seg
    .macro  NEXT_R
    cmp     r9, r8
    beq     .Lr_end
    ldrb    r0, [r9], #1
    sub     r1, r0, #0x10
    cmp     r1, #0x32
    ldrlo   pc, [r7, r1, lsl #2]
    b       .Lr_c
    .endm
    .macro  VTX_R cmd
.Lr_\cmd:
    .if \cmd == 0x23
    ldmia   r10!, {r1, r3}
    .else
    ldr     r1, [r10], #4
    .endif
    XYZ     \cmd, .Lr_vbig
    .endm
    .size   _ZN5Gpu3D10directFastEPKjS1_jRb, . - _ZN5Gpu3D10directFastEPKjS1_jRb

    fn      geom_replay_hot
    stmdb   sp!, {r3-r11, lr}
    ldr     r7, .Lr_table
    ldrb    r5, [r0, #oSKIM]
    ldrb    r12, [r0, #oGF]
    mov     r9, r1
    ldr     r6, [r7, #-(P_R - dON)]
    mov     r10, r2
    mov     r8, r3
    orr     r5, r5, r12
    cmp     r6, #1
    cmpeq   r5, #0
    mov     r11, r0
    ldrb    r0, [r9], #1
    bne     .Lr_c
    sub     r1, r0, #0x10
    cmp     r1, #0x32
    ldrlo   pc, [r7, r1, lsl #2]
.Lr_c:
    mov     r1, r9
    mov     r2, r10
    ldmia   sp!, {r3-r11, pc}
.Lr_end:
    sub     r10, r10, #4
    mov     r0, #0x41
    b       .Lr_c
.Lr_0x20:
    ldr     r1, [r10], #4
    COLOR   NEXT_R
.Lr_0x21:
    ldr     r1, [r10], #4
    NORMAL  P_R, .Lr_nslow, NEXT_R
.Lr_nslow:
    cmp     r0, #0
    bne     1f
    cmp     r6, #2
    ldrne   r3, [r11, #oEMI]
    strne   r3, [r11, #oCOLOR]
    bne     .Lr_next
1:
    mov     r0, r11
    bl      _ZN5Gpu3D14geomNormalSlowEj
    b       .Lr_next
.Lr_0x22:
    ldr     r1, [r10], #4
    TEXCOORD NEXT_R
    VTX_R   0x24
    b       .Lr_vertex
    VTX_R   0x25
    b       .Lr_vertex
    VTX_R   0x26
    b       .Lr_vertex
    VTX_R   0x27
    b       .Lr_vertex
    VTX_R   0x28
    b       .Lr_vertex
    VTX_R   0x23
.Lr_vertex:
    VERTEX  P_R, .Lr_end, NEXT_R, 0
.Lr_vbig:
    mov     r0, r11
    bl      geom_c_addVertex
    ldrb    r0, [r11, #oSKIM]
    cmp     r0, #0
    bne     .Lr_end
    b       .Lr_next
.Lr_0x29:
    ldr     r1, [r10], #4
    str     r1, [r11, #oPA]
    b       .Lr_next
.Lr_0x2B:
    ldr     r1, [r10], #4
    mov     r1, r1, lsl #19
    mov     r1, r1, lsr #19
    str     r1, [r11, #oPAL]
    b       .Lr_next
.Lr_0x10:
    ldr     r1, [r10], #4
    and     r1, r1, #3
    strb    r1, [r11, #oMM]
    b       .Lr_next
.Lr_0x11:
    add     r10, r10, #4
    mov     r0, r11
    bl      _ZN5Gpu3D10mtxPushCmdEv
    b       .Lr_next
.Lr_0x12:
    ldr     r1, [r10], #4
    mov     r0, r11
    bl      _ZN5Gpu3D9mtxPopCmdEj
    b       .Lr_next
.Lr_0x13:
    ldr     r1, [r10], #4
    mov     r0, r11
    bl      _ZN5Gpu3D11mtxStoreCmdEj
    b       .Lr_next
.Lr_0x14:
    ldr     r1, [r10], #4
    mov     r0, r11
    bl      _ZN5Gpu3D13mtxRestoreCmdEj
    b       .Lr_next
.Lr_0x15:
    add     r10, r10, #4
    mov     r0, r11
    bl      _ZN5Gpu3D14mtxIdentityCmdEv
    b       .Lr_next
.Lr_0x40:
    ldr     r1, [r10], #4
    mov     r0, r11
    bl      _ZN5Gpu3D12beginVtxsCmdEj
    b       .Lr_next
.Lr_0x41:
    add     r10, r10, #4
    b       .Lr_next
.Lr_m1:
    mov     r6, #1
    b       .Lr_slow
.Lr_m3:
    mov     r6, #3
    b       .Lr_slow
.Lr_m9:
    mov     r6, #9
    b       .Lr_slow
.Lr_m12:
    mov     r6, #12
    b       .Lr_slow
.Lr_m16:
    mov     r6, #16
.Lr_slow:
    mov     r3, r10
    ldr     r2, [r10]
    add     r10, r10, r6, lsl #2
    mov     r1, r0
    mov     r0, r11
    bl      _ZN5Gpu3D15execCommandSlowEjjPKj
.Lr_next:
    NEXT_R
.Lr_table: .word geom_arm_data + P_R
    .ltorg
    .size   geom_replay_hot, . - geom_replay_hot

    @ ================ Gpu3D::clipPolygon(unclipped, clipped, size): 6-plane Sutherland-Hodgman in ARMv5TE.
    @ When all input coordinates satisfy |c| < 0x3FFFFFFE (almost all polygons), no 32-bit overflow can occur across
    @ any plane, clip-plane identity always holds, and d1/d2 have opposite signs so interp = trunc((|d2|*a + |d1|*b)/(|d1|+|d2|))
    @ via a 2-step Newton 32-bit reciprocal (error 0..2, corrected exactly). Extreme inputs fall back to geom_c_clipPolygon.
    fn      _ZN5Gpu3D11clipPolygonEP6VertexS1_Ph
    ldr     r12, =nds_geomarm
    ldr     r12, [r12]
    cmp     r12, #1
    bne     geom_c_clipPolygon
    ldrb    r12, [r2]                   @ n = *size
    cmp     r12, #4
    bhi     geom_c_clipPolygon
    stmdb   sp!, {r4-r11, lr}
    sub     sp, sp, #420                @ [0] unclipped, [4] clipped, [8] size, [12] src, [16] dst, [20] spare, [24] allOr, [28] flags, [32] axisOff; [36..419] bufA (16 vtx)
    stmia   sp, {r0-r2}
    movs    r10, r12                    @ n = *size
    beq     .Lc_ret0
    mov     r11, r0                     @ scan pointer = unclipped
    mov     r8, #0                      @ allOr
    mov     r9, #0x3F                   @ allRej
    mov     r12, #0                     @ anyBig
    mov     lr, r10
.Lc_scan:
    ldmia   r11!, {r4, r5, r6, r7}      @ x, y, z, w
    add     r11, r11, #8
    eor     r0, r4, r4, asr #31
    eor     r1, r5, r5, asr #31
    eor     r2, r6, r6, asr #31
    eor     r3, r7, r7, asr #31
    orr     r0, r0, r1
    orr     r2, r2, r3
    orr     r0, r0, r2
    orr     r12, r12, r0
    mov     r1, #0                      @ oc
    mov     r2, #0                      @ rej
    adds    r3, r4, r7                  @ x + w
    orrmi   r1, r1, #1
    orrmi   r2, r2, #1
    subs    r3, r7, r4                  @ w - x
    orrmi   r1, r1, #2
    cmp     r3, #-12
    orrlt   r2, r2, #2
    adds    r3, r5, r7                  @ y + w
    orrmi   r1, r1, #4
    cmp     r3, #-12
    orrlt   r2, r2, #4
    subs    r3, r7, r5                  @ w - y
    orrmi   r1, r1, #8
    cmp     r3, #-12
    orrlt   r2, r2, #8
    adds    r3, r6, r7                  @ z + w
    orrmi   r1, r1, #16
    cmp     r3, #-12
    orrlt   r2, r2, #16
    subs    r3, r7, r6                  @ w - z
    orrmi   r1, r1, #32
    cmp     r3, #-12
    orrlt   r2, r2, #32
    orr     r8, r8, r1
    and     r9, r9, r2
    subs    lr, lr, #1
    bne     .Lc_scan
    ldr     r0, =0x3FFFFFFE
    cmp     r12, r0
    bhs     .Lc_fallback
    cmp     r8, #0
    beq     .Lc_accept
    cmp     r9, #0
    bne     .Lc_reject
    ldr     r1, [sp, #0]                @ src = unclipped
    ldr     r2, [sp, #4]                @ dst = clipped
    add     r3, sp, #36                 @ spare = bufA
    str     r1, [sp, #12]
    str     r2, [sp, #16]
    str     r3, [sp, #20]
    str     r8, [sp, #24]               @ allOr
    mov     r0, #0
    str     r0, [sp, #28]               @ bit 0 = ran, bit 1 = clip
    mov     r5, #0                      @ plane = 0..5
.Lc_plane:
    ldr     r0, [sp, #28]
    tst     r0, #1                      @ ran?
    bne     .Lc_check_all
    ldr     r1, [sp, #24]               @ allOr
    mov     r2, #1
    tst     r1, r2, lsl r5
    beq     .Lc_next_plane
    b       .Lc_do_plane
.Lc_check_all:
    ldr     r4, [sp, #12]               @ src
    mov     r6, r5, lsr #1
    mov     r6, r6, lsl #2              @ axis byte offset (0, 4, 8)
    tst     r5, #1
    mov     r7, r10                     @ count
    bne     2f
1:
    ldr     r1, [r4, r6]
    ldr     r2, [r4, #12]
    add     r4, r4, #24
    cmn     r1, r2                      @ coord + w >= 0?
    blt     .Lc_do_plane
    subs    r7, r7, #1
    bne     1b
    b       .Lc_next_plane
2:
    ldr     r1, [r4, r6]
    ldr     r2, [r4, #12]
    add     r4, r4, #24
    cmp     r2, r1                      @ w - coord >= 0?
    blt     .Lc_do_plane
    subs    r7, r7, #1
    bne     2b
    b       .Lc_next_plane
.Lc_do_plane:
    @ r5 = plane, r10 = n (oldSize)
    ldr     r6, [sp, #12]               @ cur = src
    ldr     r8, [sp, #16]               @ outDst = dst
    sub     r0, r10, #1
    add     r0, r0, r0, lsl #1
    add     r7, r6, r0, lsl #3          @ prev = src + (n - 1) * 24
    mov     r0, r5, lsr #1
    mov     r0, r0, lsl #2              @ axis offset
    str     r0, [sp, #32]
    ldr     r1, [r7, r0]
    ldr     r2, [r7, #12]
    tst     r5, #1
    addeq   r9, r2, r1                  @ prevD = w + coord
    subne   r9, r2, r1                  @ prevD = w - coord
    mov     r11, #0                     @ newN = 0
    mov     r4, r10                     @ loop counter
.Lc_vloop:
    ldr     r0, [sp, #32]
    ldr     r1, [r6, r0]
    ldr     r2, [r6, #12]
    tst     r5, #1
    addeq   r3, r2, r1                  @ curD
    subne   r3, r2, r1
    cmp     r3, #0
    blt     .Lc_cur_out
    @ curIn: if prevD < 0, emit intersection
    cmp     r9, #0
    bge     .Lc_copy_cur
    stmdb   sp!, {r3-r11}
    mov     r0, r8                      @ dst
    mov     r1, r6                      @ vtx1 = cur
    mov     r2, r7                      @ vtx2 = prev
    @ r3 = d1 (curD), r4 = d2 (prevD), r5 = plane
    mov     r4, r9
    bl      geom_clip_edge
    ldmia   sp!, {r3-r11}
    ldr     r0, [sp, #28]
    add     r8, r8, #24
    add     r11, r11, #1
    orr     r0, r0, #2                  @ clip = true
    str     r0, [sp, #28]
.Lc_copy_cur:
    ldmia   r6, {r0, r1, r2, r12, lr}
    stmia   r8!, {r0, r1, r2, r12, lr}
    ldr     r0, [r6, #20]
    str     r0, [r8], #4
    add     r11, r11, #1
    b       .Lc_vnext
.Lc_cur_out:
    @ !curIn: if prevD >= 0, emit intersection
    cmp     r9, #0
    blt     .Lc_vnext
    stmdb   sp!, {r3-r11}
    mov     r0, r8
    mov     r1, r6
    mov     r2, r7
    mov     r4, r9
    bl      geom_clip_edge
    ldmia   sp!, {r3-r11}
    ldr     r0, [sp, #28]
    add     r8, r8, #24
    add     r11, r11, #1
    orr     r0, r0, #2                  @ clip = true
    str     r0, [sp, #28]
.Lc_vnext:
    mov     r7, r6                      @ prev = cur
    mov     r9, r3                      @ prevD = curD
    add     r6, r6, #24                 @ cur++
    subs    r4, r4, #1
    bne     .Lc_vloop
    mov     r10, r11                    @ n = newN
    cmp     r10, #0
    beq     .Lc_empty
    ldr     r0, [sp, #16]               @ old dst -> new src & spare
    ldr     r1, [sp, #20]               @ old spare -> new dst
    str     r0, [sp, #12]
    str     r1, [sp, #16]
    str     r0, [sp, #20]
    ldr     r0, [sp, #28]
    orr     r0, r0, #1                  @ ran = true
    str     r0, [sp, #28]
.Lc_next_plane:
    add     r5, r5, #1
    cmp     r5, #6
    blo     .Lc_plane
    ldr     r1, [sp, #12]               @ src
    ldr     r2, [sp, #4]                @ clipped
    cmp     r1, r2
    beq     .Lc_done
    mov     r3, r10
1:
    ldmia   r1!, {r4-r9}
    stmia   r2!, {r4-r9}
    subs    r3, r3, #1
    bne     1b
.Lc_done:
    ldr     r3, [sp, #8]
    ldr     r0, [sp, #28]
    strb    r10, [r3]
    mov     r0, r0, lsr #1              @ return clip (bit 1)
    and     r0, r0, #1
    add     sp, sp, #420
    ldmia   sp!, {r4-r11, pc}
.Lc_empty:
    ldr     r3, [sp, #8]
    ldr     r0, [sp, #28]
    strb    r10, [r3]                   @ *size = 0
    mov     r0, r0, lsr #1
    and     r0, r0, #1
    add     sp, sp, #420
    ldmia   sp!, {r4-r11, pc}
.Lc_accept:
    ldr     r1, [sp, #0]                @ unclipped
    ldr     r2, [sp, #4]                @ clipped
    mov     r3, r10
1:
    ldmia   r1!, {r4-r9}
    stmia   r2!, {r4-r9}
    subs    r3, r3, #1
    bne     1b
.Lc_ret0:
    mov     r0, #0
    add     sp, sp, #420
    ldmia   sp!, {r4-r11, pc}
.Lc_reject:
    ldr     r3, [sp, #8]
    mov     r0, #0
    strb    r0, [r3]
    add     sp, sp, #420
    ldmia   sp!, {r4-r11, pc}
.Lc_fallback:
    ldmia   sp, {r0-r2}
    add     sp, sp, #420
    ldmia   sp!, {r4-r11, lr}
    b       geom_c_clipPolygon

    @ ---- geom_clip_edge(r0=dst, r1=vtx1, r2=vtx2, r3=d1, r4=d2, r5=plane)
    @ r4 = u1 = |d1|, r5 = u2 = |d2|, r6 = ud = u1+u2, r7 = m, r8 = s, r9 = 32-s, r10 = vtx1, r11 = vtx2
    .align  5
geom_clip_edge:
    stmdb   sp!, {r0, r5, lr}           @ [sp]=dst, [sp,4]=plane
    mov     r10, r1
    mov     r11, r2
    cmp     r3, #0
    rsblt   r3, r3, #0                  @ u1 = |d1|
    cmp     r4, #0
    rsblt   r4, r4, #0                  @ u2 = |d2|
    mov     r5, r4                      @ r5 = u2
    mov     r4, r3                      @ r4 = u1
    add     r6, r4, r5                  @ r6 = ud
    clz     r8, r6                      @ r8 = s
    mov     r1, r6, lsl r8              @ du = ud << s
    mov     r2, r1, lsl #1
    mov     r2, r2, lsr #24
    ldr     r3, =_ZN8ExactDiv10recipTableE
    ldr     r7, [r3, r2, lsl #2]        @ m0
    rsb     r9, r8, #32                 @ r9 = 32 - s (hides ldr r7!)
    umull   r2, r3, r1, r7              @ Newton step 1
    mvn     r3, r3
    mov     r3, r3, lsl #1
    umull   r2, r12, r7, r3
    add     r7, r7, r12
    umull   r2, r3, r1, r7              @ Newton step 2
    mvn     r3, r3
    mov     r3, r3, lsl #1
    umull   r2, r12, r7, r3
    add     r7, r7, r12
    @ w (offset 12)
    ldr     r0, [r10, #12]
    ldr     r1, [r11, #12]
    bl      geom_clip_lerp
    ldr     r2, [sp]                    @ dst
    ldr     r3, [sp, #4]                @ plane
    str     r0, [r2, #12]
    tst     r3, #1
    rsbeq   r0, r0, #0                  @ idVal = (plane & 1) ? w : -w
    mov     r1, r3, lsr #1              @ axis (0, 1, 2)
    str     r0, [r2, r1, lsl #2]        @ store exact clip-plane coordinate!
    cmp     r1, #0
    beq     1f
    ldr     r0, [r10]                   @ x
    ldr     r1, [r11]
    bl      geom_clip_lerp
    ldr     r2, [sp]
    str     r0, [r2]
1:
    ldr     r3, [sp, #4]
    mov     r1, r3, lsr #1
    cmp     r1, #1
    beq     2f
    ldr     r0, [r10, #4]               @ y
    ldr     r1, [r11, #4]
    bl      geom_clip_lerp
    ldr     r2, [sp]
    str     r0, [r2, #4]
2:
    ldr     r3, [sp, #4]
    mov     r1, r3, lsr #1
    cmp     r1, #2
    beq     3f
    ldr     r0, [r10, #8]               @ z
    ldr     r1, [r11, #8]
    bl      geom_clip_lerp
    ldr     r2, [sp]
    str     r0, [r2, #8]
3:
    ldrsh   r0, [r10, #16]              @ s
    ldrsh   r1, [r11, #16]
    bl      geom_clip_lerp
    ldr     r2, [sp]
    strh    r0, [r2, #16]
    ldrsh   r0, [r10, #18]              @ t
    ldrsh   r1, [r11, #18]
    bl      geom_clip_lerp
    ldr     r2, [sp]
    strh    r0, [r2, #18]
    @ color (offset 20)
    ldr     r0, [r10, #20]
    ldr     r1, [r11, #20]
    eor     r3, r0, r1
    movs    r3, r3, lsl #14
    streq   r0, [r2, #20]
    beq     4f
    and     r0, r0, #0x3F
    and     r1, r1, #0x3F
    bl      geom_clip_lerp              @ r
    ldr     r2, [sp]
    ldr     r3, [r10, #20]
    mov     r3, r3, lsr #18
    mov     r3, r3, lsl #18             @ vtx1->color & 0xFC0000
    orr     r3, r3, r0
    str     r3, [r2, #20]
    ldr     r0, [r10, #20]
    ldr     r1, [r11, #20]
    mov     r0, r0, lsr #6
    mov     r1, r1, lsr #6
    and     r0, r0, #0x3F
    and     r1, r1, #0x3F
    bl      geom_clip_lerp              @ g
    ldr     r2, [sp]
    ldr     r3, [r2, #20]
    orr     r3, r3, r0, lsl #6
    str     r3, [r2, #20]
    ldr     r0, [r10, #20]
    ldr     r1, [r11, #20]
    mov     r0, r0, lsr #12
    mov     r1, r1, lsr #12
    and     r0, r0, #0x3F
    and     r1, r1, #0x3F
    bl      geom_clip_lerp              @ b
    ldr     r2, [sp]
    ldr     r3, [r2, #20]
    orr     r3, r3, r0, lsl #12
    str     r3, [r2, #20]
4:
    add     sp, sp, #8
    ldr     pc, [sp], #4

    @ ---- leaf helper: r0 = trunc((r5*r0 + r4*r1) / r6) with r7=m, r8=s, r9=32-s (bit 31 scratch sign)
geom_clip_lerp:
    cmp     r0, r1
    bxeq    lr
    smull   r2, r3, r5, r0
    smlal   r2, r3, r4, r1
    cmp     r3, #0
    bpl     1f
    rsbs    r2, r2, #0
    rsc     r3, r3, #0
    orr     r9, r9, #0x80000000
1:
    mov     r0, r3, lsl r8
    orr     r0, r0, r2, lsr r9
    umull   r1, r12, r7, r0
    mov     r0, r12, lsl #1
    orr     r0, r0, r1, lsr #31
    umull   r1, r12, r6, r0
    subs    r2, r2, r1
    sbc     r3, r3, r12
2:
    cmp     r3, #0
    cmpeq   r2, r6
    blo     3f
    add     r0, r0, #1
    subs    r2, r2, r6
    sbc     r3, r3, #0
    b       2b
3:
    tst     r9, #0x80000000
    rsbne   r0, r0, #0
    bicne   r9, r9, #0x80000000
    bx      lr
    .ltorg
    .size   _ZN5Gpu3D11clipPolygonEP6VertexS1_Ph, . - _ZN5Gpu3D11clipPolygonEP6VertexS1_Ph

    @ ================ geom_replay_quads_arm(gpu, q, end): ARMv5TE inner loop of Gpu3D::replayQuads.
    @ Uses the axis-separated clip matrix (m[1]=m[2]=m[3]=m[4]=m[8]=0) and quad symmetry:
    @ 2-smull backface cull before Z transform / vertex writes, and direct inside-quad emit without calling addPolygon.
    .section .text._ZN5Gpu3D11replayQuadsEPNS_7DlChunkEPKhPKj,"ax",%%progbits
    .align  5
    .global geom_replay_quads_arm
    .type   geom_replay_quads_arm, %%function
geom_replay_quads_arm:
    cmp     r1, r2
    bxeq    lr
    stmdb   sp!, {r4-r11, lr}
    sub     sp, sp, #84
    mov     r11, r0
    mov     r10, r1
    str     r2, [sp, #0]                @ end
    addo    r3, r11, oCLIP
    ldr     r4, [r3, #0]                @ m[0]
    ldr     r5, [r3, #48]               @ m[12]
    ldr     r6, [r3, #28]               @ m[7]
    ldr     r7, [r3, #44]               @ m[11]
    ldr     r8, [r3, #60]               @ m[15]
    add     r0, sp, #4
    stmia   r0!, {r4-r8}                @ [4] m0, [8] m12, [12] m7, [16] m11, [20] m15
    ldr     r4, [r3, #20]               @ m[5]
    ldr     r5, [r3, #36]               @ m[9]
    ldr     r6, [r3, #52]               @ m[13]
    ldr     r7, [r3, #24]               @ m[6]
    ldr     r8, [r3, #40]               @ m[10]
    ldr     r9, [r3, #56]               @ m[14]
    stmia   r0, {r4-r9}                 @ [24] m5, [28] m9, [32] m13, [36] m6, [40] m10, [44] m14
.Lq_loop:
    ldr     r1, [r10, #12]              @ q->normal
    tst     r1, #0x80000000
    movne   r0, r11
    blne    _ZN5Gpu3D9normalCmdEj
    ldrsh   r2, [r10, #0]               @ q->x0
    ldrsh   r3, [r10, #2]               @ q->x1
    ldmib   sp, {r6, r7}                @ m[0], m[12]
    smull   r0, lr, r6, r2
    mov     r0, r0, lsr #12
    orr     r0, r0, lr, lsl #20
    add     r4, r7, r0                  @ r4 = x0
    smull   r0, lr, r6, r3
    mov     r0, r0, lsr #12
    orr     r0, r0, lr, lsl #20
    add     r5, r7, r0                  @ r5 = x1
    ldrsh   r2, [r10, #4]               @ q->y0
    ldrsh   r3, [r10, #6]               @ q->z0
    add     r0, sp, #12
    ldmia   r0!, {r6, r7, r8}           @ m[7], m[11], m[15]
    smull   r1, lr, r6, r2
    smlal   r1, lr, r7, r3
    mov     r1, r1, lsr #12
    orr     r1, r1, lr, lsl #20
    add     r8, r8, r1                  @ r8 = w0
    ldmia   r0, {r6, r7, r9}            @ m[5], m[9], m[13]
    smull   r1, lr, r6, r2
    smlal   r1, lr, r7, r3
    mov     r1, r1, lsr #12
    orr     r1, r1, lr, lsl #20
    add     r6, r9, r1                  @ r6 = y0
    ldrsh   r2, [r10, #8]               @ q->y1
    ldrsh   r3, [r10, #10]              @ q->z1
    add     r0, sp, #12
    ldmia   r0!, {r7, r9, r12}          @ m[7], m[11], m[15]
    smull   r1, lr, r7, r2
    smlal   r1, lr, r9, r3
    mov     r1, r1, lsr #12
    orr     r1, r1, lr, lsl #20
    add     r9, r12, r1                 @ r9 = w1
    ldmia   r0, {r7, r12}               @ m[5], m[9]
    smull   r1, lr, r7, r2
    smlal   r1, lr, r12, r3
    ldr     r7, [sp, #32]               @ m[13]
    mov     r1, r1, lsr #12
    orr     r1, r1, lr, lsl #20
    add     r7, r7, r1                  @ r7 = y1
    @ r4=x0, r5=x1, r6=y0, r7=y1, r8=w0, r9=w1
    ldr     r0, [sp, #0]
    add     r1, r10, #32
    cmp     r1, r0
    beq     .Lq_last
    orrs    r0, r8, r9
    bmi     .Lq_cull
    cmp     r8, r9
    movge   r0, r8                      @ hi
    movge   r1, r9                      @ lo
    movlt   r0, r9
    movlt   r1, r8
    rsb     r2, r0, #0                  @ -hi
    cmp     r4, r2
    cmplt   r5, r2
    blt     .Lq_next
    cmp     r4, r0
    cmpgt   r5, r0
    bgt     .Lq_next
    rsb     r2, r8, #0                  @ -w0
    rsb     r3, r9, #0                  @ -w1
    cmp     r6, r2
    cmplt   r7, r3
    blt     1f
    cmp     r6, r8
    cmpgt   r7, r9
    ble     .Lq_cull
1:
    rsb     r2, r1, #0                  @ -lo
    cmp     r4, r2
    cmpge   r5, r2
    blt     .Lq_cull
    cmp     r4, r1
    cmple   r5, r1
    ble     .Lq_next
.Lq_cull:
    add     r0, sp, #48
    stmia   r0, {r4-r9}                 @ [48] x0, x1, y0, y1, w0, w1
    sub     r0, r5, r4                  @ dx
    sub     r1, r7, r6                  @ dy
    sub     r2, r9, r8                  @ dw
    smull   r3, r12, r0, r2             @ dx * dw
    smull   r2, lr, r0, r1              @ dx * dy
    ldr     r0, [r10, #12]
    tst     r0, #0x40000000
    bne     1f
    rsbs    r3, r3, #0                  @ a==1: cy = -dx*dw, cz = +dx*dy
    rsc     r12, r12, #0
    b       2f
1:
    rsbs    r2, r2, #0                  @ a==3: cy = +dx*dw, cz = -dx*dy
    rsc     lr, lr, #0
2:
    eor     r0, r12, r3, asr #31
    eor     r1, lr, r2, asr #31
    orrs    r0, r0, r1
    beq     3f
    eor     r0, r12, r12, asr #31
    eor     r1, lr, lr, asr #31
    orr     r0, r0, r1
    clz     r0, r0
    rsb     r0, r0, #36
    bic     r0, r0, #3
    rsb     r1, r0, #32
    mov     r3, r3, lsr r0
    orr     r3, r3, r12, lsl r1
    mov     r2, r2, lsr r0
    orr     r2, r2, lr, lsl r1
3:
    smull   r0, r1, r3, r6              @ cy32 * y0
    smlal   r0, r1, r2, r8              @ + cz32 * w0
    orrs    r2, r0, r1
    movne   r2, #1
    movs    r12, r1, lsr #31            @ clockwise = (dot < 0)
    movne   r2, #2
    cmp     r2, #1
    ldreqb  r3, [r11, #oRF]
    ldrhib  r3, [r11, #oRB]
    movlo   r3, #1
    cmp     r3, #0
    beq     .Lq_next                    @ culled: skip Z, vertex writes, and addPolygon!
    str     r12, [sp, #80]              @ save clockwise
    @ Compute z0 (r4), z1 (r5)
    add     r0, sp, #36
    ldmia   r0, {r6, r7, r8}            @ m[6], m[10], m[14]
    ldrsh   r2, [r10, #4]               @ q->y0
    ldrsh   r3, [r10, #6]               @ q->z0
    smull   r1, lr, r6, r2
    smlal   r1, lr, r7, r3
    mov     r1, r1, lsr #12
    orr     r1, r1, lr, lsl #20
    add     r4, r8, r1                  @ r4 = z0
    ldrsh   r2, [r10, #8]               @ q->y1
    ldrsh   r3, [r10, #10]              @ q->z1
    smull   r1, lr, r6, r2
    smlal   r1, lr, r7, r3
    mov     r1, r1, lsr #12
    orr     r1, r1, lr, lsl #20
    add     r5, r8, r1                  @ r5 = z1
    str     r4, [sp, #72]               @ z0
    str     r5, [sp, #76]               @ z1
    @ Write 4 vertices to verticesIn[vertexCountIn]
    addo    r12, r11, oVIN
    ldr     r0, [r12]                   @ verticesIn
    ldrh    r1, [r12, #oVCI - oVIN]     @ vci0
    add     r2, r0, r1, lsl #4
    add     r2, r2, r1, lsl #3          @ v = &verticesIn[vci0]
    add     r3, r1, #4
    strh    r3, [r12, #oVCI - oVIN]
    .if V35
    ldr     r12, =geom_arm_data
    ldr     r0, [r12, #dHIGH]
    cmp     r3, r0
    bls     1f
    sub     r0, r3, r0
    cmp     r0, #4
    mvnhi   r3, #0
    str     r3, [r12, #dHIGH]
1:
    .endif
    ldr     r9, [r11, #oCOLOR]          @ color
    ldr     r3, [sp, #48]               @ x0
    ldr     r6, [sp, #56]               @ y0
    ldr     r7, [sp, #64]               @ w0
    ldr     r8, [r10, #16]              @ tex[0]
    stmia   r2, {r3, r6}                @ v[0].x, y
    str     r4, [r2, #8]                @ v[0].z = z0
    str     r7, [r2, #12]               @ v[0].w = w0
    str     r8, [r2, #16]               @ v[0].s, t
    str     r9, [r2, #20]               @ v[0].color
    ldr     r12, [r10, #12]
    tst     r12, #0x40000000
    bne     2f
    @ a = 1, b = 3: v[1]=(x1,y0,z0,w0), v[2]=(x1,y1,z1,w1), v[3]=(x0,y1,z1,w1)
    ldr     r3, [sp, #52]               @ x1
    ldr     r8, [r10, #20]              @ tex[1]
    add     r12, r2, #24
    stmia   r12!, {r3, r6}
    str     r4, [r12], #4
    stmia   r12!, {r7, r8, r9}
    ldr     r6, [sp, #60]               @ y1
    ldr     r7, [sp, #68]               @ w1
    ldr     r8, [r10, #24]              @ tex[2]
    stmia   r12!, {r3, r6}
    str     r5, [r12], #4
    stmia   r12!, {r7, r8, r9}
    ldr     r3, [sp, #48]               @ x0
    ldr     r8, [r10, #28]              @ tex[3]
    stmia   r12!, {r3, r6}
    str     r5, [r12], #4
    stmia   r12, {r7, r8, r9}
    b       3f
2:
    @ a = 3, b = 1: v[1]=(x0,y1,z1,w1), v[2]=(x1,y1,z1,w1), v[3]=(x1,y0,z0,w0)
    ldr     r12, [sp, #60]              @ y1
    ldr     lr, [sp, #68]               @ w1
    ldr     r8, [r10, #20]              @ tex[1]
    add     r2, r2, #24
    str     r3, [r2], #4                @ x0
    str     r12, [r2], #4               @ y1
    str     r5, [r2], #4                @ z1
    str     lr, [r2], #4                @ w1
    stmia   r2!, {r8, r9}
    ldr     r3, [sp, #52]               @ x1
    ldr     r8, [r10, #24]              @ tex[2]
    str     r3, [r2], #4                @ x1
    str     r12, [r2], #4               @ y1
    str     r5, [r2], #4                @ z1
    str     lr, [r2], #4                @ w1
    stmia   r2!, {r8, r9}
    ldr     r8, [r10, #28]              @ tex[3]
    stmia   r2!, {r3, r6}               @ x1, y0
    str     r4, [r2], #4                @ z0
    stmia   r2, {r7, r8, r9}            @ w0, tex[3], color
3:
    @ Check if all 4 vertices are inside: 0 <= w0, w1 < 0x40000000 and coords within [-w, w]
    add     r0, sp, #48
    ldmia   r0, {r2, r3, r6, r7, r8, r9} @ x0, x1, y0, y1, w0, w1; r4=z0, r5=z1
    tst     r8, #0xC0000000
    tsteq   r9, #0xC0000000
    bne     .Lq_poly
    cmp     r8, r9
    movge   r0, r9                      @ lo
    movge   r12, r8                     @ hi (maxW)
    movlt   r0, r8
    movlt   r12, r9
    add     r2, r2, r0
    add     r3, r3, r0
    cmp     r2, r0, lsl #1
    cmpls   r3, r0, lsl #1
    add     r6, r6, r8
    add     r4, r4, r8
    cmpls   r6, r8, lsl #1
    cmpls   r4, r8, lsl #1
    add     r7, r7, r9
    add     r5, r5, r9
    cmpls   r7, r9, lsl #1
    cmpls   r5, r9, lsl #1
    bhi     .Lq_poly
    @ All 4 inside: emit polygon directly without calling geom_poly!
    @ r1 = vci0, r12 = maxW, [sp,#80] = clockwise
    str     r12, [sp, #72]              @ save maxW
    ldr     r12, [sp, #80]              @ clockwise
    addo    r2, r11, oSP
    ldmia   r2!, {r3-r9, lr}            @ savedPolygon (8 words)
    mov     r7, r7, lsl #16
    mov     r7, r7, lsr #16
    orr     r7, r7, r1, lsl #16         @ vertices = vci0
    bic     r8, r8, #0xFF
    orr     r8, r8, #4                  @ size = 4
    bic     r9, r9, #0xFF
    orr     r9, r9, r12                 @ clockwise
    sub     r2, r2, #16
    stmia   r2, {r7, r8, r9}
    bic     r8, r8, #0xFF000000         @ crossed = 0 (polygonType == 1)
    and     r0, r6, #0xFF               @ textureFmt
    cmp     r0, #2
    movne   r4, r4, lsl #4
    moveq   r4, r4, lsl #3
    addo    r12, r11, oPIN
    ldr     r1, [r12]                   @ polygonsIn
    ldrh    r2, [r12, #oPCI - oPIN]     @ pci
    add     r0, r1, r2, lsl #5
    stmia   r0, {r3-r9, lr}
    @ wsNote with maxW ([sp, #72])
    ldr     r3, =wsSide
    ldr     r0, [sp, #72]
    ldmia   r3!, {r4, r5, r6, r7}
    cmp     r4, r1
    beq     4f
    cmp     r5, r1
    bne     .Lq_wsadd
    mov     r6, r7
    add     r3, r3, #2048
    mov     r4, #4
    b       5f
4:
    mov     r4, #0
5:
    cmp     r2, r6
    bhi     6f
    clz     r5, r0
    rsb     r5, r5, #32
    cmp     r0, #0x10000
    subhs   r5, r5, #13
    bichs   r5, r5, #3
    rsblo   r5, r5, #16
    biclo   r5, r5, #3
    rsblo   r5, r5, #0
    cmp     r0, #0
    moveq   r5, #0
    strb    r5, [r3, r2]
    ldr     r3, =wsSide + 8
    add     r5, r2, #1
    str     r5, [r3, r4]
6:
    add     r2, r2, #1
    strh    r2, [r12, #oPCI - oPIN]
    b       .Lq_next
.Lq_wsadd:
    mov     r0, r11
    bl      _ZN5Gpu3D5wsAddEv
    addo    r12, r11, oPIN
    ldrh    r2, [r12, #oPCI - oPIN]
    b       6b
.Lq_last:
    add     r0, sp, #48
    stmia   r0, {r4-r9}
    add     r0, sp, #36
    ldmia   r0, {r6, r7, r8}            @ m[6], m[10], m[14]
    ldrsh   r2, [r10, #4]
    ldrsh   r3, [r10, #6]
    smull   r1, lr, r6, r2
    smlal   r1, lr, r7, r3
    mov     r1, r1, lsr #12
    orr     r1, r1, lr, lsl #20
    add     r4, r8, r1                  @ z0
    ldrsh   r2, [r10, #8]
    ldrsh   r3, [r10, #10]
    smull   r1, lr, r6, r2
    smlal   r1, lr, r7, r3
    mov     r1, r1, lsr #12
    orr     r1, r1, lr, lsl #20
    add     r5, r8, r1                  @ z1
    addo    r12, r11, oVIN
    ldr     r0, [r12]
    ldrh    r1, [r12, #oVCI - oVIN]
    add     r2, r0, r1, lsl #4
    add     r2, r2, r1, lsl #3
    add     r3, r1, #4
    strh    r3, [r12, #oVCI - oVIN]
    .if V35
    ldr     r12, =geom_arm_data
    ldr     r0, [r12, #dHIGH]
    cmp     r3, r0
    bls     1f
    sub     r0, r3, r0
    cmp     r0, #4
    mvnhi   r3, #0
    str     r3, [r12, #dHIGH]
1:
    .endif
    ldr     r9, [r11, #oCOLOR]
    ldr     r3, [sp, #48]               @ x0
    ldr     r6, [sp, #56]               @ y0
    ldr     r7, [sp, #64]               @ w0
    ldr     r8, [r10, #16]              @ tex[0]
    stmia   r2, {r3, r6}
    str     r4, [r2, #8]
    str     r7, [r2, #12]
    str     r8, [r2, #16]
    str     r9, [r2, #20]
    ldr     r12, [r10, #12]
    tst     r12, #0x40000000
    bne     2f
    ldr     r3, [sp, #52]
    ldr     r8, [r10, #20]
    add     r12, r2, #24
    stmia   r12!, {r3, r6}
    str     r4, [r12], #4
    stmia   r12!, {r7, r8, r9}
    ldr     r6, [sp, #60]
    ldr     r7, [sp, #68]
    ldr     r8, [r10, #24]
    stmia   r12!, {r3, r6}
    str     r5, [r12], #4
    stmia   r12!, {r7, r8, r9}
    ldr     r3, [sp, #48]
    ldr     r8, [r10, #28]
    stmia   r12!, {r3, r6}
    str     r5, [r12], #4
    stmia   r12, {r7, r8, r9}
    b       .Lq_poly
2:
    ldr     r12, [sp, #60]
    ldr     lr, [sp, #68]
    ldr     r8, [r10, #20]
    add     r2, r2, #24
    str     r3, [r2], #4
    str     r12, [r2], #4
    str     r5, [r2], #4
    str     lr, [r2], #4
    stmia   r2!, {r8, r9}
    ldr     r3, [sp, #52]
    ldr     r8, [r10, #24]
    str     r3, [r2], #4
    str     r12, [r2], #4
    str     r5, [r2], #4
    str     lr, [r2], #4
    stmia   r2!, {r8, r9}
    ldr     r8, [r10, #28]
    stmia   r2!, {r3, r6}
    str     r4, [r2], #4
    stmia   r2, {r7, r8, r9}
.Lq_poly:
    bl      geom_poly
.Lq_next:
    add     r10, r10, #32
    ldr     r0, [sp, #0]
    cmp     r10, r0
    bne     .Lq_loop
    add     sp, sp, #84
    ldmia   sp!, {r4-r11, pc}
    .ltorg
    .size   geom_replay_quads_arm, . - geom_replay_quads_arm

    @ ================ Gpu3D::mtxTransCmd(params): ARMv5TE translation with identity/diagonal fast paths and unstalled 9/12-mul path.
    fn      _ZN5Gpu3D11mtxTransCmdEPKj
    ldr     r12, =nds_geomarm
    ldr     r12, [r12]
    cmp     r12, #1
    bne     geom_c_mtxTransCmd
    ldrb    r12, [r0, #oMM]
    cmp     r12, #3
    bxhi    lr
    stmdb   sp!, {r4-r11, lr}
    mov     r11, r0
    ldmia   r1, {r1, r2, r3}            @ tx, ty, tz
    cmp     r12, #2
    beq     .Lt_mode2
    cmp     r12, #1
    blo     1f
    beq     2f
    addo    r0, r11, oTEX
    bl      geom_trans_row_arm
    ldmia   sp!, {r4-r11, pc}
1:
    addo    r0, r11, oPROJ
    b       3f
2:
    addo    r0, r11, oCOORD
3:
    mov     r4, #1
    strb    r4, [r11, #oCD]
    bl      geom_trans_row_arm
    ldmia   sp!, {r4-r11, pc}
.Lt_mode2:
    mov     r4, #1
    strb    r4, [r11, #oCD]
    addo    r0, r11, oCOORD
    bl      geom_trans_row_arm
    addo    r0, r11, oDIR
    bl      geom_trans_row_arm
    ldmia   sp!, {r4-r11, pc}

    @ geom_trans_row_arm(r0=m, r1=tx, r2=ty, r3=tz): preserves r1, r2, r3, r11; clobbers r0, r4-r10, r12, lr
geom_trans_row_arm:
    str     lr, [sp, #-4]!
    ldmia   r0, {r4, r5, r6, r7}        @ m[0..3]
    add     r12, r0, #16
    ldmia   r12!, {r8, r9, r10, lr}     @ m[4..7]
    orr     r5, r5, r6
    orr     r5, r5, r7
    orr     r5, r5, r8
    orr     r5, r5, r10
    orrs    r5, r5, lr
    bne     .Lt_gen
    ldmia   r12!, {r5, r6, r10, lr}     @ m[8..11]
    orr     r5, r5, r6
    orrs    r5, r5, lr
    bne     .Lt_gen
    @ Diagonal upper 3x3: m[0]=r4, m[5]=r9, m[10]=r10; m[15] unchanged!
    ldmia   r12, {r5, r6, r7}           @ m[12..14]
    cmp     r4, #4096
    cmpeq   r9, #4096
    cmpeq   r10, #4096
    bne     .Lt_diag
    add     r5, r5, r1
    add     r6, r6, r2
    add     r7, r7, r3
    stmia   r12, {r5, r6, r7}
    ldr     pc, [sp], #4
.Lt_diag:
    smull   r8, lr, r4, r1
    mov     r8, r8, lsr #12
    orr     r8, r8, lr, lsl #20
    add     r5, r5, r8
    smull   r8, lr, r9, r2
    mov     r8, r8, lsr #12
    orr     r8, r8, lr, lsl #20
    add     r6, r6, r8
    smull   r8, lr, r10, r3
    mov     r8, r8, lsr #12
    orr     r8, r8, lr, lsl #20
    add     r7, r7, r8
    stmia   r12, {r5, r6, r7}
    ldr     pc, [sp], #4
.Lt_gen:
    @ General row-3 translation: col 0, 1, 2 always; col 3 only if m[3]|m[7]|m[11] != 0
    @ Column 0 (m[0]=r4, m[4]=r8)
    ldr     r5, [r0, #32]               @ m[8]
    ldr     r6, [r0, #48]               @ m[12]
    smull   r12, lr, r4, r1
    smlal   r12, lr, r8, r2
    smlal   r12, lr, r5, r3
    mov     r12, r12, lsr #12
    orr     r12, r12, lr, lsl #20
    add     r6, r6, r12
    str     r6, [r0, #48]
    @ Column 1 (m[5]=r9)
    ldr     r4, [r0, #4]                @ m[1]
    ldr     r5, [r0, #36]               @ m[9]
    ldr     r6, [r0, #52]               @ m[13]
    smull   r12, lr, r4, r1
    smlal   r12, lr, r9, r2
    smlal   r12, lr, r5, r3
    mov     r12, r12, lsr #12
    orr     r12, r12, lr, lsl #20
    add     r6, r6, r12
    str     r6, [r0, #52]
    @ Column 2
    ldr     r4, [r0, #8]                @ m[2]
    ldr     r8, [r0, #24]               @ m[6]
    ldr     r5, [r0, #40]               @ m[10]
    ldr     r6, [r0, #56]               @ m[14]
    smull   r12, lr, r4, r1
    smlal   r12, lr, r8, r2
    smlal   r12, lr, r5, r3
    mov     r12, r12, lsr #12
    orr     r12, r12, lr, lsl #20
    add     r6, r6, r12
    str     r6, [r0, #56]
    @ Column 3 (m[3]=r7): skip if m[3]|m[7]|m[11] == 0
    ldr     r8, [r0, #28]               @ m[7]
    ldr     r5, [r0, #44]               @ m[11]
    orr     r4, r7, r8
    orrs    r4, r4, r5
    ldreq   pc, [sp], #4
    ldr     r6, [r0, #60]               @ m[15]
    smull   r12, lr, r7, r1
    smlal   r12, lr, r8, r2
    smlal   r12, lr, r5, r3
    mov     r12, r12, lsr #12
    orr     r12, r12, lr, lsl #20
    add     r6, r6, r12
    str     r6, [r0, #60]
    ldr     pc, [sp], #4
    .ltorg
    .size   _ZN5Gpu3D11mtxTransCmdEPKj, . - _ZN5Gpu3D11mtxTransCmdEPKj

    @ ================ the data and the tables
    .section .data.geom_arm_data,"aw",%%progbits
    .align  5
    .global geom_arm_data
    .type   geom_arm_data, %%object
    .size   geom_arm_data, P_R + 200
geom_arm_data:
    .space  dHIGH
    .word   -1
    .global nds_geomarm
nds_geomarm:
    .word   1
    .space  P_D - dON - 4
    .macro  row first, h:vararg         @ handlers of consecutive commands
    .word   \h
    .endm
    .word   .Ld_0x00
    .rept 15
    .word .Ld_c
    .endr
    row 0x10, .Ld_0x10, .Ld_0x11, .Ld_slow1, .Ld_0x13, .Ld_0x14, .Ld_0x15, .Ld_m16, .Ld_m12
    row 0x18, .Ld_m16, .Ld_m12, .Ld_m9, .Ld_m3, .Ld_m3, .Ld_c, .Ld_c, .Ld_c
    row 0x20, .Ld_0x20, .Ld_0x21, .Ld_0x22, .Ld_0x23, .Ld_0x24, .Ld_0x25, .Ld_0x26, .Ld_0x27
    row 0x28, .Ld_0x28, .Ld_0x29, .Ld_slow1, .Ld_0x2B, .Ld_c, .Ld_c, .Ld_c, .Ld_c
    row 0x30, .Ld_slow1, .Ld_slow1, .Ld_slow1, .Ld_slow1, .Ld_c, .Ld_c, .Ld_c, .Ld_c
    .rept 8
    .word .Ld_c
    .endr
    row 0x40, .Ld_0x40, .Ld_0x41
    .rept 14
    .word .Ld_c
    .endr
    row 0x50, .Ld_slow1
    .rept 15
    .word .Ld_c
    .endr
    row 0x60, .Ld_slow1
    .rept 17
    .word .Ld_c
    .endr
    row 0x72, .Ld_slow1
    .rept 0x100 - 0x73
    .word .Ld_c
    .endr
    row 0x10, .Lr_0x10, .Lr_0x11, .Lr_0x12, .Lr_0x13, .Lr_0x14, .Lr_0x15, .Lr_m16, .Lr_m12
    row 0x18, .Lr_m16, .Lr_m12, .Lr_m9, .Lr_m3, .Lr_m3, .Lr_c, .Lr_c, .Lr_c
    row 0x20, .Lr_0x20, .Lr_0x21, .Lr_0x22, .Lr_0x23, .Lr_0x24, .Lr_0x25, .Lr_0x26, .Lr_0x27
    row 0x28, .Lr_0x28, .Lr_0x29, .Lr_m1, .Lr_0x2B, .Lr_c, .Lr_c, .Lr_c, .Lr_c
    row 0x30, .Lr_m1, .Lr_m1, .Lr_m1, .Lr_m1, .Lr_c, .Lr_c, .Lr_c, .Lr_c
    .rept 8
    .word .Lr_c
    .endr
    row 0x40, .Lr_0x40, .Lr_0x41
    .section .palext
)"
        :: O(triRem, triRem), O(polygonAttr, polygonAttr), O(pal, savedPolygon.paletteAddr), O(matrixMode, matrixMode),
           O(gxFifo, gxFifo), O(gxFifoCount, gxFifoCount), O(fifoCount, fifo.count), O(stretch, stretchCmds),
           O(gxDone, gxDone), O(fbuf, fifo.buf), O(fcap, fifo.cap), O(fhead, fifo.head), O(coord, coordinate),
           O(proj, projection), O(pin, polygonsIn), O(pci, polygonCountIn), O(sp, savedPolygon), O(cw, clockwise),
           O(rf, renderFront), O(rb, renderBack), D(clipOwner, clipOwner), D(high, v35High), D(on, on),
#ifdef GEOM_SKIP_C
           [armrun] "i"(0),
#else
           [armrun] "i"(1),
#endif
#ifdef V35_LIVE
           [v35] "i"(1),
#else
           [v35] "i"(0),
#endif
#ifdef GEOM_CHECK
           [check] "i"(1), [submitted] "i"(offsetof(GeomCheckStats, submitted)));
#else
           [check] "i"(0), [submitted] "i"(0));
#endif
}
#endif
