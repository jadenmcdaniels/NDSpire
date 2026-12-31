/* A DS program that saves as games do (save_files.c makes a ROM of it): no library, ARM9 only. At its start it reads
 * 16 bytes at address 0 of the save chip and the chip's last 16; after some frames it writes what it read to 0x40, so
 * the save file tells what the game saw. How it talks to the chip is in the words behind the entry, which the suite sets
 * per ROM: the address bytes (1: 0.5 KB, 2: 8 to 64 KB and FRAM, 3: larger), the write command, and how it begins:
 * 1: with a read of one byte at address 0, as Nintendo's library does (New Super Mario Bros., Mario Kart DS ...),
 * 0: at once with the data (Castlevania), 2: with two bytes at 0x180 (Super Mario 64 DS). */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define SPICNT  (*(volatile u16 *) 0x040001A0)
#define SPIDATA (*(volatile u8 *) 0x040001A2)
#define VCOUNT  (*(volatile u16 *) 0x04000006)

__asm__(".section .start, \"ax\"\n.global _start\n_start: b 1f\n"
        ".global cfg\ncfg: .word 0x52564153, 2, 2, 1, 0x1FF0, 30\n"
        "1: ldr sp, =0x02300000\n b game\n .ltorg\n .text\n");
extern const volatile u32 cfg[6];   /* magic, address bytes, write command, beginning, address of the last 16, frame */

static u8 xfer(u8 v, int last)
{
    SPICNT = last ? 0xA000 : 0xA040;   /* (the chip is let go after the last byte) */
    SPIDATA = v;
    while (SPICNT & 0x80) { }
    return SPIDATA;
}
static void address(u32 cmd, u32 a)
{
    u32 w = cfg[1];
    if (w == 1 && a >= 0x100) cmd |= 8;   /* 0.5 KB: the upper half has commands of its own (0x0B, 0x0A) */
    xfer((u8) cmd, 0);
    while (w--) xfer((u8) (a >> (w * 8)), 0);
}
static void ready(void) { xfer(5, 0); while (xfer(0, 1) & 1) xfer(5, 0); }
static void chip_read(u32 a, volatile u8 *p, u32 n)
{
    ready();
    address(3, a);
    while (n--) *p++ = xfer(0, n == 0);
}
static void chip_write(u32 a, const volatile u8 *p, u32 n)   /* 16 bytes at a time: a page of every chip */
{
    while (n) {
        ready();
        xfer(6, 1);
        address(cfg[2], a);
        for (u32 i = 0; i < 16; i++) xfer(*p++, i == 15);
        a += 16; n -= 16;
    }
}
static void frames(u32 n)
{
    while (n--) {
        while (VCOUNT == 192) { }
        while (VCOUNT != 192) { }
    }
}
__attribute__((noreturn, used)) void game(void)
{
    static volatile u8 rec[48];
    if (cfg[3] == 1) chip_read(0, rec, 1);
    if (cfg[3] == 2) chip_read(0x180, rec, 2);
    chip_read(0, rec + 16, 16);
    chip_read(cfg[4], rec + 32, 16);
    for (int i = 0; i < 16; i++) rec[i] = (u8) "SAVED BY SAVER 1"[i];
    frames(cfg[5]);
    chip_write(0x40, rec, 48);
    for (;;) frames(1);
}
