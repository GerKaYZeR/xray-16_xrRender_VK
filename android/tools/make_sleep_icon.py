"""Draws ui_touch_ic_sleep.dds (bed) in the style of the other touch icons:
256x256, white-grey glyph with a thick black outline, A8R8G8B8, same DDS header as ui_touch_ic_use.dds.

  py make_sleep_icon.py <ui_touch_ic_use.dds> <out ui_touch_ic_sleep.dds> [preview.png]
"""
import random
import sys
from PIL import Image, ImageChops, ImageDraw, ImageFilter

S = 4                      # supersampling
N = 256 * S


def p(x, y):
    return (int(x * S), int(y * S))


def glyph():
    """Mask (L) of the bed: headboard, frame, mattress, pillow, blanket, and a couple of Z letters."""
    m = Image.new("L", (N, N), 0)
    d = ImageDraw.Draw(m)
    # frame rails and legs
    d.rounded_rectangle([p(52, 150), p(204, 164)], radius=6 * S, fill=255)      # bed frame
    d.rounded_rectangle([p(52, 118), p(66, 190)], radius=5 * S, fill=255)       # headboard post
    d.rounded_rectangle([p(190, 140), p(204, 190)], radius=5 * S, fill=255)     # footboard post
    # mattress
    d.rounded_rectangle([p(66, 126), p(190, 150)], radius=8 * S, fill=255)
    # pillow
    d.rounded_rectangle([p(72, 108), p(112, 128)], radius=9 * S, fill=255)
    # blanket on top of the mattress (cut-out stripe so it reads as a separate layer)
    d2 = ImageDraw.Draw(m)
    d2.line([p(122, 128), p(122, 150)], fill=0, width=3 * S)
    # Z letters, rising to the right of the pillow
    def z(x, y, s):
        pts = [p(x, y), p(x + s, y), p(x, y + s), p(x + s, y + s)]
        d.line(pts, fill=255, width=max(3, int(s / 4)) * S, joint="curve")
    z(150, 88, 24)
    z(176, 64, 18)
    z(196, 46, 12)
    return m


def main():
    src, out = sys.argv[1], sys.argv[2]
    preview = sys.argv[3] if len(sys.argv) > 3 else None
    g = glyph()
    # centre the glyph's bounding box on the canvas
    bbox = g.getbbox()
    cx = (bbox[0] + bbox[2]) // 2
    cy = (bbox[1] + bbox[3]) // 2
    g = ImageChops.offset(g, N // 2 - cx, N // 2 - cy)
    # black outline: dilate the glyph
    outline = g.filter(ImageFilter.MaxFilter(2 * 9 * S + 1))
    outline = outline.filter(ImageFilter.GaussianBlur(S * 0.8))
    # grey-white fill with a little grain, like the other icons
    rnd = random.Random(7)
    grain = Image.effect_noise((N, N), 24).convert("L")
    fill = Image.new("L", (N, N), 232)
    fill = ImageChops.subtract(fill, ImageChops.multiply(grain, Image.new("L", (N, N), 40)).point(lambda v: v // 4))
    rgba = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    black = Image.new("RGBA", (N, N), (6, 6, 6, 255))
    rgba.paste(black, (0, 0), outline)
    white = Image.merge("RGBA", (fill, fill, fill, Image.new("L", (N, N), 255)))
    rgba.paste(white, (0, 0), g.filter(ImageFilter.GaussianBlur(S * 0.5)))
    img = rgba.resize((256, 256), Image.LANCZOS)
    if preview:
        bg = Image.new("RGBA", img.size, (40, 40, 60, 255))
        bg.alpha_composite(img)
        bg.save(preview)
    header = open(src, "rb").read(128)
    # A8R8G8B8 in memory is B, G, R, A
    r, gch, b, a = img.split()
    data = Image.merge("RGBA", (b, gch, r, a)).tobytes()
    open(out, "wb").write(header + data)


if __name__ == "__main__":
    main()
