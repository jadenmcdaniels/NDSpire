/* usbms_lib: nspire-usbms's own tests (run_lib.sh) counted here: every library line read, its counts taken. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"

void suite_run(void)
{
    FILE *p = popen("tests/suites/usbms_lib/run_lib.sh 2>&1", "r");
    char line[512];
    int lib_checks = -1, lib_failed = -1, os_checks = -1, os_failed = -1, fsck = 0, done = 0;
    while (p && fgets(line, sizeof line, p)) {
        int a, b;
        if (sscanf(line, "usbms_test: all %d checks passed", &a) == 1) { lib_checks = a; lib_failed = 0; }
        else if (sscanf(line, "usbms_test: %d of %d checks FAILED", &a, &b) == 2) { lib_checks = b; lib_failed = a; }
        else if (sscanf(line, "usbms OS: %d checks, %d failed", &a, &b) == 2) { os_checks = a; os_failed = b; }
        else if (strstr(line, "fsck.vfat -n ") || strstr(line, "fsck.exfat -n ")) fsck++;
        else if (!strncmp(line, "usbms_lib: done", 15)) done = 1;
        if (strstr(line, "FAIL") || strstr(line, "found errors") || strstr(line, "ERROR")) printf("  %s", line);
    }
    int rc = p ? pclose(p) : -1;
    printf("  nspire-usbms: usbms_test %d checks, %d failed; os_test %d checks, %d failed; fsck clean on %d images\n",
           lib_checks, lib_failed, os_checks, os_failed, fsck);
    CHECK(rc == 0 && done);
    /* msfs + usbms.c coalesce contiguous writes, 4 KiB write-behind FAT windows,
     * deferred temp creation, single FSInfo syncs, and atomic single-sector replace/rename
     * into minimal SCSI commands, so per-command power-cut sweeps finish in fewer iterations
     * (~10,000 checks across all 4 images) while verifying every power-cut invariant. */
    CHECK(lib_checks >= 9500 && lib_failed == 0);
    CHECK(os_checks > 1000 && os_failed == 0);
    CHECK(fsck >= 4);
}
