/* snd_drv: NitroSDK's ARM7 sound driver as host code (snd_drv.h). The functions keep the real driver's names in their
 * comments, its order of register accesses and its arithmetic: tests/suites/snd_drv checks the tables and handlers,
 * tests/suites/snd_shadow_games runs this against the games' own driver, write for write. */
#include <cstddef>
#include <cstring>
#include "snd_drv.h"

// The ARM7 BIOS's GetPitchTable / GetVolumeTable (the open-source DraStic BIOS's, as hle_bios.cpp's own copies: kept
// here so that hle_bios.o is the base's; the unit suite reads these names)
extern const uint16_t nds_bios_pitch_table[0x301];
extern const uint8_t nds_bios_volume_table[0x2D5];
const uint16_t nds_bios_pitch_table[0x301] = {
        0x0000, 0x003B, 0x0076, 0x00B2, 0x00ED, 0x0128, 0x0164, 0x019F,
        0x01DB, 0x0217, 0x0252, 0x028E, 0x02CA, 0x0305, 0x0341, 0x037D,
        0x03B9, 0x03F5, 0x0431, 0x046E, 0x04AA, 0x04E6, 0x0522, 0x055F,
        0x059B, 0x05D8, 0x0614, 0x0651, 0x068D, 0x06CA, 0x0707, 0x0743,
        0x0780, 0x07BD, 0x07FA, 0x0837, 0x0874, 0x08B1, 0x08EF, 0x092C,
        0x0969, 0x09A7, 0x09E4, 0x0A21, 0x0A5F, 0x0A9C, 0x0ADA, 0x0B18,
        0x0B56, 0x0B93, 0x0BD1, 0x0C0F, 0x0C4D, 0x0C8B, 0x0CC9, 0x0D07,
        0x0D45, 0x0D84, 0x0DC2, 0x0E00, 0x0E3F, 0x0E7D, 0x0EBC, 0x0EFA,
        0x0F39, 0x0F78, 0x0FB6, 0x0FF5, 0x1034, 0x1073, 0x10B2, 0x10F1,
        0x1130, 0x116F, 0x11AE, 0x11EE, 0x122D, 0x126C, 0x12AC, 0x12EB,
        0x132B, 0x136B, 0x13AA, 0x13EA, 0x142A, 0x146A, 0x14A9, 0x14E9,
        0x1529, 0x1569, 0x15AA, 0x15EA, 0x162A, 0x166A, 0x16AB, 0x16EB,
        0x172C, 0x176C, 0x17AD, 0x17ED, 0x182E, 0x186F, 0x18B0, 0x18F0,
        0x1931, 0x1972, 0x19B3, 0x19F5, 0x1A36, 0x1A77, 0x1AB8, 0x1AFA,
        0x1B3B, 0x1B7D, 0x1BBE, 0x1C00, 0x1C41, 0x1C83, 0x1CC5, 0x1D07,
        0x1D48, 0x1D8A, 0x1DCC, 0x1E0E, 0x1E51, 0x1E93, 0x1ED5, 0x1F17,
        0x1F5A, 0x1F9C, 0x1FDF, 0x2021, 0x2064, 0x20A6, 0x20E9, 0x212C,
        0x216F, 0x21B2, 0x21F5, 0x2238, 0x227B, 0x22BE, 0x2301, 0x2344,
        0x2388, 0x23CB, 0x240E, 0x2452, 0x2496, 0x24D9, 0x251D, 0x2561,
        0x25A4, 0x25E8, 0x262C, 0x2670, 0x26B4, 0x26F8, 0x273D, 0x2781,
        0x27C5, 0x280A, 0x284E, 0x2892, 0x28D7, 0x291C, 0x2960, 0x29A5,
        0x29EA, 0x2A2F, 0x2A74, 0x2AB9, 0x2AFE, 0x2B43, 0x2B88, 0x2BCD,
        0x2C13, 0x2C58, 0x2C9D, 0x2CE3, 0x2D28, 0x2D6E, 0x2DB4, 0x2DF9,
        0x2E3F, 0x2E85, 0x2ECB, 0x2F11, 0x2F57, 0x2F9D, 0x2FE3, 0x302A,
        0x3070, 0x30B6, 0x30FD, 0x3143, 0x318A, 0x31D0, 0x3217, 0x325E,
        0x32A5, 0x32EC, 0x3332, 0x3379, 0x33C1, 0x3408, 0x344F, 0x3496,
        0x34DD, 0x3525, 0x356C, 0x35B4, 0x35FB, 0x3643, 0x368B, 0x36D3,
        0x371A, 0x3762, 0x37AA, 0x37F2, 0x383A, 0x3883, 0x38CB, 0x3913,
        0x395C, 0x39A4, 0x39ED, 0x3A35, 0x3A7E, 0x3AC6, 0x3B0F, 0x3B58,
        0x3BA1, 0x3BEA, 0x3C33, 0x3C7C, 0x3CC5, 0x3D0E, 0x3D58, 0x3DA1,
        0x3DEA, 0x3E34, 0x3E7D, 0x3EC7, 0x3F11, 0x3F5A, 0x3FA4, 0x3FEE,
        0x4038, 0x4082, 0x40CC, 0x4116, 0x4161, 0x41AB, 0x41F5, 0x4240,
        0x428A, 0x42D5, 0x431F, 0x436A, 0x43B5, 0x4400, 0x444B, 0x4495,
        0x44E1, 0x452C, 0x4577, 0x45C2, 0x460D, 0x4659, 0x46A4, 0x46F0,
        0x473B, 0x4787, 0x47D3, 0x481E, 0x486A, 0x48B6, 0x4902, 0x494E,
        0x499A, 0x49E6, 0x4A33, 0x4A7F, 0x4ACB, 0x4B18, 0x4B64, 0x4BB1,
        0x4BFE, 0x4C4A, 0x4C97, 0x4CE4, 0x4D31, 0x4D7E, 0x4DCB, 0x4E18,
        0x4E66, 0x4EB3, 0x4F00, 0x4F4E, 0x4F9B, 0x4FE9, 0x5036, 0x5084,
        0x50D2, 0x5120, 0x516E, 0x51BC, 0x520A, 0x5258, 0x52A6, 0x52F4,
        0x5343, 0x5391, 0x53E0, 0x542E, 0x547D, 0x54CC, 0x551A, 0x5569,
        0x55B8, 0x5607, 0x5656, 0x56A5, 0x56F4, 0x5744, 0x5793, 0x57E2,
        0x5832, 0x5882, 0x58D1, 0x5921, 0x5971, 0x59C1, 0x5A10, 0x5A60,
        0x5AB0, 0x5B01, 0x5B51, 0x5BA1, 0x5BF1, 0x5C42, 0x5C92, 0x5CE3,
        0x5D34, 0x5D84, 0x5DD5, 0x5E26, 0x5E77, 0x5EC8, 0x5F19, 0x5F6A,
        0x5FBB, 0x600D, 0x605E, 0x60B0, 0x6101, 0x6153, 0x61A4, 0x61F6,
        0x6248, 0x629A, 0x62EC, 0x633E, 0x6390, 0x63E2, 0x6434, 0x6487,
        0x64D9, 0x652C, 0x657E, 0x65D1, 0x6624, 0x6676, 0x66C9, 0x671C,
        0x676F, 0x67C2, 0x6815, 0x6869, 0x68BC, 0x690F, 0x6963, 0x69B6,
        0x6A0A, 0x6A5E, 0x6AB1, 0x6B05, 0x6B59, 0x6BAD, 0x6C01, 0x6C55,
        0x6CAA, 0x6CFE, 0x6D52, 0x6DA7, 0x6DFB, 0x6E50, 0x6EA4, 0x6EF9,
        0x6F4E, 0x6FA3, 0x6FF8, 0x704D, 0x70A2, 0x70F7, 0x714D, 0x71A2,
        0x71F7, 0x724D, 0x72A2, 0x72F8, 0x734E, 0x73A4, 0x73FA, 0x7450,
        0x74A6, 0x74FC, 0x7552, 0x75A8, 0x75FF, 0x7655, 0x76AC, 0x7702,
        0x7759, 0x77B0, 0x7807, 0x785E, 0x78B4, 0x790C, 0x7963, 0x79BA,
        0x7A11, 0x7A69, 0x7AC0, 0x7B18, 0x7B6F, 0x7BC7, 0x7C1F, 0x7C77,
        0x7CCF, 0x7D27, 0x7D7F, 0x7DD7, 0x7E2F, 0x7E88, 0x7EE0, 0x7F38,
        0x7F91, 0x7FEA, 0x8042, 0x809B, 0x80F4, 0x814D, 0x81A6, 0x81FF,
        0x8259, 0x82B2, 0x830B, 0x8365, 0x83BE, 0x8418, 0x8472, 0x84CB,
        0x8525, 0x857F, 0x85D9, 0x8633, 0x868E, 0x86E8, 0x8742, 0x879D,
        0x87F7, 0x8852, 0x88AC, 0x8907, 0x8962, 0x89BD, 0x8A18, 0x8A73,
        0x8ACE, 0x8B2A, 0x8B85, 0x8BE0, 0x8C3C, 0x8C97, 0x8CF3, 0x8D4F,
        0x8DAB, 0x8E07, 0x8E63, 0x8EBF, 0x8F1B, 0x8F77, 0x8FD4, 0x9030,
        0x908C, 0x90E9, 0x9146, 0x91A2, 0x91FF, 0x925C, 0x92B9, 0x9316,
        0x9373, 0x93D1, 0x942E, 0x948C, 0x94E9, 0x9547, 0x95A4, 0x9602,
        0x9660, 0x96BE, 0x971C, 0x977A, 0x97D8, 0x9836, 0x9895, 0x98F3,
        0x9952, 0x99B0, 0x9A0F, 0x9A6E, 0x9ACD, 0x9B2C, 0x9B8B, 0x9BEA,
        0x9C49, 0x9CA8, 0x9D08, 0x9D67, 0x9DC7, 0x9E26, 0x9E86, 0x9EE6,
        0x9F46, 0x9FA6, 0xA006, 0xA066, 0xA0C6, 0xA127, 0xA187, 0xA1E8,
        0xA248, 0xA2A9, 0xA30A, 0xA36B, 0xA3CC, 0xA42D, 0xA48E, 0xA4EF,
        0xA550, 0xA5B2, 0xA613, 0xA675, 0xA6D6, 0xA738, 0xA79A, 0xA7FC,
        0xA85E, 0xA8C0, 0xA922, 0xA984, 0xA9E7, 0xAA49, 0xAAAC, 0xAB0E,
        0xAB71, 0xABD4, 0xAC37, 0xAC9A, 0xACFD, 0xAD60, 0xADC3, 0xAE27,
        0xAE8A, 0xAEED, 0xAF51, 0xAFB5, 0xB019, 0xB07C, 0xB0E0, 0xB145,
        0xB1A9, 0xB20D, 0xB271, 0xB2D6, 0xB33A, 0xB39F, 0xB403, 0xB468,
        0xB4CD, 0xB532, 0xB597, 0xB5FC, 0xB662, 0xB6C7, 0xB72C, 0xB792,
        0xB7F7, 0xB85D, 0xB8C3, 0xB929, 0xB98F, 0xB9F5, 0xBA5B, 0xBAC1,
        0xBB28, 0xBB8E, 0xBBF5, 0xBC5B, 0xBCC2, 0xBD29, 0xBD90, 0xBDF7,
        0xBE5E, 0xBEC5, 0xBF2C, 0xBF94, 0xBFFB, 0xC063, 0xC0CA, 0xC132,
        0xC19A, 0xC202, 0xC26A, 0xC2D2, 0xC33A, 0xC3A2, 0xC40B, 0xC473,
        0xC4DC, 0xC544, 0xC5AD, 0xC616, 0xC67F, 0xC6E8, 0xC751, 0xC7BB,
        0xC824, 0xC88D, 0xC8F7, 0xC960, 0xC9CA, 0xCA34, 0xCA9E, 0xCB08,
        0xCB72, 0xCBDC, 0xCC47, 0xCCB1, 0xCD1B, 0xCD86, 0xCDF1, 0xCE5B,
        0xCEC6, 0xCF31, 0xCF9C, 0xD008, 0xD073, 0xD0DE, 0xD14A, 0xD1B5,
        0xD221, 0xD28D, 0xD2F8, 0xD364, 0xD3D0, 0xD43D, 0xD4A9, 0xD515,
        0xD582, 0xD5EE, 0xD65B, 0xD6C7, 0xD734, 0xD7A1, 0xD80E, 0xD87B,
        0xD8E9, 0xD956, 0xD9C3, 0xDA31, 0xDA9E, 0xDB0C, 0xDB7A, 0xDBE8,
        0xDC56, 0xDCC4, 0xDD32, 0xDDA0, 0xDE0F, 0xDE7D, 0xDEEC, 0xDF5B,
        0xDFC9, 0xE038, 0xE0A7, 0xE116, 0xE186, 0xE1F5, 0xE264, 0xE2D4,
        0xE343, 0xE3B3, 0xE423, 0xE493, 0xE503, 0xE573, 0xE5E3, 0xE654,
        0xE6C4, 0xE735, 0xE7A5, 0xE816, 0xE887, 0xE8F8, 0xE969, 0xE9DA,
        0xEA4B, 0xEABC, 0xEB2E, 0xEB9F, 0xEC11, 0xEC83, 0xECF5, 0xED66,
        0xEDD9, 0xEE4B, 0xEEBD, 0xEF2F, 0xEFA2, 0xF014, 0xF087, 0xF0FA,
        0xF16D, 0xF1E0, 0xF253, 0xF2C6, 0xF339, 0xF3AD, 0xF420, 0xF494,
        0xF507, 0xF57B, 0xF5EF, 0xF663, 0xF6D7, 0xF74C, 0xF7C0, 0xF834,
        0xF8A9, 0xF91E, 0xF992, 0xFA07, 0xFA7C, 0xFAF1, 0xFB66, 0xFBDC,
        0xFC51, 0xFCC7, 0xFD3C, 0xFDB2, 0xFE28, 0xFE9E, 0xFF14, 0xFF8A
};
const uint8_t nds_bios_volume_table[0x2D5] = {
        0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02,
        0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02,
        0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02,
        0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02,
        0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02,
        0x02, 0x02, 0x02, 0x02, 0x02, 0x03, 0x03, 0x03,
        0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03,
        0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03,
        0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03,
        0x03, 0x03, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04,
        0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04,
        0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04,
        0x05, 0x05, 0x05, 0x05, 0x05, 0x05, 0x05, 0x05,
        0x05, 0x05, 0x05, 0x05, 0x05, 0x05, 0x05, 0x05,
        0x05, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06,
        0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06,
        0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07,
        0x07, 0x07, 0x07, 0x07, 0x08, 0x08, 0x08, 0x08,
        0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x09,
        0x09, 0x09, 0x09, 0x09, 0x09, 0x09, 0x09, 0x09,
        0x09, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A,
        0x0A, 0x0B, 0x0B, 0x0B, 0x0B, 0x0B, 0x0B, 0x0B,
        0x0B, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C,
        0x0C, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0D, 0x0E,
        0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0F, 0x0F,
        0x0F, 0x0F, 0x0F, 0x10, 0x10, 0x10, 0x10, 0x10,
        0x10, 0x11, 0x11, 0x11, 0x11, 0x11, 0x12, 0x12,
        0x12, 0x12, 0x12, 0x13, 0x13, 0x13, 0x13, 0x14,
        0x14, 0x14, 0x14, 0x14, 0x15, 0x15, 0x15, 0x15,
        0x16, 0x16, 0x16, 0x16, 0x17, 0x17, 0x17, 0x18,
        0x18, 0x18, 0x18, 0x19, 0x19, 0x19, 0x19, 0x1A,
        0x1A, 0x1A, 0x1B, 0x1B, 0x1B, 0x1C, 0x1C, 0x1C,
        0x1D, 0x1D, 0x1D, 0x1E, 0x1E, 0x1E, 0x1F, 0x1F,
        0x1F, 0x20, 0x20, 0x20, 0x21, 0x21, 0x22, 0x22,
        0x22, 0x23, 0x23, 0x24, 0x24, 0x24, 0x25, 0x25,
        0x26, 0x26, 0x27, 0x27, 0x27, 0x28, 0x28, 0x29,
        0x29, 0x2A, 0x2A, 0x2B, 0x2B, 0x2C, 0x2C, 0x2D,
        0x2D, 0x2E, 0x2E, 0x2F, 0x2F, 0x30, 0x31, 0x31,
        0x32, 0x32, 0x33, 0x33, 0x34, 0x35, 0x35, 0x36,
        0x36, 0x37, 0x38, 0x38, 0x39, 0x3A, 0x3A, 0x3B,
        0x3C, 0x3C, 0x3D, 0x3E, 0x3F, 0x3F, 0x40, 0x41,
        0x42, 0x42, 0x43, 0x44, 0x45, 0x45, 0x46, 0x47,
        0x48, 0x49, 0x4A, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E,
        0x4F, 0x50, 0x51, 0x52, 0x52, 0x53, 0x54, 0x55,
        0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5D, 0x5E,
        0x5F, 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x67,
        0x68, 0x69, 0x6A, 0x6B, 0x6D, 0x6E, 0x6F, 0x71,
        0x72, 0x73, 0x75, 0x76, 0x77, 0x79, 0x7A, 0x7B,
        0x7D, 0x7E, 0x7F, 0x20, 0x21, 0x21, 0x21, 0x22,
        0x22, 0x23, 0x23, 0x23, 0x24, 0x24, 0x25, 0x25,
        0x26, 0x26, 0x26, 0x27, 0x27, 0x28, 0x28, 0x29,
        0x29, 0x2A, 0x2A, 0x2B, 0x2B, 0x2C, 0x2C, 0x2D,
        0x2D, 0x2E, 0x2E, 0x2F, 0x2F, 0x30, 0x30, 0x31,
        0x31, 0x32, 0x33, 0x33, 0x34, 0x34, 0x35, 0x36,
        0x36, 0x37, 0x37, 0x38, 0x39, 0x39, 0x3A, 0x3B,
        0x3B, 0x3C, 0x3D, 0x3E, 0x3E, 0x3F, 0x40, 0x40,
        0x41, 0x42, 0x43, 0x43, 0x44, 0x45, 0x46, 0x47,
        0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4D,
        0x4E, 0x4F, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55,
        0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D,
        0x5E, 0x5F, 0x60, 0x62, 0x63, 0x64, 0x65, 0x66,
        0x67, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6F, 0x70,
        0x71, 0x73, 0x74, 0x75, 0x77, 0x78, 0x79, 0x7B,
        0x7C, 0x7E, 0x7E, 0x40, 0x41, 0x42, 0x43, 0x43,
        0x44, 0x45, 0x46, 0x47, 0x47, 0x48, 0x49, 0x4A,
        0x4B, 0x4C, 0x4C, 0x4D, 0x4E, 0x4F, 0x50, 0x51,
        0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
        0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F, 0x60, 0x61,
        0x62, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6B,
        0x6C, 0x6D, 0x6E, 0x70, 0x71, 0x72, 0x74, 0x75,
        0x76, 0x78, 0x79, 0x7B, 0x7C, 0x7D, 0x7E, 0x40,
        0x41, 0x42, 0x42, 0x43, 0x44, 0x45, 0x46, 0x46,
        0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4B, 0x4C, 0x4D,
        0x4E, 0x4F, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55,
        0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D,
        0x5E, 0x5F, 0x60, 0x61, 0x62, 0x63, 0x65, 0x66,
        0x67, 0x68, 0x69, 0x6A, 0x6C, 0x6D, 0x6E, 0x6F,
        0x71, 0x72, 0x73, 0x75, 0x76, 0x77, 0x79, 0x7A,
        0x7C, 0x7D, 0x7E, 0x7F
};

