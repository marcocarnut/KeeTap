# TapKey: build the core and the app, and put them on a Beetle by ISP.
#
#   make                 the core (core/), the app (app/), the test apps (test/)
#   make test            the core's simulator tests
#   make isp-info        ISP: read the signature, fuses and lock bits
#   make flash           ISP: erase the chip, write core + app, verify
#   tools/tk.py info     talk to the board over /dev/hidraw afterwards
#   make fuses           ISP: write the fuses TapKey expects (normally not
#                        needed: they are the Beetle's own)
#
# The programmer is DigiISP, a USBasp clone. The chip erase also wipes the
# EEPROM (EESAVE is off). Lock bits are left open while we develop (M7
# closes them).
PROG    ?= usbasp-clone
AVRDUDE  = avrdude -c $(PROG) -p m32u4
# lfuse: 16 MHz crystal, no CKDIV8; hfuse: 4 KB boot section, BOOTRST,
# EESAVE off, SPIEN; efuse: BOD at 2.6 V, HWBE off
LFUSE    = 0xFF
HFUSE    = 0xD8
EFUSE    = 0xCB

CORE     = core/tapkey-core.hex
APP      = app/tapkey.hex
FULL     = tapkey-full.hex

all:
	$(MAKE) -C core
	$(MAKE) -C app
	$(MAKE) -C test

test: all
	$(MAKE) -C test test
	python3 agent/test_agent.py

# the core and an app as one image: the app's records, then the core's
$(FULL): all
	grep -v ':00000001FF' $(APP) > $@
	cat $(CORE) >> $@

isp-info:
	$(AVRDUDE) -U signature:r:-:h -U lfuse:r:-:h -U hfuse:r:-:h -U efuse:r:-:h -U lock:r:-:h

flash: $(FULL)
	$(AVRDUDE) -e -U flash:w:$(FULL):i

fuses:
	$(AVRDUDE) -U lfuse:w:$(LFUSE):m -U hfuse:w:$(HFUSE):m -U efuse:w:$(EFUSE):m

clean:
	$(MAKE) -C core clean
	$(MAKE) -C test clean
	$(RM) $(FULL)

.PHONY: all test isp-info flash fuses clean
