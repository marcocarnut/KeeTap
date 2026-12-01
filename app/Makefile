# KeeTap's app: DigiMacro's C app on KeeTap's core.
#
#   make            keetap.hex (with its CRC), keetap.elf
#   make PAD_PROBE=1   the same with a verb (0x7E) giving the pad's live
#                   readings, for tuning: never for real use
#   make RNG_PROBE=1   raw entropy samples (0x7B ADC, 0x7C watchdog
#                   intervals; 0x7A the pool's own samples, 0x79 the boot's
#                   watchdog intervals, 0x78 the pool's status and output)
#                   for measuring it: never for real use
#   make RNG_SIM_NOISE=1  noise added to the bandgap, for the simulator's
#                   tests only (its ADC has none): never for a board
CC      = avr-gcc
MCU     = atmega32u4
F_CPU   = 16000000
APP_VER = 23
CFLAGS  = -mmcu=$(MCU) -DF_CPU=$(F_CPU)UL -Os -std=gnu99 -Wall -Wextra \
          -Wno-unused-parameter -ffunction-sections -fdata-sections \
          -mcall-prologues -I../core -I. -DAPP_VER=$(APP_VER) \
          $(if $(PAD_PROBE),-DPAD_PROBE=1) $(if $(RNG_PROBE),-DRNG_PROBE=1) $(if $(RNG_SIM_NOISE),-DRNG_SIM_NOISE=1) $(ECCFLAGS)
# micro-ecc as measured in ../microecc: P-256 only, our asm and the comb
ECCFLAGS = -DuECC_SUPPORTS_secp160r1=0 -DuECC_SUPPORTS_secp192r1=0 \
          -DuECC_SUPPORTS_secp224r1=0 -DuECC_SUPPORTS_secp256k1=0 \
          -DuECC_OPTIMIZATION_LEVEL=2 -DuECC_SQUARE_FUNC=1 \
          -DuECC_AVR_ASM_P256_REDUCE=1 -DuECC_P256_BARRETT_N=1 \
          -DuECC_AVR_BLOCK_MULT=1 -DuECC_P256_COMB=1 -DuECC_ENABLE_VLI_API=1 -Iecc
APPLINK = -nostartfiles -Wl,--gc-sections -Wl,--section-start=.data=0x800200
SRC     = apphdr.S coreapi.S keetap.c hidusb.c rng.c xtea.S ascon_permute.S \
          signer.c ecc/uECC.c ecc/p256_reduce.S ecc/mul256.S
HDRS    = ../core/layout.h ../core/core.h hidusb.h xtea.h keymap_us.h rng.h signer.h clocklearn.h

all: keetap.hex

keetap.elf: $(SRC) $(HDRS) Makefile
	$(CC) $(CFLAGS) $(APPLINK) -o $@ $(SRC)

keetap.hex: keetap.elf
	avr-objcopy -O binary -R .eeprom -R .noinit $< keetap.bin
	python3 apphex.py keetap.bin $@

clean:
	$(RM) keetap.elf keetap.bin keetap.hex

.PHONY: all clean
