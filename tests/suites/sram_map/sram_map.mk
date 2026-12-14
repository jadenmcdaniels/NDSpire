# M7: the SRAM mover (src/core/sram/sram.c, gpSP r19's) on the simulated MMU of the builds that are not the
# calculator's: the tables, the record, the verification, the undo, the copy back, the put-back of every SRAM byte, the
# checksum at stop, the refusals and the trap on its SRAM addresses. ARM (qemu): the mover works on 32-bit addresses.
SUITE_sram_map_SRCS   := tests/suites/sram_map/sram_map.c src/core/sram/sram.c
SUITE_sram_map_TARGET := arm
SUITE_sram_map_INC    := src/core/sram