#define STAT(x) do { if (stats) stats->x++; } while (0)

// ---------------------------------------------------------------- strict mode (snd_drv.h SndDrvAllow)
#define B(n) (1ull << (n))
#define OP(x) (1u << ((x) & 31))
// What the shadow gate compared with the real driver, 0 mismatches (FINDINGS Part 51: NSMB boot to 3,700, MKDS boot
// to 2,460, Platinum boot to 19,460). Widen one item at a time, with the shadow run that covered it (DEVNOTES).
const SndDrvAllow SndDrv::k_seen = {
    // 1 STOP_SEQ 2 PREPARE_SEQ 3 START_PREPARED_SEQ 4 PAUSE_SEQ 6 PLAYER_PARAM 7 TRACK_PARAM 9 ALLOCATABLE_CHANNEL
    // 10 PLAYER_LOCAL_VAR 11 PLAYER_GLOBAL_VAR 12 START_TIMER 13 STOP_TIMER 14 SETUP_CHANNEL_PCM 17 SETUP_CAPTURE 18 SETUP_ALARM
    // 20 CHANNEL_VOLUME 21 CHANNEL_PAN 22 SURROUND_DECAY 23 MASTER_VOLUME 24 MASTER_PAN 25 OUTPUT_SELECTOR
    // 26 LOCK_CHANNEL 27 UNLOCK_CHANNEL 29 SHARED_WORK 30 INVALIDATE_SEQ 31 INVALIDATE_BANK 32 INVALIDATE_WAVE
    // (sound/r4) 20: the shadow runs of the key scripts (6,000 frames, 0 mismatches): Resident Evil 30, Rhythm Heaven
    // 112, TWEWY 108, each a SOUNDxCNT volume write compared with the real driver's (none sends SURROUND_DECAY).
    // 21, the same runs: Resident Evil 18, Rhythm Heaven 2, TWEWY 14, Golden Sun 6, each a pan byte write (none sends
    // MASTER_PAN or SURROUND_DECAY). 33 READ_DRIVER_INFO, the same runs: Resident Evil 3,698 blocks, Rhythm Heaven
    // 5,962, each word but the OSAlarm's compared with what the real handler wrote (10,143,000 words), and SNDi_Work's
    // image every iteration on all seven games. 11 PLAYER_GLOBAL_VAR, the same runs: Rhythm Heaven 8, each a write to
    // the shared work's global variables compared with the game's memory
    B(1) | B(2) | B(3) | B(4) | B(6) | B(7) | B(9) | B(10) | B(11) | B(12) | B(13) | B(14) | B(17) | B(18) | B(20) |
        B(21) | B(22) | B(23) | B(24) | B(25) | B(26) | B(27) | B(29) | B(30) | B(31) | B(32) | B(33),
    { OP(0x80) | OP(0x81) | OP(0x93) | OP(0x94) | OP(0x95),                                 // 0x80-0x9F
      OP(0xB0) | OP(0xB6) | OP(0xB8) | OP(0xBB),                                            // 0xA0-0xBF
      0xFFFFu | OP(0xD0) | OP(0xD1) | OP(0xD2) | OP(0xD3) | OP(0xD4),                       // 0xC0-0xCF, 0xD0-0xD4
      OP(0xE0) | OP(0xE1) | OP(0xE3) | OP(0xFC) | OP(0xFD) | OP(0xFF) },                    // 0xE0-0xFF
    // (sound/r4) 0xCF, portamento time: the key-script shadow runs, 0 mismatches: RE 1, Rhythm Heaven 35, TWEWY 3 (one
    // portamento note, RE's, used the time)
    1 | 4,                      // a0 random, a2 conditional (not a1 variable)
    1 | 2 | 4,                  // notes: PCM8, PCM16, ADPCM (sound/r4: PCM16 from the key-script shadow runs, 0
                                // mismatches: TWEWY 13 notes, Golden Sun 142)
    (1 << 1) | (1 << 2) | (1 << 3), // PCM, PSG, noise
    // (integ/r3) SETUP_CHANNEL_PCM (the games' own streams and output effects): the census of the shadow runs (the
    // same three windows, 0 mismatches; DEVNOTES integ/r3): NSMB 2, MKDS 2, Platinum 4, every one PCM16 with loop
    // mode 1 (loop). Nothing else through this path was compared: refused before it runs. (SETUP_CHANNEL_PSG / NOISE,
    // ids 15 / 16, never came up: not in cmd above.)
    1 << 1,                     // loop mode 1 only
    1 << 1,                     // PCM16 only
    { 0, 0, 0 }
};
// Everything SndDrv implements (the rest it refuses in any mode: SNDF_CMD / SNDF_SEQ)
const SndDrvAllow SndDrv::k_all = {
    B(34) - 1,                  // 0-33 (sound/r4: 33 READ_DRIVER_INFO with SndDrv::info; newer ones the real driver's)
    { OP(0x80) | OP(0x81) | OP(0x93) | OP(0x94) | OP(0x95),
      0x3F7F0000u,              // 0xB0-0xB6, 0xB8-0xBD
      0x007FFFFFu,              // 0xC0-0xD6
      OP(0xE0) | OP(0xE1) | OP(0xE3) | OP(0xFC) | OP(0xFD) | OP(0xFF) },
    7, 7, (1 << 1) | (1 << 2) | (1 << 3) | (1 << 4) | (1 << 5), 0xF, 0xF, { 0, 0, 0 }
};
#undef B
#undef OP

