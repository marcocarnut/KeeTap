#!/bin/sh
# Copy the tested ECC from ../microecc (micro-ecc with our AVR changes, the
# generated asm, the comb) into app/ecc/. Run after changing it there.
set -e
cd "$(dirname "$0")/.."
M=../microecc
cp $M/micro-ecc/uECC.c $M/micro-ecc/uECC.h $M/micro-ecc/uECC_vli.h $M/micro-ecc/types.h \
   $M/micro-ecc/platform-specific.inc $M/micro-ecc/curve-specific.inc $M/micro-ecc/asm_avr.inc \
   $M/micro-ecc/asm_avr_mult_square.inc $M/micro-ecc/barrett_n_p256.inc $M/micro-ecc/comb_p256.inc \
   $M/micro-ecc/comb_table.h $M/p256asm/p256_reduce.S $M/p256asm/mul256.S app/ecc/
echo "app/ecc/ <- $M at $(git -C $M log --oneline -1)"
