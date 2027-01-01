// SpuRef: an independent model of the DS sound unit, the oracle of the spu_mix suite. Written from the suite's SPEC.md
// (tests/suites/spu_mix/SPEC.md) and GBATEK "DS Sound" only, to be checked against SPEC.md by eye, not to be fast.

#pragma once

#include <stdint.h>

class SpuRef
{
public:
    // The memory the unit sees. bytes is 1, 2 or 4; addresses come as the unit has them, the bus aligns them.
    struct Bus
    {
        void *ctx;
        uint32_t (*read)(void *ctx, uint32_t address, int bytes);
        void (*store)(void *ctx, uint32_t address, uint32_t value, int bytes);
    };

    enum { STATE_BYTES = 665 };

    explicit SpuRef(const Bus &memory);

    // Registers, by their offset from 0x04000400; mask and value are in the lanes of the register at that offset.
    void write(uint32_t offset, uint32_t mask, uint32_t value);
    uint32_t read(uint32_t offset) const; // 0 for what cannot be read

    // The next output sample: left, right.
    void sample(int16_t out[2]);

    // true (the default): 16-bit output; false: the DS's 10-bit output.
    void setOutput16(bool on);

    void save(uint8_t *bytes) const;
    void load(const uint8_t *bytes);

    // One side of a channel: x at volume (0 to 128) and weight (128 - pan, or pan; 0 to 128), times 2^shift.
    static int32_t panned(int32_t x, int volume, int weight, int shift);

    // The output stage's scaling of one side's sum at the master volume (0 to 128).
    static int32_t mastered(int64_t sum, int volume);

private:
    enum { CHANNELS = 16, CAPTURES = 2 };
    enum { FIRST_DUTY = 8, DUTIES = 6, FIRST_NOISE = 14, NOISES = 2 };
    enum { GBA_A_BYTES = 62, GBA_B_BYTES = 25, QUEUE_BYTES = 8 };
    enum Format { PCM8 = 0, PCM16 = 1, ADPCM = 2, GENERATOR = 3 };

    struct Stereo
    {
        int64_t left, right;
    };

    struct Decoder
    {
        int32_t value;
        uint8_t index;
    };

    struct Channel
    {
        // Registers
        uint32_t cnt, sad, len;
        uint16_t tmr, pnt;

        // What the unit keeps for itself
        bool playing;
        uint32_t position;
        uint16_t timer;
        Decoder adpcm, atLoop;
        bool highNibbleNext;
        uint8_t dutyStep; // channels 8 to 13
        uint16_t noise;   // channels 14 and 15; bit 15 is the bit the last step shifted out

        int volume() const { return cnt & 0x7F; }
        int divider() const { return (cnt >> 8) & 3; }
        int pan() const { return (cnt >> 16) & 0x7F; }
        int duty() const { return (cnt >> 24) & 7; }
        int repeat() const { return (cnt >> 27) & 3; }
        Format format() const { return Format((cnt >> 29) & 3); }
        bool busy() const { return (cnt >> 31) != 0; }
        uint32_t loopStart() const { return sad + 4 * uint32_t(pnt); }
        uint32_t end() const { return sad + 4 * (uint32_t(pnt) + len); }
        bool canStart() const { return sad != 0 || format() == GENERATOR; }
    };

    struct Capture
    {
        // Registers
        uint8_t cnt;
        uint32_t dad;
        uint16_t len;

        // What the unit keeps for itself
        uint32_t position;
        uint16_t timer;

        bool oneShot() const { return (cnt & 0x04) != 0; }
        bool bytes() const { return (cnt & 0x08) != 0; }
        bool busy() const { return (cnt & 0x80) != 0; }
        uint32_t end() const { return dad + 4 * uint32_t(len); }
    };

    bool masterEnable() const { return (soundCnt & 0x8000) != 0; }

    void writeCnt(int n, uint32_t mask, uint32_t value);
    void writeSad(int n, uint32_t mask, uint32_t value);
    void writeSoundCnt(uint32_t mask, uint32_t value);
    void writeCaptureCnt(int unit, uint8_t value);
    void writeCaptureDad(int unit, uint32_t mask, uint32_t value);

    void start(int n);
    int32_t valueOf(int n) const;
    static Stereo atVolume(const Channel &channel, int32_t x);
    void runTimer(int n);
    void step(int n);
    void stepAdpcm(Channel &channel);
    static void stepNoise(Channel &channel);
    static void checkEnd(Channel &channel);

    uint16_t captureTmr(int unit) const;
    void startCapture(int unit);
    void runCapture(int unit, int64_t sum);

    int16_t output(int64_t sum) const;

    Bus bus;
    bool output16;
    Channel channels[CHANNELS];
    Capture captures[CAPTURES];
    uint16_t soundCnt, soundBias;

    // Parts of the saved state that are not the DS's sound: kept and written back
    uint8_t gbaA[GBA_A_BYTES], gbaB[GBA_B_BYTES], queues[QUEUE_BYTES];
};
