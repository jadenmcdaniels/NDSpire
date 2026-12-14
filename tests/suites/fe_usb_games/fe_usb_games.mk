# fe_usb_games (make test-games; branch fe/usbdrive): NSMB played from the PC's pretend USB drive (its .ndz from
# build/ndz-usb, read in place into a FAT32 image under build/), frames equal to the goldens, its battery
# save onto the drive, kept on the calculator while the drive is out.
SUITE_fe_usb_games_SRCS   := tests/suites/fe_usb_games/fe_usb_games.c
SUITE_fe_usb_games_TARGET := host
SUITE_fe_usb_games_GAMES  := 1
