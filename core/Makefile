# KeeTap's core: the bootloader in the 32U4's 4 KB boot section (hfuse 0xD8).
#
#   make            -> keetap-core.hex (and .elf)
#
# Install it with an ISP programmer (it replaces Caterina, which nothing
# running on the chip can).
# (No -mrelax: avr-ld 2.x segfaults on the core's placed sections with it.)
MCU     = atmega32u4
F_CPU   = 16000000
CC      = avr-gcc
CFLAGS  = -mmcu=$(MCU) -DF_CPU=$(F_CPU)UL -Os -std=gnu99 -Wall -Wextra \
          -ffunction-sections -fdata-sections -fno-inline-small-functions \
          -fno-move-loop-invariants -fno-tree-vrp -fno-optimize-sibling-calls -mstrict-X
CORE_START = 0x7000
CORE_TABLE = 0x7FE0
APP_RAM    = 0x200
LDFLAGS = -mmcu=$(MCU) -nostartfiles -Wl,--gc-sections \
          -Wl,--section-start=.text=$(CORE_START) \
          -Wl,--section-start=.coretab=$(CORE_TABLE) -Wl,-u,coretab \
          -Wl,--section-start=.data=0x800100
SRC     = core.c usb.c coretab.S

all: keetap-core.hex

# the size in its room below the table; no .data (there is no C runtime to
# copy it); the core's RAM below APP_RAM
keetap-core.elf: $(SRC) layout.h core.h usb.h Makefile
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(SRC)
	@avr-size -A $@ | awk '$$1==".text"{t=$$2} $$1==".data"{d=$$2} END { \
	  room = $(CORE_TABLE) - $(CORE_START); \
	  print "core: " t " bytes of " room " (table at $(CORE_TABLE))"; \
	  if (t > room) { print "core too big"; exit 1 } \
	  if (d) { print ".data not allowed: no C runtime"; exit 1 } }'
	@top=$$(avr-nm -n $@ | awk '$$1 ~ /^0080/ {a=$$1} END {print a}'); \
	  printf 'core RAM: up to 0x%x (app from $(APP_RAM))\n' $$((0x$$top - 0x800000)); \
	  [ $$((0x$$top - 0x800000)) -le $$(($(APP_RAM))) ] || { echo "core RAM over APP_RAM"; exit 1; }

keetap-core.hex: keetap-core.elf
	avr-objcopy -O ihex -R .eeprom -R .noinit $< $@

clean:
	$(RM) keetap-core.elf keetap-core.hex

.PHONY: all clean
