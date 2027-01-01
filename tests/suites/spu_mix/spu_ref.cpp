// SpuRef: an independent model of the DS sound unit, the oracle of the spu_mix suite. Written from the suite's SPEC.md
// (tests/suites/spu_mix/SPEC.md) and GBATEK "DS Sound" only, and in SPEC.md's order: registers, a channel's sample,
// capture, the output stage, the saved state.

#include "spu_ref.h"

#include <string.h>

namespace
{

const uint32_t TICKS_PER_SAMPLE = 512;
const uint32_t TIMER_RANGE = 0x10000;

const int32_t HIGH = 0x7FFF;
const int32_t LOW = -0x7FFF;

const int MAX_INDEX = 88;

const int32_t STEP_TABLE[MAX_INDEX + 1] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
    544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
    9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

const int INDEX_CHANGE[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

// Offsets from 0x04000400
enum
{
    CHANNEL_REGISTERS_END = 0x100,
    SOUNDCNT = 0x100,
    SOUNDBIAS = 0x104,
    SNDCAPCNT = 0x108,
    SNDCAP0DAD = 0x110,
    SNDCAP0LEN = 0x114,
    SNDCAP1DAD = 0x118,
    SNDCAP1LEN = 0x11C
};

// Bits kept on a write
const uint32_t KEPT_SOUNDXCNT = 0xFF7F837F;
const uint32_t KEPT_ADDRESS = 0x07FFFFFC;
const uint32_t KEPT_SOUNDXLEN = 0x003FFFFF;
const uint32_t KEPT_SOUNDCNT = 0xBF7F;
const uint32_t KEPT_SOUNDBIAS = 0x03FF;
const uint32_t KEPT_SNDCAPCNT = 0x8F;
const uint32_t KEPT_HALF = 0xFFFF;

// A register after a write: only bits that are both written and kept change.
uint32_t written(uint32_t old, uint32_t mask, uint32_t value, uint32_t kept)
{
    const uint32_t changed = mask & kept;
    return (old & ~changed) | (value & changed);
}

int64_t divideTowardZero(int64_t a, int64_t b)
{
    return a / b; // C++11 defines it so
}

// b is positive
int64_t divideDown(int64_t a, int64_t b)
{
    const int64_t quotient = a / b;
    return (a % b < 0) ? quotient - 1 : quotient;
}

int64_t held(int64_t value, int64_t least, int64_t most)
{
    if (value < least) return least;
    if (value > most) return most;
    return value;
}

// Volumes and pan: 127 counts as 128.
int fullAt127(int setting)
{
    return (setting == 127) ? 128 : setting;
}

} // namespace

SpuRef::SpuRef(const Bus &memory) : bus(memory), output16(true)
{
    // Everything is 0 in a new unit
    const uint8_t zeros[STATE_BYTES] = {};
    load(zeros);
}

// Registers

void SpuRef::write(uint32_t offset, uint32_t mask, uint32_t value)
{
    if (offset < CHANNEL_REGISTERS_END)
    {
        const int n = int(offset / 0x10);
        Channel &channel = channels[n];

        switch (offset % 0x10)
        {
        case 0x0:
            writeCnt(n, mask, value);
            break;

        case 0x4:
            writeSad(n, mask, value);
            break;

        case 0x8: // TMR in the low half, PNT in the high half
            channel.tmr = uint16_t(written(channel.tmr, mask & 0xFFFF, value & 0xFFFF, KEPT_HALF));
            channel.pnt = uint16_t(written(channel.pnt, mask >> 16, value >> 16, KEPT_HALF));
            break;

        case 0xC:
            channel.len = written(channel.len, mask, value, KEPT_SOUNDXLEN);
            break;
        }
        return;
    }

    switch (offset)
    {
    case SOUNDCNT:
        writeSoundCnt(mask, value);
        break;

    case SOUNDBIAS:
        soundBias = uint16_t(written(soundBias, mask, value, KEPT_SOUNDBIAS));
        break;

    case SNDCAPCNT:
        if (mask & 0x00FF) writeCaptureCnt(0, uint8_t(value));
        if (mask & 0xFF00) writeCaptureCnt(1, uint8_t(value >> 8));
        break;

    case SNDCAP0DAD:
        writeCaptureDad(0, mask, value);
        break;

    case SNDCAP1DAD:
        writeCaptureDad(1, mask, value);
        break;

    case SNDCAP0LEN:
        captures[0].len = uint16_t(written(captures[0].len, mask, value, KEPT_HALF));
        break;

    case SNDCAP1LEN:
        captures[1].len = uint16_t(written(captures[1].len, mask, value, KEPT_HALF));
        break;
    }
}

uint32_t SpuRef::read(uint32_t offset) const
{
    if (offset < CHANNEL_REGISTERS_END)
        return (offset % 0x10 == 0) ? channels[offset / 0x10].cnt : 0;

    switch (offset)
    {
    case SOUNDCNT: return soundCnt;
    case SOUNDBIAS: return soundBias;
    case SNDCAPCNT: return captures[0].cnt | (uint32_t(captures[1].cnt) << 8);
    case SNDCAP0DAD: return captures[0].dad;
    case SNDCAP1DAD: return captures[1].dad;
    default: return 0;
    }
}

void SpuRef::writeCnt(int n, uint32_t mask, uint32_t value)
{
    Channel &channel = channels[n];
    const bool wasBusy = channel.busy();
    channel.cnt = written(channel.cnt, mask, value, KEPT_SOUNDXCNT);

    if (!wasBusy && channel.busy() && masterEnable() && channel.canStart())
        start(n);
    else if (!channel.busy())
        channel.playing = false;
}

void SpuRef::writeSad(int n, uint32_t mask, uint32_t value)
{
    Channel &channel = channels[n];
    channel.sad = written(channel.sad, mask, value, KEPT_ADDRESS);

    if (channel.format() == GENERATOR)
        return;

    if (channel.sad != 0 && masterEnable() && channel.busy())
        start(n);
    else
        channel.playing = false;
}

void SpuRef::writeSoundCnt(uint32_t mask, uint32_t value)
{
    const bool wasEnabled = masterEnable();
    soundCnt = uint16_t(written(soundCnt, mask, value, KEPT_SOUNDCNT));

    if (!wasEnabled && masterEnable())
    {
        for (int n = 0; n < CHANNELS; n++)
        {
            if (channels[n].busy() && channels[n].canStart())
                start(n);
        }
    }

    if (!masterEnable())
    {
        for (int n = 0; n < CHANNELS; n++)
            channels[n].playing = false;
    }
}

void SpuRef::writeCaptureCnt(int unit, uint8_t value)
{
    Capture &capture = captures[unit];
    const bool wasBusy = capture.busy();
    capture.cnt = uint8_t(written(capture.cnt, 0xFF, value, KEPT_SNDCAPCNT));

    if (!wasBusy && capture.busy())
        startCapture(unit);
}

void SpuRef::writeCaptureDad(int unit, uint32_t mask, uint32_t value)
{
    captures[unit].dad = written(captures[unit].dad, mask, value, KEPT_ADDRESS);
    startCapture(unit);
}

void SpuRef::start(int n)
{
    Channel &channel = channels[n];
    channel.playing = true;
    channel.position = channel.sad;
    channel.timer = channel.tmr;

    switch (channel.format())
    {
    case PCM8:
    case PCM16:
        break;

    case ADPCM:
    {
        const uint32_t header = bus.read(bus.ctx, channel.sad, 4);
        channel.adpcm.value = int16_t(header & 0xFFFF);
        channel.adpcm.index = uint8_t(held((header >> 16) & 0x7F, 0, MAX_INDEX));
        channel.highNibbleNext = false;
        channel.position += 4;
        break;
    }

    case GENERATOR:
        if (n >= FIRST_NOISE)
            channel.noise = 0x7FFF;
        else if (n >= FIRST_DUTY)
            channel.dutyStep = 0;
        break;
    }
}

// A channel's sample

void SpuRef::sample(int16_t out[2])
{
    Stereo mixer = {0, 0};
    Stereo channel1 = {0, 0};
    Stereo channel3 = {0, 0};
    const bool mix1 = (soundCnt & 0x1000) == 0;
    const bool mix3 = (soundCnt & 0x2000) == 0;

    for (int n = 0; n < CHANNELS; n++)
    {
        if (!channels[n].playing)
            continue;

        // The value is taken before the timer runs
        const Stereo sides = atVolume(channels[n], valueOf(n));
        runTimer(n);

        if (n == 1) channel1 = sides;
        if (n == 3) channel3 = sides;

        const bool joins = (n == 1) ? mix1 : (n == 3) ? mix3 : true;
        if (joins)
        {
            mixer.left += sides.left;
            mixer.right += sides.right;
        }
    }

    runCapture(0, mixer.left);
    runCapture(1, mixer.right);

    // By the output selection: the mixer, channel 1, channel 3, both channels
    const int64_t lefts[4] = {mixer.left, channel1.left, channel3.left, channel1.left + channel3.left};
    const int64_t rights[4] = {mixer.right, channel1.right, channel3.right, channel1.right + channel3.right};
    out[0] = output(lefts[(soundCnt >> 8) & 3]);
    out[1] = output(rights[(soundCnt >> 10) & 3]);
}

int32_t SpuRef::valueOf(int n) const
{
    const Channel &channel = channels[n];

    switch (channel.format())
    {
    case PCM8:
        return int8_t(bus.read(bus.ctx, channel.position, 1)) * 256;

    case PCM16:
        return int16_t(bus.read(bus.ctx, channel.position, 2));

    case ADPCM:
        return channel.adpcm.value;

    case GENERATOR:
        break;
    }

    if (n >= FIRST_NOISE)
    {
        const bool shiftedOutOne = (channel.noise & 0x8000) != 0;
        return shiftedOutOne ? LOW : HIGH;
    }

    if (n >= FIRST_DUTY)
    {
        const int lowSteps = 7 - channel.duty();
        return (channel.dutyStep < lowSteps) ? LOW : HIGH;
    }

    return 0; // channels 0 to 7 have no generator
}

SpuRef::Stereo SpuRef::atVolume(const Channel &channel, int32_t x)
{
    static const int SHIFT_OF_DIVIDER[4] = {4, 3, 2, 0};
    const int shift = SHIFT_OF_DIVIDER[channel.divider()];
    const int volume = fullAt127(channel.volume());
    const int pan = fullAt127(channel.pan());

    const Stereo sides = {panned(x, volume, 128 - pan, shift), panned(x, volume, pan, shift)};
    return sides;
}

int32_t SpuRef::panned(int32_t x, int volume, int weight, int shift)
{
    const int64_t loud = int64_t(x) * (int64_t(1) << shift) * volume;
    return int32_t(divideDown(divideTowardZero(loud * weight, 128), 8));
}

void SpuRef::runTimer(int n)
{
    Channel &channel = channels[n];
    uint32_t count = channel.timer + TICKS_PER_SAMPLE;

    // One reload and one step each time the 16 bits are passed; a channel that has ended does no more of either
    while (channel.playing && count >= TIMER_RANGE)
    {
        count = (count - TIMER_RANGE) + channel.tmr;
        step(n);
    }

    channel.timer = uint16_t(count);
}

void SpuRef::step(int n)
{
    Channel &channel = channels[n];

    switch (channel.format())
    {
    case PCM8:
        channel.position += 1;
        checkEnd(channel);
        break;

    case PCM16:
        channel.position += 2;
        checkEnd(channel);
        break;

    case ADPCM:
        stepAdpcm(channel);
        checkEnd(channel);
        break;

    case GENERATOR:
        if (n >= FIRST_NOISE)
            stepNoise(channel);
        else if (n >= FIRST_DUTY)
            channel.dutyStep = (channel.dutyStep + 1) % 8;
        break;
    }
}

void SpuRef::stepAdpcm(Channel &channel)
{
    if (channel.position == channel.loopStart() && !channel.highNibbleNext)
        channel.atLoop = channel.adpcm;

    const uint32_t both = bus.read(bus.ctx, channel.position, 1);
    const uint32_t nibble = channel.highNibbleNext ? (both >> 4) & 0xF : both & 0xF;
    Decoder &decoder = channel.adpcm;

    // Each division is rounded down by itself
    const int32_t size = STEP_TABLE[decoder.index];
    int32_t difference = size / 8;
    if (nibble & 1) difference += size / 4;
    if (nibble & 2) difference += size / 2;
    if (nibble & 4) difference += size;

    // The emulator's own choice: bit 3 set adds. Each direction has only its own limit.
    if (nibble & 8)
    {
        decoder.value += difference;
        if (decoder.value > 0x7FFF) decoder.value = 0x7FFF;
    }
    else
    {
        decoder.value -= difference;
        if (decoder.value < -0x7FFF) decoder.value = -0x7FFF;
    }

    decoder.index = uint8_t(held(decoder.index + INDEX_CHANGE[nibble & 7], 0, MAX_INDEX));

    // The position moves on after the high nibble
    if (channel.highNibbleNext)
        channel.position += 1;
    channel.highNibbleNext = !channel.highNibbleNext;
}

void SpuRef::stepNoise(Channel &channel)
{
    const bool one = (channel.noise & 1) != 0;
    uint16_t shifted = (channel.noise & 0x7FFF) >> 1;
    if (one)
        shifted = (shifted ^ 0x6000) | 0x8000;
    channel.noise = shifted;
}

void SpuRef::checkEnd(Channel &channel)
{
    if (channel.position < channel.end())
        return;

    if (channel.repeat() == 1)
    {
        channel.position = channel.loopStart();
        if (channel.format() == ADPCM)
        {
            channel.adpcm = channel.atLoop;
            channel.highNibbleNext = false;
        }
    }
    else
    {
        channel.cnt &= 0x7FFFFFFF;
        channel.playing = false;
    }
}

// Capture

uint16_t SpuRef::captureTmr(int unit) const
{
    return channels[unit == 0 ? 1 : 3].tmr;
}

void SpuRef::startCapture(int unit)
{
    captures[unit].position = captures[unit].dad;
    captures[unit].timer = captureTmr(unit);
}

void SpuRef::runCapture(int unit, int64_t sum)
{
    Capture &capture = captures[unit];
    if (!capture.busy())
        return;

    // The sum has 8 bits after the point: bits 8 to 23 are the 16-bit sample, bits 16 to 23 the 8-bit one
    const uint32_t limited = uint32_t(held(sum, -0x800000, 0x7FFFFF));
    uint32_t count = capture.timer + TICKS_PER_SAMPLE;

    // The emulator's own choice: the reloads due in this sample all store, also those after a one-shot's end
    while (count >= TIMER_RANGE)
    {
        count = (count - TIMER_RANGE) + captureTmr(unit);

        if (capture.bytes())
        {
            bus.store(bus.ctx, capture.position, (limited >> 16) & 0xFF, 1);
            capture.position += 1;
        }
        else
        {
            bus.store(bus.ctx, capture.position, (limited >> 8) & 0xFFFF, 2);
            capture.position += 2;
        }

        if (capture.position >= capture.end())
        {
            if (capture.oneShot())
                capture.cnt &= 0x7F;
            else
                capture.position = capture.dad;
        }
    }

    capture.timer = uint16_t(count);
}

// The output stage

void SpuRef::setOutput16(bool on)
{
    output16 = on;
}

int32_t SpuRef::mastered(int64_t sum, int volume)
{
    return int32_t(divideDown(divideTowardZero(sum * volume, 128), 256));
}

int16_t SpuRef::output(int64_t sum) const
{
    const int32_t out = mastered(sum, fullAt127(soundCnt & 0x7F));

    if (output16)
        return int16_t(held(int64_t(out) + 64 * soundBias, 0, 0xFFFF) - 0x8000);

    return int16_t((held(divideDown(out, 64) + soundBias, 0, 0x3FF) - 0x200) * 64);
}

// The saved state

namespace
{

// Offsets into the state
enum
{
    AT_GBA_A = 0,
    AT_PLAYING = 62,
    AT_ADPCM_VALUE = 64,
    AT_LOOP_VALUE = 128,
    AT_ADPCM_INDEX = 192,
    AT_LOOP_INDEX = 208,
    AT_HIGH_NIBBLE = 224,
    AT_DUTY_STEP = 240,
    AT_NOISE = 246,
    AT_POSITION = 250,
    AT_TIMER = 314,
    AT_CAPTURE_POSITION = 346,
    AT_CAPTURE_TIMER = 354,
    AT_GBA_B = 358,
    AT_SOUNDXCNT = 383,
    AT_SOUNDXSAD = 447,
    AT_SOUNDXTMR = 511,
    AT_SOUNDXPNT = 543,
    AT_SOUNDXLEN = 575,
    AT_SOUNDCNT = 639,
    AT_SOUNDBIAS = 641,
    AT_SNDCAPCNT = 643,
    AT_SNDCAPDAD = 645,
    AT_SNDCAPLEN = 653,
    AT_QUEUES = 657
};

void put8(uint8_t *at, uint32_t value)
{
    at[0] = uint8_t(value);
}

void put16(uint8_t *at, uint32_t value)
{
    put8(at, value);
    put8(at + 1, value >> 8);
}

void put32(uint8_t *at, uint32_t value)
{
    put16(at, value);
    put16(at + 2, value >> 16);
}

uint16_t get16(const uint8_t *at)
{
    return uint16_t(at[0] | (at[1] << 8));
}

uint32_t get32(const uint8_t *at)
{
    return get16(at) | (uint32_t(get16(at + 2)) << 16);
}

} // namespace

void SpuRef::save(uint8_t *bytes) const
{
    memcpy(bytes + AT_GBA_A, gbaA, GBA_A_BYTES);
    memcpy(bytes + AT_GBA_B, gbaB, GBA_B_BYTES);
    memcpy(bytes + AT_QUEUES, queues, QUEUE_BYTES);

    uint32_t playing = 0;
    for (int n = 0; n < CHANNELS; n++)
    {
        const Channel &channel = channels[n];
        if (channel.playing) playing |= 1u << n;
        put32(bytes + AT_ADPCM_VALUE + 4 * n, uint32_t(channel.adpcm.value));
        put32(bytes + AT_LOOP_VALUE + 4 * n, uint32_t(channel.atLoop.value));
        put8(bytes + AT_ADPCM_INDEX + n, channel.adpcm.index);
        put8(bytes + AT_LOOP_INDEX + n, channel.atLoop.index);
        put8(bytes + AT_HIGH_NIBBLE + n, channel.highNibbleNext ? 1 : 0);
        put32(bytes + AT_POSITION + 4 * n, channel.position);
        put16(bytes + AT_TIMER + 2 * n, channel.timer);
        put32(bytes + AT_SOUNDXCNT + 4 * n, channel.cnt);
        put32(bytes + AT_SOUNDXSAD + 4 * n, channel.sad);
        put16(bytes + AT_SOUNDXTMR + 2 * n, channel.tmr);
        put16(bytes + AT_SOUNDXPNT + 2 * n, channel.pnt);
        put32(bytes + AT_SOUNDXLEN + 4 * n, channel.len);
    }
    put16(bytes + AT_PLAYING, playing);

    for (int i = 0; i < DUTIES; i++)
        put8(bytes + AT_DUTY_STEP + i, channels[FIRST_DUTY + i].dutyStep);
    for (int i = 0; i < NOISES; i++)
        put16(bytes + AT_NOISE + 2 * i, channels[FIRST_NOISE + i].noise);

    for (int i = 0; i < CAPTURES; i++)
    {
        put32(bytes + AT_CAPTURE_POSITION + 4 * i, captures[i].position);
        put16(bytes + AT_CAPTURE_TIMER + 2 * i, captures[i].timer);
        put8(bytes + AT_SNDCAPCNT + i, captures[i].cnt);
        put32(bytes + AT_SNDCAPDAD + 4 * i, captures[i].dad);
        put16(bytes + AT_SNDCAPLEN + 2 * i, captures[i].len);
    }

    put16(bytes + AT_SOUNDCNT, soundCnt);
    put16(bytes + AT_SOUNDBIAS, soundBias);
}

void SpuRef::load(const uint8_t *bytes)
{
    memcpy(gbaA, bytes + AT_GBA_A, GBA_A_BYTES);
    memcpy(gbaB, bytes + AT_GBA_B, GBA_B_BYTES);
    memcpy(queues, bytes + AT_QUEUES, QUEUE_BYTES);

    const uint32_t playing = get16(bytes + AT_PLAYING);
    for (int n = 0; n < CHANNELS; n++)
    {
        Channel &channel = channels[n];
        channel.playing = ((playing >> n) & 1) != 0;
        channel.adpcm.value = int32_t(get32(bytes + AT_ADPCM_VALUE + 4 * n));
        channel.atLoop.value = int32_t(get32(bytes + AT_LOOP_VALUE + 4 * n));
        // No unit saves an index above 88; held here so that a damaged state cannot read past the step table
        channel.adpcm.index = uint8_t(held(bytes[AT_ADPCM_INDEX + n], 0, MAX_INDEX));
        channel.atLoop.index = uint8_t(held(bytes[AT_LOOP_INDEX + n], 0, MAX_INDEX));
        channel.highNibbleNext = bytes[AT_HIGH_NIBBLE + n] != 0;
        channel.dutyStep = 0;
        channel.noise = 0;
        channel.position = get32(bytes + AT_POSITION + 4 * n);
        channel.timer = get16(bytes + AT_TIMER + 2 * n);
        channel.cnt = get32(bytes + AT_SOUNDXCNT + 4 * n);
        channel.sad = get32(bytes + AT_SOUNDXSAD + 4 * n);
        channel.tmr = get16(bytes + AT_SOUNDXTMR + 2 * n);
        channel.pnt = get16(bytes + AT_SOUNDXPNT + 2 * n);
        channel.len = get32(bytes + AT_SOUNDXLEN + 4 * n);
    }

    for (int i = 0; i < DUTIES; i++)
        channels[FIRST_DUTY + i].dutyStep = bytes[AT_DUTY_STEP + i];
    for (int i = 0; i < NOISES; i++)
        channels[FIRST_NOISE + i].noise = get16(bytes + AT_NOISE + 2 * i);

    for (int i = 0; i < CAPTURES; i++)
    {
        captures[i].position = get32(bytes + AT_CAPTURE_POSITION + 4 * i);
        captures[i].timer = get16(bytes + AT_CAPTURE_TIMER + 2 * i);
        captures[i].cnt = bytes[AT_SNDCAPCNT + i];
        captures[i].dad = get32(bytes + AT_SNDCAPDAD + 4 * i);
        captures[i].len = get16(bytes + AT_SNDCAPLEN + 2 * i);
    }

    soundCnt = get16(bytes + AT_SOUNDCNT);
    soundBias = get16(bytes + AT_SOUNDBIAS);
}
