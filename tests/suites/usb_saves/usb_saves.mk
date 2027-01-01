# usb_saves (branch fe/usbdrive): a drive game's battery saves and states through saves.c, usbfile.c, vfs.c and
# gpSP's nspire_drive.c over nspire-usbms on the library's pretend drive (a FAT32 image, mkfs.vfat), the core faked;
# writes cut at every command in turn.
MS := third_party/nspire-usbms
SUITE_usb_saves_SRCS   := tests/suites/usb_saves/usb_saves.c src/app/saves.c src/app/usbfile.c src/app/lz4s.c src/app/vfs.c \
    src/app/platform_common.c src/app/dev/dev_quiet.c src/app/dev/nspire_drive.c \
    $(MS)/msc.c $(MS)/usbms.c $(addprefix $(MS)/msfs/,msfs_utf.c msfs_part.c msfs_fat.c msfs_exfat.c msfs_vol.c) $(MS)/tests/fake_drive.c
SUITE_usb_saves_TARGET := host
SUITE_usb_saves_INC    := src/app src/app/dev src/app/dev/compat $(MS) src/noods
SUITE_usb_saves_CFLAGS := -funsigned-char -D_GNU_SOURCE -Wno-sign-compare -Wno-unused-function -Wno-implicit-fallthrough
