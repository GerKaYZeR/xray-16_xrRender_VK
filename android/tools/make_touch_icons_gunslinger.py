# -*- coding: utf-8 -*-
# Значки сенсорных кнопок действий Gunslinger: белые линии на прозрачном, холст 1080 (как make_touch_icons_mp.py),
# затем DDS 256x256 BGRA без сжатия с заголовком образца.
# Запуск: python make_gs_icons.py <папка вывода PNG> <образец DDS> <папка DDS>
import math
import struct
import sys

from PIL import Image, ImageDraw

S = 1080
C = (200, 200, 203, 255)
W = 46


def canvas():
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im)


def line(d, pts, w=W):
    d.line(pts, fill=C, width=w, joint="curve")
    for p in (pts[0], pts[-1]):
        d.ellipse([p[0] - w / 2, p[1] - w / 2, p[0] + w / 2, p[1] + w / 2], fill=C)


def arc(d, box, a0, a1, w=W):
    d.arc(box, a0, a1, fill=C, width=w)


def arrow_head(d, tip, ang, size=110, w=W):
    # наконечник стрелки: tip -- остриё, ang -- куда смотрит остриё (радианы)
    for da in (math.radians(150), math.radians(-150)):
        a = ang + da
        line(d, [tip, (tip[0] + size * math.cos(a), tip[1] + size * math.sin(a))], w)


def grenade():
    im, d = canvas()
    # корпус
    d.ellipse([270, 360, 710, 800], outline=C, width=W)
    # насечки
    line(d, [(400, 470), (580, 470)], 30)
    line(d, [(360, 580), (620, 580)], 30)
    line(d, [(400, 690), (580, 690)], 30)
    # горловина и рычаг
    d.rounded_rectangle([420, 250, 560, 370], radius=20, outline=C, width=W)
    line(d, [(560, 290), (760, 260), (800, 340)], 40)
    # кольцо чеки
    d.ellipse([620, 130, 760, 270], outline=C, width=34)
    # быстро: две чёрточки скорости слева
    line(d, [(110, 520), (210, 520)], 34)
    line(d, [(80, 620), (190, 620)], 34)
    return im


def kick():
    im, d = canvas()
    # ботинок: голенище, носок, подошва
    d.polygon([(300, 250), (520, 250), (540, 560), (800, 640), (850, 760), (850, 820), (260, 820), (300, 560)],
              outline=C, width=W)
    line(d, [(290, 735), (850, 735)], 34)
    # удар: «звезда» впереди носка
    cx, cy = 930, 560
    for k in range(8):
        a = k * math.pi / 4
        line(d, [(cx + 30 * math.cos(a), cy + 30 * math.sin(a)), (cx + 100 * math.cos(a), cy + 100 * math.sin(a))], 28)
    return im


def alter_zoom():
    im, d = canvas()
    # прицельное кольцо с перекрестием
    d.ellipse([230, 230, 850, 850], outline=C, width=W)
    line(d, [(540, 300), (540, 470)], 34)
    line(d, [(540, 610), (540, 780)], 34)
    line(d, [(300, 540), (470, 540)], 34)
    line(d, [(610, 540), (780, 540)], 34)
    d.ellipse([515, 515, 565, 565], fill=C)
    # две стрелки по кругу -- смена прицела
    arc(d, [120, 120, 960, 960], 200, 260, 34)
    arrow_head(d, (330, 160), math.radians(-30), 90, 34)
    arc(d, [120, 120, 960, 960], 20, 80, 34)
    arrow_head(d, (750, 920), math.radians(150), 90, 34)
    return im


def sun(d, cx, cy, r=130, ray0=190, ray1=290, w=40):
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=C, width=w)
    for k in range(8):
        a = k * math.pi / 4
        line(d, [(cx + (r + ray0 - 130) * math.cos(a), cy + (r + ray0 - 130) * math.sin(a)),
                 (cx + (r + ray1 - 130) * math.cos(a), cy + (r + ray1 - 130) * math.sin(a))], w)


def brightness_plus():
    im, d = canvas()
    sun(d, 440, 440)
    line(d, [(720, 760), (940, 760)], 46)
    line(d, [(830, 650), (830, 870)], 46)
    return im


def brightness_minus():
    im, d = canvas()
    sun(d, 440, 440)
    line(d, [(720, 760), (940, 760)], 46)
    return im


def gun_side(d, x0=210, y0=540):
    # силуэт оружия сбоку: ствол, ствольная коробка, рукоять
    d.rounded_rectangle([x0, y0, x0 + 520, y0 + 110], radius=20, outline=C, width=W)
    d.polygon([(x0 + 330, y0 + 110), (x0 + 470, y0 + 110), (x0 + 430, y0 + 330), (x0 + 300, y0 + 330)],
              outline=C, width=W)
    line(d, [(x0 + 520, y0 + 55), (x0 + 700, y0 + 55)], 40)


def torch():
    im, d = canvas()
    gun_side(d, 130, 560)
    # лучи света из-под ствола
    for dy, dx in ((-190, 130), (-90, 190), (10, 210)):
        line(d, [(850, 600), (850 + dx, 600 + dy - 40)], 34)
    return im


def laser():
    im, d = canvas()
    gun_side(d, 110, 470)
    # луч лазера и точка на цели
    line(d, [(830, 525), (900, 525)], 30)
    line(d, [(940, 525), (990, 525)], 30)
    d.ellipse([930, 640, 1030, 740], fill=C)
    return im


def freelook():
    im, d = canvas()
    # глаз
    d.ellipse([260, 360, 820, 720], outline=C, width=W)
    d.ellipse([420, 410, 660, 670], outline=C, width=W)
    d.ellipse([500, 490, 580, 570], fill=C)
    # стрелки влево и вправо
    line(d, [(90, 540), (230, 540)], 40)
    arrow_head(d, (90, 540), math.pi, 90, 40)
    line(d, [(850, 540), (990, 540)], 40)
    arrow_head(d, (990, 540), 0, 90, 40)
    return im


ICONS = {
    "quick_grenade": grenade,
    "quick_kick": kick,
    "wpn_zoom_alter": alter_zoom,
    "scope_brightness_plus": brightness_plus,
    "scope_brightness_minus": brightness_minus,
    "wpn_torch": torch,
    "wpn_laser": laser,
    "freelook": freelook,
}

if __name__ == "__main__":
    out_png, sample, out_dds = sys.argv[1], sys.argv[2], sys.argv[3]
    head = open(sample, "rb").read(128)
    assert struct.unpack_from("<II", head, 12) == (256, 256)
    names = list(ICONS)
    sheet = Image.new("RGBA", (S // 3 * 4, S // 3 * 2), (40, 40, 44, 255))
    for i, n in enumerate(names):
        im = ICONS[n]()
        im.save(f"{out_png}/icon_{n}.png")
        sheet.alpha_composite(im.resize((S // 3, S // 3), Image.LANCZOS), ((i % 4) * S // 3, (i // 4) * S // 3))
        sm = im.resize((256, 256), Image.LANCZOS)
        r, g, b, a = sm.split()
        open(f"{out_dds}/ui_touch_ic_mod_{n}.dds", "wb").write(head + Image.merge("RGBA", (b, g, r, a)).tobytes())
    sheet.save(f"{out_png}/preview_gs.png")
    print("ok", names)
