# Written from scratch for NDSpire to test clean-room msfs (FAT12/FAT16/FAT32 + exFAT + MBR/EBR/GPT).
MSFS_DIR := third_party/nspire-usbms/msfs
SUITE_msfs_SRCS   := tests/suites/msfs/msfs_test.c tests/suites/msfs/msfs_model.c \
    $(addprefix $(MSFS_DIR)/,msfs_utf.c msfs_part.c msfs_fat.c msfs_exfat.c msfs_vol.c)
SUITE_msfs_TARGET := host arm
SUITE_msfs_INC    := $(MSFS_DIR)
# (jump-misses-init: a goto past an initialiser to an exit that frees it is how msfs_open came to free garbage)
SUITE_msfs_CFLAGS := -D_POSIX_C_SOURCE=200809L -Werror=jump-misses-init
