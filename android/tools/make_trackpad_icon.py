# -*- coding: utf-8 -*-
# Значок кнопки «Тачпад» (КПК и инвентарь): DDS 256x256 BGRA без сжатия, как остальные ui_touch_ic_*.
# Запуск: python make_trackpad_icon.py <образец DDS> <выходной DDS>. Фактура берётся с образца (ui_touch_ic_zoom_in.dds).
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

K = 4  # рисуем вчетверо крупнее и уменьшаем: ровные края
DARK = (2, 16, 20)
LIGHT = (206, 206, 202)

sample = open(sys.argv[1], 'rb').read()


def p(*xy):
    return [v * K for v in xy]


light = Image.new('L', (256 * K, 256 * K), 0)
d = ImageDraw.Draw(light)
d.rounded_rectangle(p(62, 76, 194, 180), radius=14 * K, fill=255)       # корпус
d.rounded_rectangle(p(72, 86, 184, 170), radius=7 * K, fill=0)          # рамка
d.rectangle(p(72, 146, 184, 152), fill=255)                             # черта над клавишами
d.rectangle(p(125, 150, 131, 171), fill=255)                            # между клавишами
arrow = [(116, 94), (116, 138), (126, 129), (133, 143), (141, 139), (134, 126), (147, 125)]
d.polygon([(x * K, y * K) for x, y in arrow], fill=255)                 # курсор

body = Image.new('L', light.size, 0)
ImageDraw.Draw(body).rounded_rectangle(p(62, 76, 194, 180), radius=14 * K, fill=255)
outline = body.filter(ImageFilter.MaxFilter(2 * 5 * K + 1)).resize((256, 256), Image.LANCZOS)
light = light.resize((256, 256), Image.LANCZOS)

noise = Image.effect_noise((256, 256), 26).filter(ImageFilter.GaussianBlur(0.8))
grain = Image.merge('RGB', [ImageChops.add(Image.new('L', (256, 256), c - 128), noise) for c in LIGHT])
rgb = Image.composite(grain, Image.new('RGB', (256, 256), DARK), light)
r, g, b = rgb.split()
open(sys.argv[2], 'wb').write(sample[:128] + Image.merge('RGBA', (b, g, r, outline)).tobytes())
