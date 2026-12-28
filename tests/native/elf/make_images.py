# Writes ndk_images_data.h, the files that ndk_images.c decodes: python make_images.py > ndk_images_data.h
# PNG and GIF are built here from the specifications; JPEG and WebP by Pillow (12.2).
import io, struct, sys, zlib
from PIL import Image

def chunk(kind, data): return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
def png(w, h, depth, color, rows, extra=b''):
    raw = b''.join(b'\0' + bytes(r) for r in rows)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, depth, color, 0, 0, 0)) + extra +
            chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))

def lzw(pixels):  # 2-bit symbols, never compressed: a clear code before the table grows
    bits, n = 0, 0
    def put(code):
        nonlocal bits, n
        bits |= code << n; n += 3
    for i, p in enumerate(pixels):
        if i % 2 == 0: put(4)
        put(p)
    put(5)
    data = bits.to_bytes((n + 7) // 8, 'little')
    return b'\x02' + bytes([len(data)]) + data + b'\0'
def frame(x, y, w, h, pixels, delay, disposal, transparent=False):
    # Colours: 0 red, 1 green, 2 blue, 3 white; a local table makes 3 transparent when asked.
    return (b'\x21\xf9\x04' + bytes([disposal << 2 | transparent]) + struct.pack('<H', delay) + b'\x03\0' +
            b'\x2c' + struct.pack('<HHHHB', x, y, w, h, 0) + lzw(pixels))

def rgba(x, y): return (x * 50, y * 60, (x + y) * 20, 255 - x * 40)
images = {}
images['png'] = png(5, 4, 8, 6, [[c for x in range(5) for c in rgba(x, y)] for y in range(4)])
images['opaque'] = png(4, 4, 8, 2, [[c for x in range(4) for c in rgba(x, y)[:3]] for y in range(4)])
images['gray'] = png(4, 2, 8, 0, [[(y * 4 + x) * 30 for x in range(4)] for y in range(2)])
images['deep'] = png(2, 2, 16, 2, [[0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0]] * 2)
# Display P3's chromaticities, and no gAMA: sRGB's transfer function. White, red, green, blue.
p3 = struct.pack('>8I', 31270, 32900, 68000, 32000, 26500, 69000, 15000, 6000)
images['p3'] = png(2, 1, 8, 2, [[255, 0, 0, 128, 128, 128]], chunk(b'cHRM', p3))
images['huge'] = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 100000, 90000, 8, 6, 0, 0, 0)) +
                  chunk(b'IDAT', zlib.compress(b'\0' * 1000)) + chunk(b'IEND', b''))
R, G, B, W = range(4)
images['gif'] = (b'GIF89a' + struct.pack('<HHBBB', 4, 4, 0xF1, 0, 0) + bytes([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255]) +
                 b'\x21\xff\x0bNETSCAPE2.0\x03\x01\x03\0\0' + frame(0, 0, 4, 4, [R] * 16, 10, 1) +
                 frame(0, 0, 2, 2, [B, W, W, B], 5, 1, True) + frame(2, 2, 2, 2, [G] * 4, 7, 3) +
                 frame(3, 0, 1, 4, [W] * 4, 300, 3) + frame(0, 3, 1, 1, [G], 1, 2) + b';')
# Red over blue once turned: EXIF orientation 6, the file's left becoming the top.
picture = Image.new('RGB', (32, 16), (255, 0, 0)); picture.paste((0, 0, 255), (16, 0, 32, 16))
exif = Image.Exif(); exif[0x0112] = 6
out = io.BytesIO(); picture.save(out, 'JPEG', quality=95, subsampling=0, exif=exif); images['jpeg'] = out.getvalue()
picture = Image.new('RGBA', (5, 4)); picture.putdata([rgba(x, y) for y in range(4) for x in range(5)])
out = io.BytesIO(); picture.save(out, 'WEBP', lossless=True, exact=True); images['webp'] = out.getvalue()

print('// Written by make_images.py.')
for name, data in images.items():
    print('static const unsigned char k_%s[] = {' % name)
    for i in range(0, len(data), 32): print('    ' + ','.join(str(b) for b in data[i:i + 32]) + ',')
    print('};')