bool SndDrv::allowed(const SndDrvAllow *a, uint32_t kind, uint32_t v) {
    if (!a) return true;
    switch (kind) {
    case SNDU_CMD: return v < 64 && (a->cmd >> v & 1u);
    case SNDU_OP: return v < 0x80 || (v < 0x100 && (a->op[(v >> 5) & 3] >> (v & 31) & 1u));
    case SNDU_PREFIX: return v >= 0xA0 && v <= 0xA2 && (a->prefix >> (v - 0xA0) & 1u);
    case SNDU_WAVE: return v < 8 && (a->wave >> v & 1u);
    case SNDU_LOOP: return v < 8 && (a->loop >> v & 1u);
    case SNDU_SETUP: return v < 8 && (a->setup >> v & 1u);
    default: return v < 8 && (a->inst >> v & 1u);
    }
}

// (integ/r3) SETUP_CHANNEL_PCM's arg[3] in strict mode: a wave format or loop mode the gate never compared (0: fine)
uint32_t SndDrv::setupRefused(uint32_t a3) const {
    uint32_t fmt = (a3 >> 24) & 3u, loop = (a3 >> 26) & 3u;
    if (!allowed(allow, SNDU_SETUP, fmt)) return SNDU_SETUP | fmt;
    if (!allowed(allow, SNDU_LOOP, loop)) return SNDU_LOOP | loop;
    return 0;
}

uint32_t SndDrv::listRefused(uint32_t cur) {
    for (int n = 0; cur && n < 256 && !(cur & 3u) && cur >= 0x02000000u && cur < 0x02400000u; n++) {
        uint32_t id = port->rd32(cur + 4);
        if (!allowed(allow, SNDU_CMD, id)) return SNDU_CMD | (id & 0xFFFFFFu);
        if (id == 14) { // (integ/r3) SETUP_CHANNEL_PCM: its wave format and loop mode, as a note's
            uint32_t why = setupRefused(port->rd32(cur + 20));
            if (why) return why;
        }
        cur = port->rd32(cur);
    }
    return 0;
}

// SNDi_DecibelSquareTable: 400 * log10(i / 127) ([1] is -722; [0], -32768 or -723, is SndDrvState::dbsq0)
const int16_t SndDrv::dbSquare[128] = {
    -32768, -722, -721, -651, -601, -562, -530, -503, -480, -460, -442, -425, -410, -396, -383, -371,
    -360, -349, -339, -330, -321, -313, -305, -297, -289, -282, -276, -269, -263, -257, -251, -245,
    -239, -234, -229, -224, -219, -214, -210, -205, -201, -196, -192, -188, -184, -180, -176, -173,
    -169, -165, -162, -158, -155, -152, -149, -145, -142, -139, -136, -133, -130, -127, -125, -122,
    -119, -116, -114, -111, -109, -106, -103, -101, -99, -96, -94, -91, -89, -87, -85, -82,
    -80, -78, -76, -74, -72, -70, -68, -66, -64, -62, -60, -58, -56, -54, -52, -50,
    -49, -47, -45, -43, -42, -40, -38, -36, -35, -33, -31, -30, -28, -27, -25, -23,
    -22, -20, -19, -17, -16, -14, -13, -11, -10, -8, -7, -6, -4, -3, -1, 0
};
const int8_t SndDrv::sinTable[33] = {
    0, 6, 12, 19, 25, 31, 37, 43, 49, 54, 60, 65, 71, 76, 81, 85, 90, 94, 98, 102, 106, 109, 112, 115, 117, 120, 122,
    123, 125, 126, 126, 127, 127
};
const uint8_t SndDrv::attackTable[19] = { 0, 1, 5, 14, 26, 38, 51, 63, 73, 84, 92, 100, 109, 116, 123, 127, 132, 137, 143 };
const uint8_t SndDrv::allocOrder[16] = { 4, 5, 6, 7, 2, 0, 3, 1, 8, 9, 10, 11, 14, 12, 15, 13 };

enum { CB_DROP = 0, CB_FINISH = 1 };
enum { ARG_U8, ARG_S16, ARG_VLV, ARG_RANDOM, ARG_VAR };

void SndDrv::reset(int32_t dbsq0) {
    memset(&st, 0, sizeof(st));
    lookAll();
    st.masterPan = -1;
    st.rng = 0x12345678u;
    st.dbsq0 = dbsq0;
    for (int i = 0; i < 16; i++) {
        st.ply[i].id = (uint8_t)i;
        st.ch[i].cbTrack = 0xFF;
        st.ch[i].next = 0xFF;
    }
    for (int i = 0; i < 32; i++) st.trk[i].chHead = 0xFF;
}

uint32_t SndDrv::calcRandom() { // SND_CalcRandom
    st.rng = st.rng * 1664525u + 1013904223u;
    return st.rng >> 16;
}

// ---------------------------------------------------------------- SND_util.c
uint16_t SndDrv::calcChannelVolume(int32_t db) { // SND_CalcChannelVolume
    if (db < -723) db = -723;
    else if (db > 0) db = 0;
    uint32_t vol = nds_bios_volume_table[db + 723];
    uint32_t shift = db < -240 ? 3u : db < -120 ? 2u : db < -60 ? 1u : 0u;
    return (uint16_t)(shift << 8 | vol);
}

uint16_t SndDrv::calcTimer(int32_t timer, int32_t pitch) { // SND_CalcTimer
    int32_t octave = 0, n = -pitch;
    while (n < 0) { octave--; n += 768; }
    while (n >= 768) { octave++; n -= 768; }
    uint64_t r = ((uint64_t)nds_bios_pitch_table[n] + 0x10000u) * (uint32_t)timer;
    int32_t shift = octave - 16;
    if (shift <= 0) {
        shift = -shift;
        r = shift < 64 ? r >> shift : 0;
    }
    else if (shift < 32) {
        if (r & (~0ULL << (32 - shift))) return 0xFFFF;
        r <<= shift;
    }
    else return 0xFFFF;
    if (r < 0x10) r = 0x10;
    else if (r > 0xFFFF) r = 0xFFFF;
    return (uint16_t)r;
}

uint16_t SndDrv::calcDecayCoeff(int32_t v) { // CalcDecayCoeff
    if (v == 127) return 0xFFFF;
    if (v == 126) return 0x3C00;
    if (v < 50) return (uint16_t)(v * 2 + 1);
    return (uint16_t)(0x1E00 / (126 - v));
}

uint8_t SndDrv::calcAttack(int32_t attack) { // SND_SetExChannelAttack's value (0-127; the callers refuse the rest)
    return attack < 109 ? (uint8_t)(255 - attack) : attack < 128 ? attackTable[127 - attack] : 0;
}

int32_t SndDrv::sinIdx(int32_t x) { // SND_SinIdx (the callers' counters are 7 bits: lfoCounter >> 8 of 15 bits)
    x &= 0x7F;
    if (x < 0x20) return sinTable[x];
    if (x < 0x40) return sinTable[0x40 - x];
    if (x < 0x60) return -sinTable[x - 0x40];
    return -sinTable[0x20 - (x - 0x60)];
}

// ExChannelSweepUpdate's value: (s64)pitch * (length - counter) / length, toward zero
int32_t SndDrv::sweepValue(int32_t pitch, int32_t length, int32_t counter) {
    if (pitch == 0 || counter >= length) return 0;
    int64_t num = (int64_t)pitch * (length - counter);
    if (num >= -0x7FFFFFFF && num <= 0x7FFFFFFF) return (int32_t)num / length;
    bool neg = num < 0;
    uint64_t n = neg ? (uint64_t)-num : (uint64_t)num, q = 0, r = 0;
    for (int i = 63; i >= 0; i--) { // (wide products only: a long portamento over octaves)
        r = r << 1 | ((n >> i) & 1u);
        if (r >= (uint32_t)length) { r -= (uint32_t)length; q |= 1ULL << i; }
    }
    return neg ? -(int32_t)q : (int32_t)q;
}

int32_t SndDrv::surround(int32_t vol, int32_t pan, int32_t decay) { // CalcSurroundDecay
    if (pan < 24) return (vol * (decay * (pan + 40) + ((0x7FFF - decay) << 6))) >> 21;
    if (pan <= 104) return vol;
    return (vol * (-decay * (pan - 40) + ((decay + 0x7FFF) << 6))) >> 21;
}

// ---------------------------------------------------------------- SND_channel.c
#define CH_REG(c) (0x04000400u + (uint32_t)(c) * 16u)

void SndDrv::setupPcm(int c, uint32_t data, uint32_t format, uint32_t loop, uint32_t loopStart, uint32_t loopLen,
                      int32_t volume, uint32_t shift, uint32_t timer, int32_t pan) {
    st.orgPan[c] = (uint8_t)pan;
    if (st.masterPan >= 0) pan = st.masterPan;
    st.orgVol[c] = (uint8_t)volume;
    if (st.surroundDecay > 0 && c != 1 && c != 3) volume = surround(volume, pan, st.surroundDecay);
    iow(CH_REG(c), 4, format << 29 | loop << 27 | (uint32_t)pan << 16 | shift << 8 | (uint32_t)volume);
    iow(CH_REG(c) + 8, 2, (uint16_t)(0x10000u - timer));
    iow(CH_REG(c) + 10, 2, (uint16_t)loopStart);
    iow(CH_REG(c) + 12, 4, loopLen);
    iow(CH_REG(c) + 4, 4, data);
}

void SndDrv::setupPsg(int c, uint32_t duty, int32_t volume, uint32_t shift, uint32_t timer, int32_t pan) {
    st.orgPan[c] = (uint8_t)pan;
    if (st.masterPan >= 0) pan = st.masterPan;
    st.orgVol[c] = (uint8_t)volume;
    if (st.surroundDecay > 0 && c != 1 && c != 3) volume = surround(volume, pan, st.surroundDecay);
    iow(CH_REG(c), 4, 3u << 29 | duty << 24 | (uint32_t)pan << 16 | shift << 8 | (uint32_t)volume);
    iow(CH_REG(c) + 8, 2, (uint16_t)(0x10000u - timer));
}

void SndDrv::setupNoise(int c, int32_t volume, uint32_t shift, uint32_t timer, int32_t pan) {
    st.orgPan[c] = (uint8_t)pan;
    if (st.masterPan >= 0) pan = st.masterPan;
    st.orgVol[c] = (uint8_t)volume;
    if (st.surroundDecay > 0 && c != 1 && c != 3) volume = surround(volume, pan, st.surroundDecay);
    iow(CH_REG(c), 4, 3u << 29 | (uint32_t)pan << 16 | shift << 8 | (uint32_t)volume);
    iow(CH_REG(c) + 8, 2, (uint16_t)(0x10000u - timer));
}

void SndDrv::stopChannel(int c, uint32_t hold) { // SND_StopChannel
    if (st.quiet) return;
    uint32_t cnt = port->ioRead(CH_REG(c), 4) & ~0x80000000u;
    if (hold) cnt |= 0x8000u;
    port->ioWrite(CH_REG(c), 4, cnt);
}

void SndDrv::setChannelVolume(int c, int32_t volume, uint32_t shift) {
    st.orgVol[c] = (uint8_t)volume;
    if (st.surroundDecay > 0 && c != 1 && c != 3 && !st.quiet)
        volume = surround(volume, (int32_t)port->ioRead(CH_REG(c) + 2, 1), st.surroundDecay);
    iow(CH_REG(c), 2, (uint16_t)(shift << 8 | (uint32_t)volume));
}

void SndDrv::setChannelTimer(int c, uint32_t timer) { iow(CH_REG(c) + 8, 2, (uint16_t)(0x10000u - timer)); }

void SndDrv::setChannelPan(int c, int32_t pan) {
    st.orgPan[c] = (uint8_t)pan;
    if (st.masterPan >= 0) pan = st.masterPan;
    iow(CH_REG(c) + 2, 1, (uint8_t)pan);
    if (st.surroundDecay > 0 && c != 1 && c != 3) iow(CH_REG(c), 1, (uint8_t)surround(st.orgVol[c], pan, st.surroundDecay));
}

