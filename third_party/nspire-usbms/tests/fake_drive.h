#ifndef FAKE_DRIVE_H
#define FAKE_DRIVE_H

#include <stdint.h>

/* How the pretend drive misbehaves; set before fake_plug(). */
struct fake_faults {
	uint32_t block_size;        /* 512 (default) or 4096 */
	uint8_t device_type;        /* INQUIRY peripheral type, 0 = disk */
	int unit_attention;         /* first command after plugging reports a media change */
	uint32_t not_ready;         /* TEST UNIT READY says "becoming ready" this many times */
	int no_media_lun0;          /* card reader: slot 0 empty, the image is in slot 1 */
	int stall_max_lun;          /* GET MAX LUN stalls, as on many drives */
	uint32_t medium_error_every;/* every Nth READ fails once with a medium error */
	uint32_t phase_error_on;    /* the CSW of command N reports a phase error */
	uint32_t bad_tag_on;        /* the CSW of command N carries the wrong tag */
	uint32_t gone_after;        /* unplugged after N commands */
	int report_huge;            /* READ CAPACITY says "over 2 TB" */
	int slept_ms;               /* out: total sleep the driver asked for */
	/* writing */
	int write_protect;          /* the switch is on: MODE SENSE says so, a WRITE fails with DATA PROTECT */
	int no_mode_sense;          /* MODE SENSE is no command of this drive (a WRITE still says protected) */
	int no_sync_cache;          /* SYNCHRONIZE CACHE is no command of this drive */
	unsigned sync_failures;     /* reject this many SYNCHRONIZE CACHE commands while attached */
	unsigned sync_pass;         /* ... after this many that pass */
	int protect_after_sync_failure; /* leave already written sectors visible and refuse later writes */
	uint32_t write_error_every; /* every Nth WRITE fails once with a medium error, nothing written */
	uint32_t write_fail_after;  /* every WRITE after the Nth fails (a drive that died): nothing written */
	int torn_write;             /* pulled out during a WRITE's data (gone_after): its first half is written */
	uint32_t slow_write_ms;     /* a WRITE's status takes this long: more than the transport was told to
	                             * wait (patience; 1500 ms when never told) is a transfer error */
	uint32_t writes, syncs, mode_senses, blocks_written;   /* out: commands that passed */
	uint32_t syncs_refused;     /* out: SYNCHRONIZE CACHE commands answered "no such command" */
	uint32_t patience_ms;       /* out: the limit the driver last asked for */
	uint32_t blocks_read;       /* out: blocks READ(10) sent to the driver */
	int stall;                  /* PocketSNES: stops answering (not pulled out): every transfer times out,
	                             * the driver's slot is "poisoned" (usbms_platform_stalled) until replugged */
	uint32_t mem_in_flight;     /* out: transport memory asked back while a transfer was in it */
	/* PocketSNES: a command held. While stalled, the first OUT transfer (a
	 * command's CBW or its data) isn't answered: as on the calculator, the
	 * driver gives up on it at its time limit while the OS still holds it,
	 * its data in the transport memory. It completes when the drive is
	 * pulled out (fake_unplug) or by fake_release_held(): through the
	 * driver's completion while the driver is registered, into the retired
	 * stub after usbms_platform_stop (which keeps that memory then, as
	 * usbms_nspire.c keeps a slot with a transfer in it). */
	uint32_t held;              /* out: commands held */
	uint32_t held_completions;  /* out: held ones completed into the driver's code (it was registered) */
	uint32_t held_retired;      /* out: held ones completed after the driver's stop: into the stub */
	uint32_t mem_kept;          /* out: transport memory kept at a stop (a held transfer in it) */
};
/* PocketSNES: the held command (above) completes now; none: nothing. */
void fake_release_held(void);
extern struct fake_faults fake;

/* attaches only if the driver is started. The image is opened for writing;
 * one that can't be, or USBMS_FAKE_PROTECT=1 in the environment (for programs
 * that can't set fake.write_protect), is a write-protected drive. */
int fake_plug(const char *image);
void fake_unplug(void);
uint32_t fake_commands(void);
/* 1: what is written from now on is kept in memory and read back from
 * there, the image file left as it is (through unplugging and plugging the
 * same image); 0, or 1 again: all of that forgotten. For tests that cut a
 * write at every point: no copy of the image each time. */
void fake_scratch(int on);
/* Direct sector read/write against the currently plugged image (including scratch overlay),
 * for tests that intentionally corrupt an on-disk sector. 0 = ok, -1 = error. */
int fake_raw_read(uint32_t lba, uint32_t count, void *buf);
int fake_raw_write(uint32_t lba, uint32_t count, const void *buf);

#endif
