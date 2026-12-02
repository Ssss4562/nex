from PIL import Image, ImageDraw, ImageFont
f = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf', 13)
out = []
for c in range(128):
    img = Image.new('L', (8,16), 0)
    d = ImageDraw.Draw(img)
    if 32 <= c < 127:
        d.text((0,-2), chr(c), font=f, fill=255)
    rows=[]
    for y in range(16):
        b=0
        for x in range(8):
            if img.getpixel((x,y))>110: b|=0x80>>x
        rows.append(b)
    out.append(rows)
with open('include/font8x16.h','w') as fh:
    fh.write('#pragma once\n#include <stdint.h>\nstatic const uint8_t font8x16[128][16] = {\n')
    for c,rows in enumerate(out):
        fh.write('  {'+','.join('0x%02X'%r for r in rows)+'},\n')
    fh.write('};\n')