// ---------------------------------------------------------------- SND_exChannel.c
// (perf/snd-hle2 4: the per-iteration functions keep their common path short and call out for the rest, noinline:
// an iteration every 5.33 ms fetches each line of its code from memory)
// updateExChannel's stop and start of a channel: true when it started (no timer / volume / pan writes then)
__attribute__((noinline)) bool SndDrv::updateExStartStop(int i) {
    SndDrvChannel &ch = st.ch[i];
    if (ch.sync & SNDS_STOP) stopChannel(i, 0);
    if (!(ch.sync & SNDS_START)) return false;
    if (ch.type == 0)
        setupPcm(i, ch.data, ch.waveFormat, ch.waveLoop ? 1u : 2u, ch.waveLoopStart, ch.waveLoopLen,
                 ch.volume & 0xFF, ch.volume >> 8, ch.timer, ch.pan);
    else if (ch.type == 1) setupPsg(i, ch.data, ch.volume & 0xFF, ch.volume >> 8, ch.timer, ch.pan);
    else if (ch.type == 2) setupNoise(i, ch.volume & 0xFF, ch.volume >> 8, ch.timer, ch.pan);
    return true;
}

void SndDrv::updateExChannel() { // SND_UpdateExChannel
    if (steps > stepsMax) stepsMax = steps; // (review 5: the budget is an iteration's, from here)
    steps = 0;
    for (uint32_t m = chLook; m; m &= m - 1) {
        int i = __builtin_ctz(m);
        SndDrvChannel &ch = st.ch[i];
        if (!ch.sync) continue;
        if ((ch.sync & (SNDS_STOP | SNDS_START)) && updateExStartStop(i)) continue;
        if (ch.sync & SNDS_TIMER) setChannelTimer(i, ch.timer);
        if (ch.sync & SNDS_VOLUME) setChannelVolume(i, ch.volume & 0xFF, ch.volume >> 8);
        if (ch.sync & SNDS_PAN) setChannelPan(i, ch.pan);
    }
    for (uint32_t m = chLook; m; m &= m - 1) {
        int i = __builtin_ctz(m);
        SndDrvChannel &ch = st.ch[i];
        if (!ch.sync) {
            if (!(ch.flags & SNDC_ACTIVE)) chLook &= (uint16_t)~(1u << i); // (idle: looked at again when allocated)
            continue;
        }
        if ((ch.sync & SNDS_START) && !st.quiet)
            port->ioWrite(CH_REG(i) + 3, 1, port->ioRead(CH_REG(i) + 3, 1) | 0x80u);
        ch.sync = 0;
    }
}

// The sequencer's ChannelCallback: a finished channel is free again; a dropped or finished one leaves its track's list
void SndDrv::chanCallback(int c, int status) {
    SndDrvChannel &ch = st.ch[c];
    uint8_t t = ch.cbTrack;
    if (status == CB_FINISH) {
        ch.prio = 0;
        ch.cbTrack = 0xFF; // SND_FreeExChannel
    }
    if (t >= 32) return;
    SndDrvTrack &trk = st.trk[t];
    if (trk.chHead == c) { trk.chHead = ch.next; return; }
    uint8_t cur = trk.chHead;
    for (int guard = 0; cur < 16 && guard < 16; guard++) {
        if (st.ch[cur].next == c) { st.ch[cur].next = ch.next; return; }
        cur = st.ch[cur].next;
    }
}

int SndDrv::allocExChannel(uint32_t mask, int prio, bool strong, uint8_t track) { // SND_AllocExChannel
    static const uint8_t shiftTab[4] = { 0, 1, 2, 4 };
    mask &= ~st.lockMask;
    if (!strong) mask &= ~st.weakLockMask;
    int best = -1;
    for (int i = 0; i < 16; i++) {
        int c = allocOrder[i];
        if (!(mask >> c & 1u)) continue;
        if (best < 0) { best = c; continue; }
        const SndDrvChannel &a = st.ch[best], &b = st.ch[c];
        if (b.prio > a.prio) continue;
        if (b.prio == a.prio) {
            uint32_t va = ((uint32_t)(a.volume & 0xFF) << 4) >> shiftTab[(a.volume >> 8) & 3];
            uint32_t vb = ((uint32_t)(b.volume & 0xFF) << 4) >> shiftTab[(b.volume >> 8) & 3];
            if (va <= vb) continue; // (the quieter one is taken; the first of equals)
        }
        best = c;
    }
    if (best < 0) return -1;
    SndDrvChannel &ch = st.ch[best];
    if (prio < ch.prio) return -1;
    if (ch.cbTrack != 0xFF) { chanCallback(best, CB_DROP); STAT(steal); }
    chLook |= (uint16_t)(1u << best);
    ch.sync = SNDS_STOP;
    ch.flags &= (uint8_t)~SNDC_ACTIVE;
    // InitAllocChannel
    ch.next = 0xFF;
    ch.cbTrack = track;
    ch.length = 0;
    ch.prio = (uint8_t)prio;
    ch.volume = 127;
    ch.flags = (uint8_t)((ch.flags & ~SNDC_START) | SNDC_AUTOSWEEP);
    ch.midiKey = 60;
    ch.rootKey = 60;
    ch.velocity = 127;
    ch.initPan = 0;
    ch.userDecay = 0;
    ch.userDecay2 = 0;
    ch.userPitch = 0;
    ch.userPan = 0;
    ch.panRange = 127;
    ch.sweepPitch = 0;
    ch.sweepLength = 0;
    ch.sweepCounter = 0;
    ch.envAttack = calcAttack(127);
    ch.envDecay = calcDecayCoeff(127);
    ch.envSustain = 127;
    ch.envRelease = calcDecayCoeff(127);
    ch.lfo.target = 0;
    ch.lfo.depth = 0;
    ch.lfo.range = 1;
    ch.lfo.speed = 16;
    ch.lfo.delay = 0;
    return best;
}

void SndDrv::startExChannel(SndDrvChannel &ch, int32_t length) { // StartExChannel
    ch.envAtten = -92544;
    ch.envStatus = 0;
    ch.length = length;
    ch.lfoCounter = 0;
    ch.lfoDelayCounter = 0;
    ch.flags |= SNDC_START | SNDC_ACTIVE;
    chLook |= (uint16_t)(1u << (&ch - st.ch));
}

// exChannelMain's rare parts (the common path: a started channel in sustain without sweep or modulation)
__attribute__((noinline)) void SndDrv::exChannelEnd(int i, bool stop) { // a finished or released channel lets go
    SndDrvChannel &ch = st.ch[i];
    if (stop) ch.sync = SNDS_STOP;
    if (ch.cbTrack != 0xFF) chanCallback(i, CB_FINISH);
    else ch.prio = 0;
    ch.volume = 0;
    ch.flags &= (uint8_t)~SNDC_ACTIVE;
}

__attribute__((noinline)) void SndDrv::exChannelEnvelope(SndDrvChannel &ch) { // ExChannelEnvelopeUpdate (periodic)
    switch (ch.envStatus) {
    case 0:
        ch.envAtten = -((-ch.envAtten * (int32_t)ch.envAttack) >> 8);
        if (ch.envAtten == 0) ch.envStatus = 1;
        break;
    case 1: {
        int32_t sustain = dbsq(ch.envSustain) * 128;
        ch.envAtten -= ch.envDecay;
        if (ch.envAtten <= sustain) { ch.envAtten = sustain; ch.envStatus = 2; }
        break;
    }
    case 3: ch.envAtten -= ch.envRelease; break;
    default: break;
    }
}

__attribute__((noinline)) int32_t SndDrv::exChannelSweep(SndDrvChannel &ch, bool periodic) { // ExChannelSweepUpdate
    int32_t v = sweepValue(ch.sweepPitch, ch.sweepLength, ch.sweepCounter);
    if (periodic && (ch.flags & SNDC_AUTOSWEEP)) ch.sweepCounter++;
    return v;
}

__attribute__((noinline)) int32_t SndDrv::exChannelLfo(const SndDrvChannel &ch) { // ExChannelLfoUpdate's value
    int64_t v = (int64_t)(sinIdx(ch.lfoCounter >> 8) * (int32_t)ch.lfo.depth * (int32_t)ch.lfo.range);
    if (v != 0) {
        if (ch.lfo.target == 1) v *= 60;
        else if (ch.lfo.target == 0 || ch.lfo.target == 2) v *= 64;
        v >>= 14;
    }
    return (int32_t)v;
}

void SndDrv::exChannelMain(bool periodic) { // SND_ExChannelMain
    for (uint32_t m = chLook; m; m &= m - 1) {
        int i = __builtin_ctz(m);
        SndDrvChannel &ch = st.ch[i];
        if (!(ch.flags & SNDC_ACTIVE)) continue;
        if (ch.flags & SNDC_START) {
            ch.sync |= SNDS_START;
            ch.flags &= (uint8_t)~SNDC_START;
        }
        else if (!port->chanActive(i, 0)) {
            exChannelEnd(i, false);
            continue;
        }
        int32_t vol = dbsq(ch.velocity), pitch = ((int32_t)ch.midiKey - (int32_t)ch.rootKey) * 64, pan = 0;
        if (periodic && ch.envStatus != 2) exChannelEnvelope(ch);
        vol += ch.envAtten >> 7;
        if (ch.sweepPitch != 0 && ch.sweepCounter < ch.sweepLength) pitch += exChannelSweep(ch, periodic);
        vol += ch.userDecay;
        vol += ch.userDecay2;
        pitch += ch.userPitch;
        int32_t lfo = ch.lfo.depth != 0 && ch.lfoDelayCounter >= ch.lfo.delay ? exChannelLfo(ch) : 0;
        if (periodic) { // SND_UpdateLfo
            if (ch.lfoDelayCounter < ch.lfo.delay) ch.lfoDelayCounter++;
            else {
                uint32_t tmp = ((uint32_t)ch.lfoCounter + ((uint32_t)ch.lfo.speed << 6)) >> 8;
                while (tmp >= 0x80u) tmp -= 0x80u;
                ch.lfoCounter = (uint16_t)(((ch.lfoCounter + ((uint32_t)ch.lfo.speed << 6)) & 0xFFu) | tmp << 8);
            }
        }
        switch (ch.lfo.target) {
        case 1: if (vol > -0x8000) vol += lfo; break;
        case 2: pan += lfo; break;
        case 0: pitch += lfo; break;
        default: break;
        }
        pan += ch.initPan;
        if (ch.panRange != 127) pan = (pan * (int32_t)ch.panRange + 0x40) >> 7;
        pan += ch.userPan;
        if (ch.envStatus == 3 && vol <= -723) {
            exChannelEnd(i, true);
            continue;
        }
        uint16_t v = calcChannelVolume(vol);
        uint16_t timer = calcTimer(ch.waveTimer, pitch);
        if (ch.type == 1) timer &= 0xFFFC;
        pan += 0x40;
        if (pan < 0) pan = 0;
        else if (pan > 127) pan = 127;
        if (v != ch.volume) { ch.volume = v; ch.sync |= SNDS_VOLUME; }
        if (timer != ch.timer) { ch.timer = timer; ch.sync |= SNDS_TIMER; }
        if ((uint8_t)pan != ch.pan) { ch.pan = (uint8_t)pan; ch.sync |= SNDS_PAN; }
    }
}

// SND_LockChannel / SND_StopUnlockedChannel's part for one channel
void SndDrv::dropChannel(int c) {
    SndDrvChannel &ch = st.ch[c];
    if (ch.cbTrack != 0xFF) chanCallback(c, CB_DROP);
    stopChannel(c, 0);
    ch.prio = 0;
    ch.cbTrack = 0xFF;
    ch.sync = 0;
    ch.flags &= (uint8_t)~SNDC_ACTIVE;
}

void SndDrv::stopSeqChannels() {
    for (int i = 0; i < 16; i++) {
        SndDrvChannel &ch = st.ch[i];
        if (!(ch.flags & SNDC_ACTIVE) && !ch.sync) continue;
        port->ioWrite(CH_REG(i), 4, port->ioRead(CH_REG(i), 4) & ~0x80000000u);
        ch.flags = 0;
        ch.sync = 0;
        ch.cbTrack = 0xFF;
        ch.prio = 0;
    }
}

void SndDrv::updateSharedWork() { // SND_UpdateSharedWork
    if (!st.work || st.quiet) return;
    uint16_t chans = (uint16_t)port->activeMask(1), caps = 0;
    if (port->capActive(0)) caps |= 1;
    if (port->capActive(1)) caps |= 2;
    port->wr16(st.work + 8, chans);
    port->wr16(st.work + 10, caps);
}

