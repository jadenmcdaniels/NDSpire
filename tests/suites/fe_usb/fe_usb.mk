# fe_usb (branch fe/usbdrive): the USB drive through the PC frontend (build/pc/nds4nspire, SOUND=1) on nspire-usbms's
# pretend drive (dev_host.c): the list with and without a drive, folders, a game played from the drive (frames equal
# to the calculator's), pulled and plugged back, pulled and left, another drive, states on the drive, sound beside it,
# memory, the abort path.
SUITE_fe_usb_SRCS   := tests/suites/fe_usb/fe_usb.c
SUITE_fe_usb_TARGET := host
SUITE_fe_usb_ROMS := testroms
