# third_party: the USB libraries, vendored

The author's own TI-Nspire USB libraries (`nspire-usbaudio` and `nspire-usbshim` are plain copies never edited here;
`nspire-usbms` started as a plain copy at `3dc1de2` and is now maintained in-tree with FatFs replaced by NDSpire's
clean-room FAT12/FAT16/FAT32 + exFAT filesystem `msfs/`). The three USB libraries are dedicated here under CC0 1.0
Universal (`LICENSES/CC0-1.0.txt`, and published separately under the Unlicense); `msfs/` is NDSpire's own clean-room
code dedicated under CC0 1.0 Universal (and GPL-3.0-or-later as part of NDSpire). See LICENSING.md.

| Folder | Library (branch) | Commit | Files taken |
|---|---|---|---|
| nspire-usbaudio | nspire-usbaudio (ua18) | c6d48ed945c077ecdf072f4d635adfbc2e425e41 | src/ua_os.c, ua_os.h, pcm.c, pcm.h, uac.c, uac.h; NOTES.txt |
| nspire-usbshim | nspire-usbshim (hub17) | 37941afc44d87658ffe732f281411edf731cac86 | usbshim.c, usbshim.h, usbshim_awake.h, usbshim_explore.h, usbshim_hub.h, usbshim_usb.h, usbshim_xfer.h |
| nspire-usbms | nspire-usbms (pocketsnes) + NDSpire clean-room `msfs/` | 3dc1de26284383f63d8e015c5859f7967b39fa95 | msc.c, msc.h, usbms.c, usbms.h, usbms_nspire.c, usbms_platform.h, msfs/{msfs.h, msfs_internal.h, msfs_utf.c, msfs_part.c, msfs_fat.c, msfs_exfat.c, msfs_vol.c}, tests/{fake_drive.c, fake_drive.h, usbms_test.c, os_test.c, make_images.sh, corrupt_image.py, run.sh} (branch fe/usbdrive; FatFs replaced by clean-room `msfs/` in #115 stage 3.5) |

`nspire-usbaudio` and `nspire-usbshim` were taken with `git show <commit>:<file>`, byte for byte (`nspire-usbms` was
originally taken the same way from `3dc1de2`, then updated in-tree in #115 stage 3.5 to replace FatFs with `msfs/`).
These are the library commits of the gpSP Nspire port's
build r19 492b4be, the newest build that ran clean on two CX II calculators (nspire-usbshim 37941af, nspire-usbaudio
c6d48ed (ua18)), and the ones the PocketSNES port's frontend f166d34 builds against (its Makefile.nspire:
USB_AUDIO_DIR ../nspire-usbaudio, USBSHIM ../nspire-usbshim). c6d48ed's src/ is byte-identical to the copy gpSP
builds.

Licence: the vendored USB libraries carry no licence file of their own; they are NDSpire's author's own code, relabeled
here under CC0 1.0 Universal (`LICENSES/CC0-1.0.txt`; also published separately under the Unlicense). `msfs/` was
written from scratch for NDSpire and is dedicated under CC0 1.0 Universal (and GPL-3.0-or-later as part of NDSpire).

How they are built (mk/app.mk, SOUND=1 only): pcm.c on both targets; on the calculator uac.c, usbshim.c (exactly one
copy in the link, as Makefile.nspire's rule) and ua_os.c through gpSP's wrapper src/app/dev/nspire_audio_os.c (it
#includes ua_os.c and declines the game controllers the pad driver knows; without the pad driver nothing is
declined). -DUA_NX=4 -DUA_NF=14 -DUA_START_ONE -DRING_FRAMES=16384, as gpSP and PocketSNES build them. On the PC the
driver's OS calls are faked (src/app/dev/dev_host.c); the library's own fake TI stack (tests/fake) is not vendored.
What is proven on hardware and what is not: NOTES.txt and DEVNOTES "Frontend F2".

nspire-usbms (branch fe/usbdrive): the commit the PocketSNES port's frontend f166d34 builds against (mass storage
3dc1de2). gpSP r19's hardware build 492b4be had e92d35b; 3dc1de2 adds PocketSNES's three commits from its
drive review (504cb53, fca5c46, 3dc1de2: no usbd_abort_pipe from the main task with IRQs masked, usbms_platform_stalled,
the pretend drive holding a stalled command), which PocketSNES's nspire_drive.c's marked lines and devices_nspire.c
require (USBMS_PAD3_ABORTS). Kept after review-usbdrive's question (DEVNOTES "After the hostile review"): 504cb53 and
fca5c46 change calculator code this build runs (a drive that stops answering during a game's ROM read; the stalled
word read by vfs.c, usbfile.c, devices.c, dev_usbwatch.c), 3dc1de2 changes a test file only. In #115 stage 3.5, FatFs was replaced by NDSpire's own clean-room FAT12/FAT16/FAT32 + exFAT implementation (`msfs/`). How it is built (mk/app.mk,
SOUND=1 only): msc.c, usbms.c, and msfs/{msfs_utf.c, msfs_part.c, msfs_fat.c, msfs_exfat.c, msfs_vol.c} on both targets, at -Os on the calculator (gpSP
Makefile:290-301); usbms_nspire.c only through gpSP's wrapper src/app/dev/nspire_drive_os.c; on the PC
tests/fake_drive.c is the drive (src/app/dev/dev_host.c plugs it; -Wl,--wrap=usbms_platform_transport gives each
transfer the OS's time). The library's tests run in this tree: tests/suites/usbms_lib (run_lib.sh: usbms_test and
os_test as its run.sh builds them; make_images.sh's images made by run_lib.sh itself, without that script's rm -rf).
