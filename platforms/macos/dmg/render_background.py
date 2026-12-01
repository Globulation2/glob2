#!/usr/bin/env python3
"""Draw the disk image window's background: background.png and background@2x.png.

Run after changing the window layout in buildsys/dmg.py or the look here, and commit
the two images. Needs Pillow (tools/asset-requirements.txt).
"""
from pathlib import Path
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / 'buildsys'))
import dmg  # noqa: E402

# Finder draws icon labels black over a picture in light and dark mode alike, and the
# hint and arrow are white, so the field stays a mid tone that carries both.
TOP, BOTTOM = (86, 142, 74), (58, 116, 66)
GLOW = (255, 255, 255, 34)
INK = (255, 255, 255, 235)
SHADE = (20, 48, 24, 110)
HINT = 'Drag Glob2 to Applications to install'
# Finder may give the title bar less than buildsys/dmg.py allows; the image runs on below.
SPARE = 40
SUPERSAMPLE = 2


def render(scale):
    """The background at scale pixels a point."""
    unit = scale * SUPERSAMPLE
    width, height = dmg.CONTENT_SIZE[0] * unit, (dmg.CONTENT_SIZE[1] + SPARE) * unit
    image = Image.new('RGBA', (width, height))
    draw = ImageDraw.Draw(image)
    for y in range(height):
        t = y / (height - 1)
        draw.line([(0, y), (width, y)], fill=tuple(round(a + (b - a) * t) for a, b in zip(TOP, BOTTOM)) + (255,))

    # A soft light behind the two icons.
    glow = Image.new('RGBA', image.size, (0, 0, 0, 0))
    centre_y = dmg.APP_PLACE[1] * unit
    ImageDraw.Draw(glow).ellipse([width * 0.08, centre_y - 150 * unit, width * 0.92, centre_y + 150 * unit], fill=GLOW)
    image.alpha_composite(glow.filter(ImageFilter.GaussianBlur(70 * unit)))

    marks = Image.new('RGBA', image.size, (0, 0, 0, 0))
    pen = ImageDraw.Draw(marks)
    # The arrow from the application to the Applications folder, clear of both icons.
    reach = dmg.ICON_SIZE / 2 + 30
    start, end, y = (dmg.APP_PLACE[0] + reach) * unit, (dmg.APPLICATIONS_PLACE[0] - reach) * unit, centre_y
    head, stroke = 20 * unit, 9 * unit
    pen.line([(start, y), (end - head * 0.7, y)], fill=INK, width=stroke)
    pen.ellipse([start - stroke / 2, y - stroke / 2, start + stroke / 2, y + stroke / 2], fill=INK)
    pen.polygon([(end, y), (end - head, y - head * 0.75), (end - head, y + head * 0.75)], fill=INK)
    font = ImageFont.truetype(str(ROOT / 'content/data/fonts/sans.ttf'), 17 * unit)
    pen.text((width / 2, 78 * unit), HINT, font=font, fill=INK, anchor='mm')

    # The same marks, blurred and dropped a point, lift them off the field.
    shadow = Image.new('RGBA', image.size, SHADE[:3] + (0,))
    shadow.putalpha(marks.getchannel('A').point(lambda a: a * SHADE[3] // 255))
    image.alpha_composite(shadow.filter(ImageFilter.GaussianBlur(2 * unit)), (0, unit))
    image.alpha_composite(marks)
    return image.convert('RGB').resize((width // SUPERSAMPLE, height // SUPERSAMPLE), Image.LANCZOS)


if __name__ == '__main__':
    for scale, name in ((1, 'background.png'), (2, 'background@2x.png')):
        render(scale).save(HERE / name, optimize=True)
        print(HERE / name)
