cmake_minimum_required(VERSION 3.20.0)

# The nice!nano board definition lives in this repository.
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_LIST_DIR})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(rf4ce_scanner)

target_sources(app PRIVATE
	src/main.c
	src/radio.c
	src/usb_serial.c
	src/led.c
	src/ccm.c
	src/mac.c
	src/target.c
	src/handover.c
	src/vendor_link.c
	src/store.c
	src/keys.c
	src/hid.c
)