// ---------------------------------------------------------------- SND_bank.c
// SND_ReadInstData: the instrument's type and the address of its 10-byte SNDInstParam (wave[2], root key, attack,
// decay, sustain, release, pan). Bank: waveArcLink[4] at 0x18, instCount at 0x38, instOffset[] at 0x3C
bool SndDrv::readInst(uint32_t bank, int32_t program, int32_t key, uint8_t &type, uint32_t &param) {
    if (program < 0 || (uint32_t)program >= port->rd32(bank + 0x38)) return false;
    uint32_t ent = port->rd32(bank + 0x3Cu + (uint32_t)program * 4u), inst = bank + (ent >> 8);
    type = (uint8_t)ent;
    switch (type) {
    case 1: case 2: case 3: case 4: case 5:
        param = inst;
        return true;
    case 16: { // drum set: min key, max key, 12-byte entries
        int32_t lo = port->rd8(inst), hi = port->rd8(inst + 1);
        if (key < lo || key > hi) return false;
        uint32_t e = inst + 2u + (uint32_t)(key - lo) * 12u;
        type = port->rd8(e);
        param = e + 2;
        return true;
    }
    case 17: { // key split: 8 top keys, 12-byte entries
        uint32_t reg = 0;
        while (key > (int32_t)port->rd8(inst + reg)) {
            if (++reg >= 8) return false;
        }
        uint32_t e = inst + 8u + reg * 12u;
        type = port->rd8(e);
        param = e + 2;
        return true;
    }
    default:
        return false;
    }
}

// The wave of a PCM (1: GetWaveData, wave archive w1's entry w0) or direct PCM (4: the address w1:w0) instrument, 0: none
uint32_t SndDrv::waveOf(uint32_t bank, uint8_t type, uint32_t param) {
    uint32_t w0 = port->rd16(param), w1 = port->rd16(param + 2), wave = 0;
    if (type != 1) return w1 << 16 | w0;
    uint32_t arc = w1 < 4 ? port->rd32(bank + 0x18u + w1 * 8u) : 0;
    if (arc && w0 < port->rd32(arc + 0x38)) {
        wave = port->rd32(arc + 0x3Cu + w0 * 4u);
        if (wave && wave < 0x02000000u) wave += arc;
    }
    return wave;
}

bool SndDrv::noteOn(int c, int32_t key, int32_t velocity, int32_t length, uint32_t bank, uint8_t type, uint32_t param) {
    SndDrvChannel &ch = st.ch[c]; // SND_NoteOn
    uint32_t w0 = port->rd16(param);
    uint8_t release = port->rd8(param + 8);
    if (release == 0xFF) { length = -1; release = 0; }
    switch (type) {
    case 1: case 4: {
        uint32_t wave = waveOf(bank, type, param);
        if (!wave) return false;
        ch.type = 0; // SND_StartExChannelPcm
        ch.waveFormat = port->rd8(wave);
        ch.waveLoop = port->rd8(wave + 1);
        ch.waveRate = port->rd16(wave + 2);
        ch.waveTimer = port->rd16(wave + 4);
        ch.waveLoopStart = port->rd16(wave + 6);
        ch.waveLoopLen = port->rd32(wave + 8);
        ch.data = wave + 12;
        if (stats) { stats->waveFmt[ch.waveFormat & 3]++; if (ch.waveLoop) stats->waveLoop++; }
        if (!allowed(allow, SNDU_WAVE, ch.waveFormat)) { fail(SNDF_UNSEEN, SNDU_WAVE | ch.waveFormat); return false; }
        break;
    }
    case 2:
        if (c < 8 || c > 13) return false;
        ch.type = 1;
        ch.data = w0;
        ch.waveTimer = 8006;
        break;
    case 3:
        if (c < 14) return false;
        ch.type = 2;
        ch.waveTimer = 8006;
        break;
    default:
        return false;
    }
    startExChannel(ch, length);
    ch.midiKey = (uint8_t)key;
    ch.rootKey = port->rd8(param + 4);
    ch.velocity = (uint8_t)velocity;
    ch.envAttack = calcAttack(port->rd8(param + 5));
    ch.envDecay = calcDecayCoeff(port->rd8(param + 6));
    ch.envSustain = port->rd8(param + 7);
    ch.envRelease = calcDecayCoeff(release);
    ch.initPan = (int8_t)(port->rd8(param + 9) - 0x40);
    return true;
}

// ---------------------------------------------------------------- SND_seq.c
SndDrvTrack *SndDrv::playerTrack(SndDrvPlayer &p, int n) {
    if (n > 15 || p.tracks[n] >= 32) return nullptr;
    return &st.trk[p.tracks[n]];
}

int SndDrv::allocTrack() {
    for (int i = 0; i < 32; i++)
        if (!(st.trk[i].flags & SNDK_ACTIVE)) { st.trk[i].flags |= SNDK_ACTIVE; return i; }
    return -1;
}

void SndDrv::trackInit(SndDrvTrack &t) {
    t.base = 0;
    t.cur = 0;
    t.flags = (uint8_t)((t.flags & SNDK_ACTIVE) | SNDK_NOTEWAIT | SNDK_CMP);
    t.depth = 0;
    t.program = 0;
    t.priority = 64;
    t.volume = 127;
    t.expression = 127;
    t.extFader = 0;
    t.pan = 0;
    t.extPan = 0;
    t.pitchBend = 0;
    t.extPitch = 0;
    t.envAttack = t.envDecay = t.envSustain = t.envRelease = 255;
    t.panRange = 127;
    t.bendRange = 2;
    t.portaKey = 60;
    t.portaTime = 0;
    t.sweepPitch = 0;
    t.transpose = 0;
    t.channelMask = 0xFFFF;
    t.mod.target = 0;
    t.mod.depth = 0;
    t.mod.range = 1;
    t.mod.speed = 16;
    t.mod.delay = 0;
    t.wait = 0;
    t.chHead = 0xFF;
}

void SndDrv::playerInit(SndDrvPlayer &p, uint32_t bank) {
    p.flags &= (uint8_t)~SNDP_PAUSED;
    p.bank = bank;
    p.tempo = 120;
    p.tempoRatio = 256;
    p.tempoCounter = 240;
    p.volume = 127;
    p.extFader = 0;
    p.prio = 64;
    memset(p.tracks, 0xFF, sizeof(p.tracks));
    if (st.work && !st.quiet) {
        uint32_t w = st.work + 0x20u + (uint32_t)p.id * 0x24u;
        port->wr32(w + 0x20, 0);
        for (uint32_t i = 0; i < 16; i++) port->wr16(w + i * 2u, 0xFFFF);
    }
}

void SndDrv::trackUpdateChannel(SndDrvTrack &t, SndDrvPlayer &p, bool release) {
    if (t.chHead >= 16) return; // (no channel: nothing below has an effect)
    int32_t vol = dbsq(t.volume) + dbsq(t.expression) + dbsq(p.volume);
    int32_t fader = (int32_t)t.extFader + (int32_t)p.extFader;
    int32_t pitch = (((int32_t)t.pitchBend * ((int32_t)t.bendRange << 6)) >> 7) + t.extPitch;
    int32_t pan = t.pan;
    if (t.panRange != 127) pan = (pan * (int32_t)t.panRange + 0x40) >> 7;
    pan += t.extPan;
    if (vol < -0x8000) vol = -0x8000;
    if (fader < -0x8000) fader = -0x8000;
    if (pan < -128) pan = -128;
    else if (pan > 127) pan = 127;
    uint8_t c = t.chHead;
    for (int guard = 0; c < 16 && guard < 16; guard++, c = st.ch[c].next) {
        SndDrvChannel &ch = st.ch[c];
        ch.userDecay2 = (int16_t)fader;
        if (ch.envStatus == 3) continue;
        ch.userDecay = (int16_t)vol;
        ch.userPitch = (int16_t)pitch;
        ch.userPan = (int8_t)pan;
        ch.panRange = t.panRange;
        ch.lfo = t.mod;
        if (ch.length == 0 && release) { ch.prio = 1; ch.envStatus = 3; }
    }
}

void SndDrv::trackReleaseChannels(SndDrvPlayer &p, SndDrvTrack &t, int32_t release) {
    trackUpdateChannel(t, p, false);
    uint8_t c = t.chHead;
    for (int guard = 0; c < 16 && guard < 16; guard++, c = st.ch[c].next) {
        SndDrvChannel &ch = st.ch[c];
        if (!(ch.flags & SNDC_ACTIVE)) continue;
        if (release >= 0) ch.envRelease = calcDecayCoeff(release & 0xFF);
        ch.prio = 1;
        ch.envStatus = 3;
    }
}

void SndDrv::trackFreeChannels(SndDrvTrack &t) {
    uint8_t c = t.chHead;
    for (int guard = 0; c < 16 && guard < 16; guard++) {
        uint8_t n = st.ch[c].next;
        st.ch[c].cbTrack = 0xFF;
        c = n;
    }
    t.chHead = 0xFF;
}

void SndDrv::playerStopTrack(SndDrvPlayer &p, int n) {
    SndDrvTrack *t = playerTrack(p, n);
    if (!t) return;
    trackReleaseChannels(p, *t, -1);
    trackFreeChannels(*t);
    t->flags &= (uint8_t)~SNDK_ACTIVE;
    p.tracks[n] = 0xFF;
}

void SndDrv::playerStop(SndDrvPlayer &p) {
    for (int i = 0; i < 16; i++) playerStopTrack(p, i);
    p.flags &= (uint8_t)~SNDP_ACTIVE;
}

void SndDrv::trackPlayNote(SndDrvTrack &t, SndDrvPlayer &p, int32_t key, int32_t velocity, int32_t length) {
    int c = -1;
    // (integ/r2 review 13) the track's attack (0xD0, TRACK_PARAM) past 127 and not 0xFF ("the instrument's"): as noteOn
    if (t.envAttack > 127 && t.envAttack != 0xFF) { fail(SNDF_PARAM, t.cur); return; }
    if ((t.flags & SNDK_TIE) && t.chHead < 16) {
        c = t.chHead;
        st.ch[c].midiKey = (uint8_t)key;
        st.ch[c].velocity = (uint8_t)velocity;
        STAT(noteTie);
    }
    if (c < 0) {
        uint8_t type = 0;
        uint32_t param = 0, allowed;
        if (!readInst(p.bank, t.program, key, type, param)) { STAT(noInst); return; }
        if (stats) stats->inst[type <= 5 ? type : 0]++;
        if (!SndDrv::allowed(allow, SNDU_INST, type)) { fail(SNDF_UNSEEN, SNDU_INST | type); return; }
        // (integ/r2 review 6) strict mode refuses a wave format before a channel is taken (allocExChannel may stop
        // another note for it); noteOn's own check stays for the census
        if (allow && (type == 1 || type == 4)) {
            uint32_t wave = waveOf(p.bank, type, param);
            if (wave && !SndDrv::allowed(allow, SNDU_WAVE, port->rd8(wave))) { fail(SNDF_UNSEEN, SNDU_WAVE | port->rd8(wave)); return; }
        }
        // (integ/r2 review 13) an instrument's attack past 127: the real driver's SND_SetExChannelAttack reads
        // sAttackCoeffTable[127 - attack], before the table (whatever its link put there): the real driver's turn
        if (port->rd8(param + 5) > 127) { fail(SNDF_PARAM, param + 5); return; }
        if (type == 1 || type == 4) allowed = 0xFFFF;
        else if (type == 2) allowed = 0x3F00;
        else if (type == 3) allowed = 0xC000;
        else return;
        allowed &= t.channelMask;
        c = allocExChannel(allowed, (int)p.prio + (int)t.priority, (t.flags & SNDK_CHMASK) != 0,
                           (uint8_t)(&t - st.trk));
        if (c < 0) { STAT(allocFail); return; }
        if (!noteOn(c, key, velocity, (t.flags & SNDK_TIE) ? -1 : length, p.bank, type, param)) {
            st.ch[c].prio = 0;
            st.ch[c].cbTrack = 0xFF;
            return;
        }
        st.ch[c].next = t.chHead;
        t.chHead = (uint8_t)c;
        STAT(noteOn);
        if (stats && t.mod.depth && t.mod.target < 3) stats->lfo[t.mod.target]++;
    }
    SndDrvChannel &ch = st.ch[c];
    if (t.envAttack != 0xFF) ch.envAttack = calcAttack(t.envAttack);
    if (t.envDecay != 0xFF) ch.envDecay = calcDecayCoeff(t.envDecay);
    if (t.envSustain != 0xFF) ch.envSustain = t.envSustain;
    if (t.envRelease != 0xFF) ch.envRelease = calcDecayCoeff(t.envRelease);
    if (stats && (t.envAttack & t.envDecay & t.envSustain & t.envRelease) != 0xFF) stats->envTrack++;
    ch.sweepPitch = t.sweepPitch;
    if (t.flags & SNDK_PORTA) { ch.sweepPitch = (int16_t)(ch.sweepPitch + (((int32_t)t.portaKey - key) << 6)); STAT(porta); }
    if (stats && t.sweepPitch) stats->sweep++;
    if (t.portaTime == 0) {
        ch.sweepLength = length;
        ch.flags &= (uint8_t)~SNDC_AUTOSWEEP;
    }
    else {
        int32_t swp = (int32_t)t.portaTime * (int32_t)t.portaTime;
        swp *= ch.sweepPitch < 0 ? -ch.sweepPitch : ch.sweepPitch;
        ch.sweepLength = swp >> 11;
    }
    ch.sweepCounter = 0;
}

