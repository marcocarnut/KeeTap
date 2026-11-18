# The core's tests (M1): a test app, and test_core.py driving the core and
# the app in simavr-softusb's sim32u4 over USB/IP (no root needed).
#
#   make            the core and the test apps
#   make test       run the tests (needs ../../simavr-softusb/harness/sim32u4)
CC      = avr-gcc
MCU     = atmega32u4
F_CPU   = 16000000
CFLAGS  = -mmcu=$(MCU) -DF_CPU=$(F_CPU)UL -Os -std=gnu99 -Wall -Wextra \
          -ffunction-sections -fdata-sections -I../core -I.
APPLINK = -nostartfiles -Wl,--gc-sections -Wl,--section-start=.data=0x800200
APPSRC  = ../app/apphdr.S ../app/coreapi.S

all: core testapp1.hex testapp2.hex

core:
	$(MAKE) -C ../core

# two versions of the same app, to tell an update took
testapp%.elf: testapp.c $(APPSRC) ../core/layout.h ../core/core.h Makefile
	$(CC) $(CFLAGS) -DAPP_VER=$* $(APPLINK) -o $@ $(APPSRC) testapp.c

testapp%.hex: testapp%.elf
	avr-objcopy -O binary -R .eeprom -R .noinit $< $(@:.hex=.bin)
	python3 ../app/apphex.py $(@:.hex=.bin) $@

test: all
	python3 test_core.py

clean:
	$(RM) testapp*.elf testapp*.bin testapp*.hex

.PHONY: all core test clean

.SECONDARY:
