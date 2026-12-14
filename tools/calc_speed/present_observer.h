/* Optional single-screen observer. These are QEMU host reads of pixels already delivered
 * to the LCD. They do not execute guest instructions or charge the model's cache. */
static uint64_t presentmark_addr, presentwait_addr;
static uint64_t pcmmark_addr, pcmbuf_addr;
static int presentcycles;
#if QEMU_PLUGIN_VERSION >= 5
static FILE *present_log;
static GByteArray *stamp_bytes, *source_bytes, *portrait_bytes;
static FILE *pcm_log, *stale_log, *stale_events;
static GByteArray *pcm_reg, *pcm_bytes;
static GChecksum *pcm_digest;
static uint32_t pcm_samples, last_present = UINT32_MAX;

static FILE *observer_log(const char *suffix)
{
    char *path = g_strconcat(out_path, suffix, NULL);
    FILE *stream = fopen(path, "w");
    if (!stream)
        fprintf(stderr, "arm926: cannot open %s\n", path);
    g_free(path);
    return stream;
}

/* Read the AAPCS return value before the caller uses it. This hook, like the LCD
 * reads, only observes the guest and charges the original instruction once. */
static void observe_pcm(unsigned int vcpu, void *udata)
{
    g_byte_array_set_size(pcm_reg, 0);
    if (qemu_plugin_read_register(reg_r0, pcm_reg) != 4) {
        fprintf(stderr, "arm926: cannot read PCM sample count\n");
        abort();
    }
    uint32_t count;
    memcpy(&count, pcm_reg->data, sizeof count);
    count = GUINT32_FROM_LE(count);
    if (count > 8192 || (count &&
        !qemu_plugin_read_memory_vaddr(pcmbuf_addr, pcm_bytes, count * 4))) {
        fprintf(stderr, "arm926: invalid PCM buffer or sample count %u\n", count);
        abort();
    }
    if (count)
        g_checksum_update(pcm_digest, pcm_bytes->data, count * 4);
    pcm_samples += count;
    vcpu_insn(vcpu, udata);
}

static void vcpu_present_insn(unsigned int vcpu, void *udata)
{
    uint32_t r[3], stamp[6];
    read_r012(r);
    if (!present_log || !qemu_plugin_read_memory_vaddr(r[0], stamp_bytes, sizeof stamp)) {
        fprintf(stderr, "arm926: cannot read LCD observer stamp\n");
        abort();
    }
    memcpy(stamp, stamp_bytes->data, sizeof stamp); /* little-endian ARM926 and model host */
    if (pcm_log) {
        last_present = stamp[0];
        fprintf(stale_log, "%u %" PRIu64 "\n", last_present, stat_stale);
        fprintf(pcm_log, "%u %u %s\n", last_present, pcm_samples, g_checksum_get_string(pcm_digest));
        g_checksum_reset(pcm_digest);
        pcm_samples = 0;
    }
    if (stamp[1] != 396 && stamp[1] != 432) abort();
    stamp[2] = (uint32_t)(now * 32768 / ((uint64_t)stamp[1] * 1000000));
    stamp[3] = 1;
    memcpy(stamp_bytes->data, stamp, sizeof stamp);
    if (!qemu_plugin_write_memory_vaddr(r[0], stamp_bytes)) abort();
    fprintf(present_log, "%u %u %u %u %u ", stamp[0], stamp[1], stamp[2], stamp[4], stamp[5]);
    if (r[1] || r[2]) {
        /* dec05 twod: source 0 with a portrait = the core turned the picture straight into the LCD buffer, so there is no
         * 256 x 192 source: the one shown is taken back from the portrait buffer (its FNV is then the check against the
         * PC replay, as always; the SHA-256 is over the same bytes a source would have) */
        int from_lcd = !r[1];
        if (!r[2] || (!from_lcd && !qemu_plugin_read_memory_vaddr(r[1], source_bytes, 256 * 192 * 2)) ||
            !qemu_plugin_read_memory_vaddr(r[2], portrait_bytes, 320 * 240 * 2)) abort();
        if (from_lcd) {
            g_byte_array_set_size(source_bytes, 256 * 192 * 2);
            for (unsigned y = 0; y < 192; y++)
                for (unsigned x = 0; x < 256; x++)
                    memcpy(source_bytes->data + (y * 256 + x) * 2,
                           portrait_bytes->data + ((32 + x) * 240 + (239 - 24 - y)) * 2, 2);
        }
        uint32_t fnv = 2166136261u;
        for (unsigned y = 0; y < 192; y++)
            for (unsigned x = 0; x < 256; x++) {
                unsigned s = (y * 256 + x) * 2;
                unsigned d = ((32 + x) * 240 + (239 - 24 - y)) * 2;
                const uint8_t *shown = portrait_bytes->data + d;
                if (memcmp(source_bytes->data + s, shown, 2)) {
                    fprintf(stderr, "arm926: LCD mismatch at DS frame %u, pixel %u,%u\n", stamp[0], x, y);
                    abort();
                }
                fnv = ((fnv ^ shown[0]) * 16777619u ^ shown[1]) * 16777619u;
            }
        char *digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256, source_bytes->data, source_bytes->len);
        fprintf(present_log, "%08x %s", fnv, digest);
        g_free(digest);
    } else {
        fprintf(present_log, "- -");
    }
    if (presentcycles) fprintf(present_log, " %" PRIu64, now);
    fputc('\n', present_log);
    /* Warm the simulated clock and caches while resuming a saved game before the
     * first measured mark. Reported FPS uses only mark-to-mark cycle differences. */
    counting = 1;
    vcpu_insn(vcpu, udata);
}

static void vcpu_present_wait(unsigned int vcpu, void *udata)
{
    uint32_t r[3];
    read_r012(r);
    if (r[1] != 396 && r[1] != 432) abort();
    uint64_t hz = (uint64_t)r[1] * 1000000;
    uint32_t ticks = (uint32_t)(now * 32768 / hz);
    int32_t ahead = (int32_t)(r[0] - ticks);
    if (ahead > 0) {
        /* The first model cycle at the target logical tick, retaining the phase. */
        now += ((uint64_t)ahead * hz - now * 32768 % hz + 32767) / 32768;
    }
    vcpu_insn(vcpu, udata);
}
#endif
