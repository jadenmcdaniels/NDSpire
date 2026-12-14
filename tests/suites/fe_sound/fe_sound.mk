# fe_sound: USB sound through the PC frontend (build/pc/nds4nspire, SOUND=1) on its fake adapter (src/app/dev/dev_host.c)
# with delve.nds (music from boot): byte-exact stream, Auto/On/Off, slow emulation, hot-plug, quit, deferred writes.
SUITE_fe_sound_SRCS   := tests/suites/fe_sound/fe_sound.c
SUITE_fe_sound_TARGET := host
SUITE_fe_sound_ROMS := testroms
