#!/usr/bin/env python3
"""Stamp an app image for TapKey's core: the CRC-16 of its first `length`
bytes (from the header, core/layout.h), little-endian, right after them.

  apphex.py app.bin app.hex

app.bin is `avr-objcopy -O binary -R .eeprom` of the linked app, from 0.
Checks the header's magic and that the image fits below the core.
"""
import sys

APP_MAGIC, APP_LENGTH, APP_END = 0xB8, 0xBA, 0x7000


def crc16(data, crc=0xFFFF):          # avr-libc's _crc16_update (poly 0xA001)
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def ihex(data, base=0):
    out = []
    for at in range(0, len(data), 16):
        chunk = data[at:at + 16]
        a = base + at
        rec = bytes([len(chunk), a >> 8, a & 0xFF, 0]) + chunk
        out.append(':%s%02X' % (rec.hex().upper(), -sum(rec) & 0xFF))
    out.append(':00000001FF')
    return '\n'.join(out) + '\n'


def main():
    img = bytearray(open(sys.argv[1], 'rb').read())
    if img[APP_MAGIC:APP_MAGIC + 2] != b'TK':
        sys.exit('no TK magic at 0x%X' % APP_MAGIC)
    n = img[APP_LENGTH] | img[APP_LENGTH + 1] << 8
    if n != len(img):
        sys.exit('header says %d bytes, image has %d' % (n, len(img)))
    if n + 2 > APP_END:
        sys.exit('app too big: %d bytes of %d' % (n + 2, APP_END))
    c = crc16(img)
    img += bytes([c & 0xFF, c >> 8])
    open(sys.argv[2], 'w').write(ihex(img))
    print('app: %d bytes of %d' % (len(img), APP_END))


if __name__ == '__main__':
    main()
