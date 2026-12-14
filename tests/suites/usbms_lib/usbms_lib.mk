# usbms_lib (branch fe/usbdrive): nspire-usbms's own tests in this tree (tests/suites/usbms_lib/run_lib.sh: usbms_test
# on FAT16 / FAT32 / FAT32 4K images with ASan and UBSan, fsck.vfat afterwards, os_test of usbms_nspire.c).
SUITE_usbms_lib_SRCS   := tests/suites/usbms_lib/usbms_lib.c
SUITE_usbms_lib_TARGET := host