uint32_t SndDrv::varAddr(const SndDrvPlayer &p, uint32_t v) const { // PlayerGetVariablePointer
    if (!st.work || v >= 32) return 0;
    return v < 16 ? st.work + 0x20u + (uint32_t)p.id * 0x24u + v * 2u : st.work + 0x260u + (v - 16u) * 2u;
}

int32_t SndDrv::parseValue(SndDrvTrack &t, SndDrvPlayer &p, int type) { // TrackParseValue
    switch (type) {
    case ARG_U8: return port->rd8(t.cur++);
    case ARG_S16: { uint32_t v = port->rd8(t.cur); v |= (uint32_t)port->rd8(t.cur + 1) << 8; t.cur += 2; return (int32_t)v; }
    case ARG_VLV: {
        uint32_t v = 0, b;
        int guard = 0;
        do { b = port->rd8(t.cur++); v = v << 7 | (b & 0x7Fu); } while ((b & 0x80u) && ++guard < 8);
        return (int32_t)v;
    }
    case ARG_VAR: {
        uint32_t a = varAddr(p, port->rd8(t.cur++));
        STAT(varArg);
        return a ? (int32_t)(int16_t)port->rd16(a) : 0;
    }
    default: { // ARG_RANDOM: s16 low, s16 high
        int32_t lo = (int16_t)(port->rd8(t.cur) | port->rd8(t.cur + 1) << 8);
        int32_t hi = (int16_t)(port->rd8(t.cur + 2) | port->rd8(t.cur + 3) << 8);
        t.cur += 4;
        STAT(randArg);
        return (((int32_t)calcRandom() * (hi - lo + 1)) >> 16) + lo;
    }
    }
}

// TrackStepTicks: one tick of a track; -1 at its end
int SndDrv::trackStep(SndDrvTrack &t, SndDrvPlayer &p, bool play) {
    uint8_t c = t.chHead;
    for (int guard = 0; c < 16 && guard < 16; guard++, c = st.ch[c].next) {
        SndDrvChannel &ch = st.ch[c];
        if (ch.length > 0) ch.length--;
        if (!(ch.flags & SNDC_AUTOSWEEP) && ch.sweepCounter < ch.sweepLength) ch.sweepCounter++;
    }
    if (t.flags & SNDK_FINWAIT) {
        if (t.chHead < 16) return 0;
        t.flags &= (uint8_t)~SNDK_FINWAIT;
    }
    if (t.wait > 0 && --t.wait > 0) return 0;
    for (int guard = 0; t.wait == 0 && !(t.flags & SNDK_FINWAIT); guard++) {
        // (integ/r2 review 6) a refusal met in the last byte (a note's instrument, wave or attack): nothing more runs
        if (st.fail) return -1;
        // (a loop that never waits: the real driver hangs; review 5: one budget for the whole iteration as well)
        if (guard >= 4096 || ++steps > k_step_budget) { fail(SNDF_SEQ, t.cur); return -1; }
        bool special = false, run = true;
        int type = ARG_U8;
        uint32_t at = t.cur;
        uint8_t cmd = port->rd8(t.cur++);
        uint32_t pfx = 0; // the prefixes met: bit 0 a0, 1 a1, 2 a2 (SndDrvAllow::prefix)
        if (cmd == 0xA2) { cmd = port->rd8(t.cur++); run = (t.flags & SNDK_CMP) != 0; pfx |= 4; }
        if (cmd == 0xA0) { cmd = port->rd8(t.cur++); type = ARG_RANDOM; special = true; pfx |= 1; }
        if (cmd == 0xA1) { cmd = port->rd8(t.cur++); type = ARG_VAR; special = true; pfx |= 2; }
        if (stats) for (int i = 0; i < 3; i++) stats->prefix[i] += pfx >> i & 1u;
        if (pfx && allow && (pfx & ~(uint32_t)allow->prefix)) { // strict mode: refused before its byte runs
            uint32_t bad = pfx & ~(uint32_t)allow->prefix;
            fail(SNDF_UNSEEN, SNDU_PREFIX | (bad & 1 ? 0xA0u : bad & 2 ? 0xA1u : 0xA2u));
            return -1;
        }
        if (stats) { stats->op[cmd]++; if (!run) stats->skipCond++; }
        // strict mode: a byte the gate never compared is refused before it runs (an unimplemented one fails below)
        if (!allowed(allow, SNDU_OP, cmd) && allowed(&k_all, SNDU_OP, cmd)) { fail(SNDF_UNSEEN, SNDU_OP | cmd); return -1; }
        if (!(cmd & 0x80)) { // a note: velocity, length
            int32_t velocity = port->rd8(t.cur++);
            int32_t length = parseValue(t, p, special ? type : ARG_VLV);
            int32_t key = (int32_t)cmd + t.transpose;
            if (!run) continue;
            if (key < 0) key = 0;
            else if (key > 127) key = 127;
            if (!(t.flags & SNDK_MUTED) && play) trackPlayNote(t, p, key, velocity, length > 0 ? length : -1);
            t.portaKey = (uint8_t)key;
            if (t.flags & SNDK_NOTEWAIT) {
                t.wait = length;
                if (length == 0) t.flags |= SNDK_FINWAIT;
            }
            continue;
        }
        switch (cmd & 0xF0) {
        case 0x80: {
            if (cmd > 0x81) { fail(SNDF_SEQ, at); return -1; }
            int32_t par = parseValue(t, p, special ? type : ARG_VLV);
            if (!run) break;
            if (cmd == 0x80) t.wait = par;
            else if (par < 0x10000) t.program = (uint16_t)par;
            break;
        }
        case 0x90: {
            if (cmd == 0x93) { // open track: number, offset
                uint32_t no = port->rd8(t.cur);
                uint32_t off = port->rd8(t.cur + 1) | (uint32_t)port->rd8(t.cur + 2) << 8 | (uint32_t)port->rd8(t.cur + 3) << 16;
                t.cur += 4;
                if (!run) break;
                SndDrvTrack *n = playerTrack(p, (int)no);
                if (n && n != &t) {
                    trackReleaseChannels(p, *n, -1); // TrackStop
                    trackFreeChannels(*n);
                    n->base = t.base;
                    n->cur = t.base + off;
                }
            }
            else if (cmd == 0x94 || cmd == 0x95) { // jump, call
                uint32_t off = port->rd8(t.cur) | (uint32_t)port->rd8(t.cur + 1) << 8 | (uint32_t)port->rd8(t.cur + 2) << 16;
                t.cur += 3;
                if (!run) break;
                if (cmd == 0x95) {
                    if (t.depth > 3) { fail(SNDF_SEQ, at); return -1; } // (review 1: as 0xFC)
                    if (t.depth >= 3) break;
                    t.stack[t.depth++] = t.cur;
                }
                t.cur = t.base + off;
            }
            else { fail(SNDF_SEQ, at); return -1; }
            break;
        }
        case 0xC0: case 0xD0: {
            if (cmd > 0xD6) { fail(SNDF_SEQ, at); return -1; }
            int32_t par = parseValue(t, p, special ? type : ARG_U8);
            if (!run) break;
            switch (cmd) {
            case 0xC0: t.pan = (int8_t)(par - 0x40); break;
            case 0xC1: t.volume = (uint8_t)par; break;
            case 0xC2: p.volume = (uint8_t)par; break;
            case 0xC3: t.transpose = (int8_t)par; break;
            case 0xC4: t.pitchBend = (int8_t)par; break;
            case 0xC5: t.bendRange = (uint8_t)par; break;
            case 0xC6: t.priority = (uint8_t)par; break;
            case 0xC7: t.flags = (uint8_t)((par & 1) ? t.flags | SNDK_NOTEWAIT : t.flags & ~SNDK_NOTEWAIT); break;
            case 0xC8:
                t.flags = (uint8_t)((par & 1) ? t.flags | SNDK_TIE : t.flags & ~SNDK_TIE);
                trackReleaseChannels(p, t, -1);
                trackFreeChannels(t);
                break;
            case 0xC9: t.portaKey = (uint8_t)(par + t.transpose); t.flags |= SNDK_PORTA; break;
            case 0xCA: t.mod.depth = (uint8_t)par; break;
            case 0xCB: t.mod.speed = (uint8_t)par; break;
            case 0xCC: t.mod.target = (uint8_t)par; break;
            case 0xCD: t.mod.range = (uint8_t)par; break;
            case 0xCE: t.flags = (uint8_t)((par & 1) ? t.flags | SNDK_PORTA : t.flags & ~SNDK_PORTA); break;
            case 0xCF: t.portaTime = (uint8_t)par; break;
            case 0xD0: t.envAttack = (uint8_t)par; break;
            case 0xD1: t.envDecay = (uint8_t)par; break;
            case 0xD2: t.envSustain = (uint8_t)par; break;
            case 0xD3: t.envRelease = (uint8_t)par; break;
            case 0xD4:
                if (t.depth < 3) { t.stack[t.depth] = t.cur; t.loopCount[t.depth] = (uint8_t)par; t.depth++; }
                break;
            case 0xD5: t.expression = (uint8_t)par; break;
            default: break; // 0xD6: print a variable (debug output only)
            }
            break;
        }
        case 0xE0: {
            if (cmd != 0xE0 && cmd != 0xE1 && cmd != 0xE3) { fail(SNDF_SEQ, at); return -1; }
            int32_t par = (int16_t)parseValue(t, p, special ? type : ARG_S16);
            if (!run) break;
            if (cmd == 0xE3) t.sweepPitch = (int16_t)par;
            else if (cmd == 0xE1) p.tempo = (uint16_t)par;
            else t.mod.delay = (uint16_t)par;
            break;
        }
        case 0xB0: {
            if (cmd == 0xB7 || cmd > 0xBD) { fail(SNDF_SEQ, at); return -1; }
            uint32_t va = varAddr(p, port->rd8(t.cur++));
            int32_t par = (int16_t)parseValue(t, p, special ? type : ARG_S16);
            if (!run || !va) break;
            int32_t x = (int16_t)port->rd16(va);
            bool store = true;
            switch (cmd) {
            case 0xB0: x = par; break;
            case 0xB1: x += par; break;
            case 0xB2: x -= par; break;
            case 0xB3: x *= par; break;
            case 0xB4: if (par != 0) x /= par; break;
            case 0xB5: x = par >= 0 ? (int32_t)((uint32_t)x << (par & 31)) : x >> ((-par) & 31); break;
            case 0xB6: {
                bool neg = par < 0;
                if (neg) par = (int16_t)-par;
                int32_t r = ((int32_t)calcRandom() * (par + 1)) >> 16;
                x = neg ? -r : r;
                break;
            }
            default: {
                bool r = cmd == 0xB8 ? x == par : cmd == 0xB9 ? x >= par : cmd == 0xBA ? x > par :
                         cmd == 0xBB ? x <= par : cmd == 0xBC ? x < par : x != par;
                t.flags = (uint8_t)(r ? t.flags | SNDK_CMP : t.flags & ~SNDK_CMP);
                store = false;
                break;
            }
            }
            if (store && !st.quiet) port->wr16(va, (uint16_t)x);
            break;
        }
        case 0xF0: {
            if (cmd < 0xFC || cmd == 0xFE) { fail(SNDF_SEQ, at); return -1; }
            if (!run) break;
            if (t.depth > 3) { fail(SNDF_SEQ, at); return -1; } // (review 1: never, TRACK_PARAM stops below the stack)
            if (cmd == 0xFC) { // loop end
                if (t.depth) {
                    uint8_t n = t.loopCount[t.depth - 1];
                    if (n != 0 && --n == 0) { t.depth--; break; }
                    t.loopCount[t.depth - 1] = n;
                    t.cur = t.stack[t.depth - 1];
                }
            }
            else if (cmd == 0xFD) { // return
                if (t.depth) t.cur = t.stack[--t.depth];
            }
            else return -1; // 0xFF: the track's end
            break;
        }
        default: // 0xA3-0xAF
            fail(SNDF_SEQ, at);
            return -1;
        }
    }
    return 0;
}

