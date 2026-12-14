# The frontend's modules (src/app) against a fake platform and a fake core (fake.c): layouts, scaling, touch mapping,
# key map, pacer, config through selfstore, battery saves, game list, resampler and sound path.
SUITE_fe_units_SRCS   := tests/suites/fe_units/fe_units.c tests/suites/fe_units/fake.c \
    $(addprefix src/app/,layout.c keymap.c pacer.c config.c harvest.c selfstore.c audio.c saves.c romsrc.c gamelist.c draw.c ui.c uikit.c thumbs.c menu.c jitmode.c srammode.c clockmode.c proflog.c platform_common.c ptimer.c devices_none.c dev/dev_quiet.c dev/nspire_clock_glue.c vfs.c usbfile.c) \
    $(addprefix src/rom/,rom_cache.c ndz.c inflate.c banner.c gamedb.c) src/prof/prof.c
SUITE_fe_units_TARGET := host
SUITE_fe_units_INC    := src/app src/rom src/app/dev src/noods src/app/dev/compat
SUITE_fe_units_LIBS   := -lm
SUITE_fe_units_CFLAGS := -DNSPIRE_NO_USBMS
