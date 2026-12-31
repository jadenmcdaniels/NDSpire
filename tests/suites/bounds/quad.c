/* A DS program (bounds.c makes a ROM of it; ARM9, no library) that draws one quad again and again: its matrix and
 * corners are the words behind the entry. The 3D picture is all the top engine shows. */
typedef unsigned int u32;
#define R32(a) (*(volatile u32 *) (a))
#define R16(a) (*(volatile unsigned short *) (a))
__asm__(".section .start, \"ax\"\n.global _start\n_start: b 1f\n"
        ".global cfg\ncfg: .space 29 * 4\n"   /* the matrix, x, y, z of four corners, SWAP_BUFFERS */
        "1: ldr sp, =0x02300000\n b game\n .ltorg\n .text\n");
extern const volatile u32 cfg[29];
__attribute__((noreturn, used)) void game(void)
{
    R16(0x04000304) = 0x820F;                          /* both engines and the 3D on, engine A on top */
    R32(0x04000000) = 0x00010108;                      /* BG0: the 3D picture */
    R16(0x04000008) = 0;
    R16(0x04000060) = 0;
    R32(0x04000350) = 0x001F7C00;                      /* cleared to blue */
    R16(0x04000354) = 0x7FFF;
    for (;;) {
        R32(0x04000580) = 0xBFFF0000u;                 /* the whole screen */
        R32(0x04000440) = 0;
        for (int i = 0; i < 16; i++) R32(0x04000458) = cfg[i];
        R32(0x04000440) = 2;
        R32(0x04000454) = 0;
        R32(0x040004A8) = 0;
        R32(0x040004A4) = 0x001F00C0;                  /* opaque, both faces */
        R32(0x04000500) = 1;
        for (int i = 0; i < 4; i++) {
            const volatile u32 *v = cfg + 16 + i * 3;
            R32(0x04000480) = 0x001F + i * 0x100;
            R32(0x0400048C) = (v[0] & 0xFFFF) | v[1] << 16;
            R32(0x0400048C) = v[2] & 0xFFFF;
        }
        R32(0x04000504) = 0;
        R32(0x04000540) = cfg[28];                     /* depth by Z or by W */
        while (R32(0x04000600) & 0x08000000) { }
        while (R16(0x04000006) == 192) { }
        while (R16(0x04000006) != 192) { }
    }
}