bool SndDrv::playerStep(SndDrvPlayer &p, bool play) { // PlayerStepTicks: true when no track plays on
    bool playing = false;
    if (++steps > k_step_budget) { fail(SNDF_SEQ, p.id); return false; } // (review 5: a tick costs a step)
    for (int i = 0; i < 16; i++) {
        SndDrvTrack *t = playerTrack(p, i);
        if (!t || !t->cur) continue;
        int r = trackStep(*t, p, play);
        // a refusal (or a byte with no case): this tick ends here. The tracks before this one have stepped and this
        // one's cursor is past the refused byte; nothing reads them again: the handoff (SndHle::toSilent) restarts
        // every player from the sequence START_SEQ / PREPARE_SEQ gave (Arm7SndState::seqAddr)
        if (st.fail) return false;
        if (r) playerStopTrack(p, i);
        else playing = true;
    }
    STAT(seqTicks);
    return !playing;
}

void SndDrv::playerSeqMain(SndDrvPlayer &p) {
    uint32_t ticks = 0, i;
    while (p.tempoCounter >= 240) { p.tempoCounter = (uint16_t)(p.tempoCounter - 240); ticks++; }
    for (i = 0; i < ticks && !st.fail; i++)
        if (playerStep(p, true)) { playerStop(p); break; }
    if (st.work) {
        uint32_t a = st.work + 0x20u + (uint32_t)p.id * 0x24u + 0x20u;
        port->wr32(a, port->rd32(a) + i);
    }
    p.tempoCounter = (uint16_t)(p.tempoCounter + (((uint32_t)p.tempo * p.tempoRatio) >> 8));
}

void SndDrv::seqMain(bool periodic) { // SND_SeqMain
    uint32_t status = 0;
    for (uint32_t m = plyLook; m; m &= m - 1) {
        int i = __builtin_ctz(m);
        SndDrvPlayer &p = st.ply[i];
        if (!(p.flags & SNDP_ACTIVE)) { plyLook &= (uint16_t)~(1u << i); continue; }
        if (p.flags & SNDP_PREPARED) {
            if (periodic && !(p.flags & SNDP_PAUSED)) playerSeqMain(p);
            for (int k = 0; k < 16; k++) // PlayerUpdateChannel
                if (p.tracks[k] < 32) trackUpdateChannel(st.trk[p.tracks[k]], p, true);
        }
        if (p.flags & SNDP_ACTIVE) status |= 1u << i;
    }
    if (st.work) port->wr32(st.work + 4, status);
    if (stats) { if (periodic) stats->iterPeriodic++; else stats->iterWake++; }
}

void SndDrv::prepareSeq(uint32_t player, uint32_t seq, uint32_t offset, uint32_t bank) { // SND_PrepareSeq
    SndDrvPlayer &p = st.ply[player & 15];
    if (p.flags & SNDP_ACTIVE) playerStop(p);
    playerInit(p, bank);
    int ti = allocTrack();
    if (ti < 0) return;
    SndDrvTrack &t = st.trk[ti];
    trackInit(t);
    t.base = seq;
    t.cur = seq + offset;
    p.tracks[0] = (uint8_t)ti;
    if (port->rd8(t.cur) == 0xFE) { // the tracks the sequence uses
        uint32_t mask = port->rd8(t.cur + 1) | (uint32_t)port->rd8(t.cur + 2) << 8;
        t.cur += 3;
        int i = 1;
        for (mask >>= 1; mask; mask >>= 1, i++) {
            if (!(mask & 1)) continue;
            int n = allocTrack();
            if (n < 0) break;
            trackInit(st.trk[n]);
            p.tracks[i] = (uint8_t)n;
        }
    }
    p.flags = (uint8_t)((p.flags | SNDP_ACTIVE) & ~SNDP_PREPARED);
    plyLook |= (uint16_t)(1u << (player & 15));
    if (st.work && !st.quiet) port->wr32(st.work + 4, port->rd32(st.work + 4) | 1u << (player & 15));
}

void SndDrv::stopSeq(uint32_t player) {
    SndDrvPlayer &p = st.ply[player & 15];
    if (!(p.flags & SNDP_ACTIVE)) return;
    playerStop(p);
    if (st.work && !st.quiet) port->wr32(st.work + 4, port->rd32(st.work + 4) & ~(1u << (player & 15)));
}

// ---------------------------------------------------------------- SND_command.c
void SndDrv::command(uint32_t id, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    if (stats) stats->cmd[id < 34 ? id : 34 + (id % 6)]++;
    if (!allowed(allow, SNDU_CMD, id) && allowed(&k_all, SNDU_CMD, id)) { fail(SNDF_UNSEEN, SNDU_CMD | id); return; }
    switch (id) {
    case 0: prepareSeq(a0, a1, a2, a3); st.ply[a0 & 15].flags |= SNDP_PREPARED; break; // START_SEQ
    case 1: stopSeq(a0); break;
    case 2: prepareSeq(a0, a1, a2, a3); break;
    case 3: st.ply[a0 & 15].flags |= SNDP_PREPARED; break;
    case 4: { // PAUSE_SEQ
        SndDrvPlayer &p = st.ply[a0 & 15];
        p.flags = (uint8_t)(a1 ? p.flags | SNDP_PAUSED : p.flags & ~SNDP_PAUSED);
        if (a1)
            for (int i = 0; i < 16; i++) {
                SndDrvTrack *t = playerTrack(p, i);
                if (t) { trackReleaseChannels(p, *t, 127); trackFreeChannels(*t); }
            }
        break;
    }
    case 5: { // SKIP_SEQ: player, ticks
        SndDrvPlayer &p = st.ply[a0 & 15];
        if (a1 > k_step_budget) { fail(SNDF_PARAM, a1); break; } // (review 5: more ticks than an iteration's budget)
        for (int i = 0; i < 16; i++) {
            SndDrvTrack *t = playerTrack(p, i);
            if (t) { trackReleaseChannels(p, *t, 127); trackFreeChannels(*t); }
        }
        uint32_t i;
        for (i = 0; i < a1 && !st.fail; i++)
            if (playerStep(p, false)) { playerStop(p); break; }
        if (!st.quiet) port->intervalRestart();
        if (st.work && !st.quiet) {
            uint32_t a = st.work + 0x20u + (uint32_t)p.id * 0x24u + 0x20u;
            port->wr32(a, port->rd32(a) + i);
        }
        break;
    }
    case 6: { // PLAYER_PARAM: player, offset, value, size
        // (integ/r2 review 7: no wrap-around in the check)
        if ((a3 != 1 && a3 != 2 && a3 != 4) || a1 >= sizeof(SndDrvPlayer) || a3 > sizeof(SndDrvPlayer) - a1) { fail(SNDF_PARAM, a1); break; }
        memcpy((uint8_t *)&st.ply[a0 & 15] + a1, &a2, a3);
        break;
    }
    case 7: { // TRACK_PARAM: player | size << 24, track mask, offset, value
        uint32_t size = a0 >> 24;
        SndDrvPlayer &p = st.ply[a0 & 15];
        // (integ/r2 review 1, 7) only the fields before the call stack: stack, loopCount and depth are the sequencer's
        // own (a depth past 3 indexed loopCount and stack out of bounds); no wrap-around in the check
        const uint32_t lim = (uint32_t)offsetof(SndDrvTrack, stack);
        if ((size != 1 && size != 2 && size != 4) || a2 >= lim || size > lim - a2) { fail(SNDF_PARAM, a2); break; }
        for (int i = 0; i < 16; i++) {
            SndDrvTrack *t = (a1 >> i & 1u) ? playerTrack(p, i) : nullptr;
            if (t) memcpy((uint8_t *)t + a2, &a3, size);
        }
        break;
    }
    case 8: { // MUTE_TRACK: player, track mask, mode
        SndDrvPlayer &p = st.ply[a0 & 15];
        for (int i = 0; i < 16; i++) {
            SndDrvTrack *t = (a1 >> i & 1u) ? playerTrack(p, i) : nullptr;
            if (!t) continue;
            if (a2 == 0) t->flags &= (uint8_t)~SNDK_MUTED;
            else if (a2 <= 3) {
                t->flags |= SNDK_MUTED;
                if (a2 == 2) trackReleaseChannels(p, *t, -1);
                else if (a2 == 3) { trackReleaseChannels(p, *t, 127); trackFreeChannels(*t); }
            }
        }
        break;
    }
    case 9: { // ALLOCATABLE_CHANNEL: player, track mask, channel mask
        SndDrvPlayer &p = st.ply[a0 & 15];
        for (int i = 0; i < 16; i++) {
            SndDrvTrack *t = (a1 >> i & 1u) ? playerTrack(p, i) : nullptr;
            if (t) { t->channelMask = (uint16_t)a2; t->flags |= SNDK_CHMASK; }
        }
        break;
    }
    case 10: if (st.work && !st.quiet) port->wr16(st.work + 0x20u + (a0 & 15u) * 0x24u + (a1 & 15u) * 2u, (uint16_t)a2); break;
    case 11: if (st.work && !st.quiet) port->wr16(st.work + 0x260u + (a0 & 15u) * 2u, (uint16_t)a1); break;
    case 12: { // START_TIMER: channels, capture units, alarms
        if (!st.quiet) {
            for (int i = 0; i < 16; i++)
                if (a0 >> i & 1u) port->ioWrite(CH_REG(i) + 3, 1, port->ioRead(CH_REG(i) + 3, 1) | 0x80u);
            if (a1 & 1u) {
                if (a1 & 2u) port->ioWrite(0x04000508u, 2, port->ioRead(0x04000508u, 2) | 0x8080u);
                else port->ioWrite(0x04000508u, 1, port->ioRead(0x04000508u, 1) | 0x80u);
            }
            else if (a1 & 2u) port->ioWrite(0x04000509u, 1, port->ioRead(0x04000509u, 1) | 0x80u);
        }
        for (int i = 0; i < 8; i++) {
            if (!(a2 >> i & 1u)) continue;
            SndDrvAlarm &al = st.alarm[i];
            if (al.enable && !st.quiet) port->alarmStop(i);
            if (!st.quiet) port->alarmStart(i, al.tick, al.period, al.id);
            al.enable = 1;
        }
        updateSharedWork();
        break;
    }
    case 13: { // STOP_TIMER: channels, capture units, alarms, hold
        for (int i = 0; i < 8; i++) {
            SndDrvAlarm &al = st.alarm[i];
            if (!(a2 >> i & 1u) || !al.enable) continue;
            if (!st.quiet) port->alarmStop(i);
            al.id++;
            al.enable = 0;
        }
        for (int i = 0; i < 16; i++)
            if (a0 >> i & 1u) stopChannel(i, a3);
        if (a1 & 1u) iow(0x04000508u, 1, 0);
        if (a1 & 2u) iow(0x04000509u, 1, 0);
        updateSharedWork();
        break;
    }
    case 14: // SETUP_CHANNEL_PCM
        if (stats) { stats->setupFmt[(a3 >> 24) & 3u]++; stats->setupLoop[(a3 >> 26) & 3u]++; }
        if (uint32_t why = setupRefused(a3)) { fail(SNDF_UNSEEN, why); return; } // (integ/r3: strict mode)
        setupPcm((int)(a0 & 15u), a1 & 0x07FFFFFFu, (a3 >> 24) & 3u, (a3 >> 26) & 3u, a3 & 0xFFFFu, a2 & 0x3FFFFFu,
                 (int32_t)((a2 >> 24) & 0x7Fu), (a2 >> 22) & 3u, a0 >> 16, (int32_t)((a3 >> 16) & 0x7Fu));
        break;
    case 15: // SETUP_CHANNEL_PSG
        if (stats) stats->setupDuty[a3 < 8 ? a3 : 8]++;
        setupPsg((int)(a0 & 15u), a3, (int32_t)(a1 & 0x7Fu), (a1 >> 8) & 3u, (a2 >> 8) & 0xFFFFu, (int32_t)(a2 & 0x7Fu));
        break;
    case 16: // SETUP_CHANNEL_NOISE
        setupNoise((int)(a0 & 15u), (int32_t)(a1 & 0x7Fu), (a1 >> 8) & 3u, (a2 >> 8) & 0xFFFFu, (int32_t)(a2 & 0x7Fu));
        break;
    case 17: { // SETUP_CAPTURE: buffer, length, unit << 31 | format << 30 | loop << 29 | in << 28 | out << 27
        uint32_t unit = a2 >> 31, format = (a2 >> 30) & 1u, loop = (a2 >> 29) & 1u, in = (a2 >> 28) & 1u, out = (a2 >> 27) & 1u;
        iow(0x04000508u + unit, 1, format << 3 | (loop ? 0u : 1u) << 2 | in << 1 | out);
        iow(0x04000510u + unit * 8u, 4, a0);
        iow(0x04000514u + unit * 8u, 2, (uint16_t)a1);
        break;
    }
    case 18: { // SETUP_ALARM: alarm, tick, period, id
        SndDrvAlarm &al = st.alarm[a0 & 7];
        if (al.enable) { if (!st.quiet) port->alarmStop((int)(a0 & 7)); al.enable = 0; }
        al.tick = a1;
        al.period = a2;
        al.id = (uint8_t)a3;
        break;
    }
    case 19: for (int i = 0; i < 16; i++) if (a0 >> i & 1u) setChannelTimer(i, a1); break;
    case 20: for (int i = 0; i < 16; i++) if (a0 >> i & 1u) setChannelVolume(i, (int32_t)a1, a2); break;
    case 21: for (int i = 0; i < 16; i++) if (a0 >> i & 1u) setChannelPan(i, (int32_t)a1); break;
    case 22: // SURROUND_DECAY
        st.surroundDecay = (int32_t)a0;
        if (!st.quiet)
            for (int i = 0; i < 16; i++)
                if (0xFFF5u >> i & 1u)
                    port->ioWrite(CH_REG(i), 1, (uint8_t)surround(st.orgVol[i], (int32_t)port->ioRead(CH_REG(i) + 2, 1), st.surroundDecay));
        break;
    case 23: iow(0x04000500u, 1, (uint8_t)a0); break; // MASTER_VOLUME
    case 24: // MASTER_PAN
        st.masterPan = (int32_t)a0;
        for (int i = 0; i < 16; i++) iow(CH_REG(i) + 2, 1, st.masterPan >= 0 ? (uint8_t)st.masterPan : st.orgPan[i]);
        break;
    case 25: // OUTPUT_SELECTOR: left, right, channel 1, channel 3
        if (!st.quiet) {
            uint32_t on = (port->ioRead(0x04000501u, 1) & 0x80u) ? 1u : 0u;
            port->ioWrite(0x04000501u, 1, (uint8_t)(on << 7 | a3 << 5 | a2 << 4 | a1 << 2 | a0));
        }
        break;
    case 26: // LOCK_CHANNEL: mask, flags
        for (int i = 0; i < 16; i++)
            if ((a0 >> i & 1u) && !(st.lockMask >> i & 1u)) dropChannel(i);
        if (a1 & 1u) st.weakLockMask |= a0;
        else st.lockMask |= a0;
        break;
    case 27:
        if (a1 & 1u) st.weakLockMask &= ~a0;
        else st.lockMask &= ~a0;
        break;
    case 28: // STOP_UNLOCKED_CHANNEL
        for (int i = 0; i < 16; i++)
            if ((a0 >> i & 1u) && !(st.lockMask >> i & 1u)) dropChannel(i);
        break;
    case 29: // SHARED_WORK (integ/r2 review 2: only where the silent HLE takes it too, hle_arm7.cpp case 29; SndHle
        // then moves Arm7SndState::work along)
        if (a0 < 0x02000000u || a0 > 0x02400000u - 0x280u || (a0 & 3u)) { fail(SNDF_PARAM, a0); break; }
        st.work = a0;
        break;
    case 30: // INVALIDATE_SEQ: start, end
        for (int i = 0; i < 16; i++) {
            SndDrvPlayer &p = st.ply[i];
            if (!(p.flags & SNDP_ACTIVE)) continue;
            for (int k = 0; k < 16; k++) {
                SndDrvTrack *t = playerTrack(p, k);
                if (t && a0 <= t->cur && t->cur <= a1) { playerStop(p); break; }
            }
        }
        break;
    case 31: // INVALIDATE_BANK
        for (int i = 0; i < 16; i++) {
            SndDrvPlayer &p = st.ply[i];
            if ((p.flags & SNDP_ACTIVE) && a0 <= p.bank && p.bank <= a1) playerStop(p);
        }
        break;
    case 32: // INVALIDATE_WAVE
        for (int i = 0; i < 16; i++) {
            SndDrvChannel &ch = st.ch[i];
            if ((ch.flags & SNDC_ACTIVE) && ch.type == 0 && a0 <= ch.data && ch.data <= a1) {
                ch.flags &= (uint8_t)~SNDC_START;
                stopChannel(i, 0);
            }
        }
        break;
    case 33: driverInfo(a0); break; // READ_DRIVER_INFO (sound/r4)
    default: // anything newer: the real driver's to answer
        fail(SNDF_CMD, id);
        break;
    }
}

// (sound/r4) SNDi_Work as the real driver holds it (snd_drv.h SndDrvInfo; the layout is the one sndInfoScan checks in
// the game's code). SNDExChannel (0x54): myNo, type, env_status, flags (active, start, auto_sweep, sync_flag:5),
// pan_range, original_key, user_decay2, key, velocity, init_pan, user_pan, user_decay, user_pitch, env_decay,
// sweep_counter, sweep_length, attack, sustain, decay, release, prio, pan, volume, timer, SNDLfo (SNDLfoParam,
// delay_counter, counter), sweep_pitch, length, SNDWaveParam, data, callback, callback_data, nextLink: the callback
// and its data are the sequencer's (the track in SNDi_Work) while a note holds the channel, NULL once it is freed;
// nextLink keeps its last value, as SndDrvChannel::next does. SNDPlayer and SNDTrack are SndDrvPlayer / SndDrvTrack
// byte for byte but the track's channel_list (+0x3C), a pointer there. SNDAlarm (0x40): enable, id, tick and period
// (u64), then the ARM7 OS's OSAlarm (+0x14), read from the real SNDi_Work (port->rd32).
static inline void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void put32(uint8_t *p, uint32_t v) { for (int k = 0; k < 4; k++) p[k] = (uint8_t)(v >> (8 * k)); }

void SndDrv::chImage(int i, uint32_t *out) const {
    const SndDrvChannel &c = st.ch[i];
    uint8_t *p = (uint8_t *)out;
    p[0] = (uint8_t)i;
    p[1] = c.type;
    p[2] = c.envStatus;
    p[3] = (uint8_t)((c.flags & 7u) | (uint32_t)c.sync << 3);
    p[4] = c.panRange;
    p[5] = c.rootKey;
    put16(p + 6, (uint16_t)c.userDecay2);
    p[8] = c.midiKey;
    p[9] = c.velocity;
    p[10] = (uint8_t)c.initPan;
    p[11] = (uint8_t)c.userPan;
    put16(p + 12, (uint16_t)c.userDecay);
    put16(p + 14, (uint16_t)c.userPitch);
    put32(p + 16, (uint32_t)c.envAtten);
    put32(p + 20, (uint32_t)c.sweepCounter);
    put32(p + 24, (uint32_t)c.sweepLength);
    p[28] = c.envAttack;
    p[29] = c.envSustain;
    put16(p + 30, c.envDecay);
    put16(p + 32, c.envRelease);
    p[34] = c.prio;
    p[35] = c.pan;
    put16(p + 36, c.volume);
    put16(p + 38, c.timer);
    p[40] = c.lfo.target;
    p[41] = c.lfo.speed;
    p[42] = c.lfo.depth;
    p[43] = c.lfo.range;
    put16(p + 44, c.lfo.delay);
    put16(p + 46, c.lfoDelayCounter);
    put16(p + 48, c.lfoCounter);
    put16(p + 50, (uint16_t)c.sweepPitch);
    put32(p + 52, (uint32_t)c.length);
    p[56] = c.waveFormat;
    p[57] = c.waveLoop;
    put16(p + 58, c.waveRate);
    put16(p + 60, c.waveTimer);
    put16(p + 62, c.waveLoopStart);
    put32(p + 64, c.waveLoopLen);
    put32(p + 68, c.data);
    bool held = c.cbTrack < 32;
    put32(p + 72, held ? info->seqCallback : 0u);
    put32(p + 76, held ? info->work + SNDI_TRK + (uint32_t)c.cbTrack * 0x40u : 0u);
    put32(p + 80, c.next < 16 ? info->work + (uint32_t)c.next * SNDI_CH : 0u);
}

void SndDrv::trkImage(int i, uint32_t *out) const {
    const SndDrvTrack &t = st.trk[i];
    memcpy(out, &t, 0x3C);
    out[15] = t.chHead < 16 ? info->work + (uint32_t)t.chHead * SNDI_CH : 0u;
}

void SndDrv::alarmImage(int i, uint32_t *out) {
    const SndDrvAlarm &a = st.alarm[i];
    uint32_t base = info->work + SNDI_ALARM + (uint32_t)i * 0x40u;
    out[0] = a.enable | (uint32_t)a.id << 8 | (port->rd32(base) & 0xFFFF0000u);
    out[1] = a.tick;
    out[2] = 0;
    out[3] = a.period;
    out[4] = 0;
    for (uint32_t k = 5; k < 16; k++) out[k] = port->rd32(base + 4u * k);
}

void SndDrv::workImage(uint32_t *out) {
    for (int i = 0; i < 16; i++) chImage(i, out + i * (SNDI_CH / 4u));
    memcpy(out + SNDI_PLY / 4u, st.ply, 16 * 0x24);
    for (int i = 0; i < 32; i++) trkImage(i, out + (SNDI_TRK + (uint32_t)i * 0x40u) / 4u);
    for (int i = 0; i < 8; i++) alarmImage(i, out + (SNDI_ALARM + (uint32_t)i * 0x40u) / 4u);
}

// READ_DRIVER_INFO: SNDDriverInfo at dst (the ARM9's), in the real handler's order: SNDi_Work, the 16 channels'
// SOUNDxCNT (+0x1180), SNDi_Work's address (+0x11C0), SND_GetLockedChannel(0) = sLockChannel (+0x11C4); the six
// padding words after it are not written (the real handler does not). Without the driver's addresses (info) the
// command is refused (the real driver's turn, as before); a block outside main RAM too (the real one would write it
// anywhere). Mirroring a list the real driver answers (quiet): nothing.
void SndDrv::driverInfo(uint32_t dst) {
    if (!info || !info->work) { fail(SNDF_CMD, 33); return; }
    if (dst < 0x02000000u || dst > 0x02400000u - SNDI_SIZE || (dst & 3u)) { fail(SNDF_PARAM, dst); return; }
    if (st.quiet) return;
    uint32_t w[16 * 2];
    for (int i = 0; i < 16; i++) {
        chImage(i, w);
        port->infoWrite(dst + (uint32_t)i * SNDI_CH, w, SNDI_CH / 4u);
    }
    port->infoWrite(dst + SNDI_PLY, (const uint32_t *)(const void *)st.ply, 16 * 0x24 / 4);
    for (int i = 0; i < 32; i++) {
        trkImage(i, w);
        port->infoWrite(dst + SNDI_TRK + (uint32_t)i * 0x40u, w, 16);
    }
    for (int i = 0; i < 8; i++) {
        alarmImage(i, w);
        port->infoWrite(dst + SNDI_ALARM + (uint32_t)i * 0x40u, w, 16);
    }
    for (int i = 0; i < 16; i++) w[i] = port->chanCtrl(i);
    w[16] = info->work;
    w[17] = st.lockMask;
    port->infoWrite(dst + SNDI_CTRL, w, 18);
}

bool SndDrv::commandList(uint32_t cur) { // one message of SND_CommandProc
    bool ok = true;
    for (int n = 0; cur; n++) {
        if (n >= 256 || (cur & 3u) || cur < 0x02000000u || cur >= 0x02400000u) { fail(SNDF_LIST, cur); ok = false; break; }
        uint32_t nxt = port->rd32(cur), id = port->rd32(cur + 4);
        command(id, port->rd32(cur + 8), port->rd32(cur + 12), port->rd32(cur + 16), port->rd32(cur + 20));
        cur = nxt;
    }
    STAT(lists);
    if (st.work && !st.quiet) port->wr32(st.work, port->rd32(st.work) + 1u);
    return ok;
}
