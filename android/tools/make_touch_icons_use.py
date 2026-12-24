# Значки кнопок «Аптечка», «Бинт», «Антирад», «Еда», «Перезарядка», «Задания» -- в стиле прочих
# (светло-серые плоские знаки 200,200,203 на прозрачном, 256x256, DDS BGRA без сжатия).
# Запуск: python make_icons_use.py <папка_вывода> [исходный_dds_для_заголовка]
import math, sys, struct
from PIL import Image, ImageDraw

S = 1024
C = (200, 200, 203, 255)
W = 70
OUT = sys.argv[1]


def canvas():
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im)


def line(d, pts, w=W):
    d.line(pts, fill=C, width=w, joint="curve")
    for p in (pts[0], pts[-1]):
        d.ellipse([p[0] - w / 2, p[1] - w / 2, p[0] + w / 2, p[1] + w / 2], fill=C)


def plus(d, cx, cy, arm, w):
    d.rounded_rectangle([cx - w / 2, cy - arm, cx + w / 2, cy + arm], radius=w * 0.2, fill=C)
    d.rounded_rectangle([cx - arm, cy - w / 2, cx + arm, cy + w / 2], radius=w * 0.2, fill=C)


def medkit():
    im, d = canvas()
    d.rounded_rectangle([150, 290, 874, 850], radius=90, outline=C, width=W)
    d.rounded_rectangle([370, 170, 654, 290], radius=50, outline=C, width=W - 14)
    plus(d, 512, 570, 150, 90)
    return im


def bandage():
    # рулон бинта: две «катушки» по краям и полоса с крестом
    im, d = canvas()
    layer = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    ld.rounded_rectangle([120, 330, 904, 694], radius=170, outline=C, width=W)
    ld.rounded_rectangle([335, 330, 689, 694], radius=0, outline=C, width=W - 20)
    plus(ld, 512, 512, 90, 56)
    for x in (205, 819):
        ld.ellipse([x - 40, 512 - 40, x + 40, 512 + 40], fill=C)
    layer = layer.rotate(35, resample=Image.BICUBIC, center=(512, 512))
    im.alpha_composite(layer)
    return im


def antirad():
    # знак радиации: три сектора и центр
    im, d = canvas()
    cx, cy = 512, 512
    R, r = 380, 120
    for k in range(3):
        a0 = -90 + k * 120 - 30
        d.pieslice([cx - R, cy - R, cx + R, cy + R], a0 + 4, a0 + 56, fill=C)
    d.ellipse([cx - 135, cy - 135, cx + 135, cy + 135], fill=(0, 0, 0, 0))
    # вырезаем центр и рисуем кольцо вокруг точки
    d.ellipse([cx - 135, cy - 135, cx + 135, cy + 135], fill=(0, 0, 0, 0))
    d.ellipse([cx - 95, cy - 95, cx + 95, cy + 95], fill=C)
    return im


def food():
    # консервная банка с кольцом
    im, d = canvas()
    d.ellipse([220, 190, 804, 400], outline=C, width=W - 14)
    d.line([(220, 295), (220, 760)], fill=C, width=W - 14)
    d.line([(804, 295), (804, 760)], fill=C, width=W - 14)
    d.arc([220, 660, 804, 870], 0, 180, fill=C, width=W - 14)
    d.rounded_rectangle([300, 520, 724, 650], radius=30, fill=C)
    d.ellipse([440, 255, 584, 335], outline=C, width=28)
    return im


def reload():
    # магазин с круговой стрелкой
    im, d = canvas()
    d.polygon([(400, 200), (624, 200), (680, 640), (610, 660), (350, 640)], fill=C)
    d.rounded_rectangle([330, 640, 700, 730], radius=30, fill=C)
    for y in (280, 400, 520):
        d.rectangle([440, y, 584, y + 28], fill=(0, 0, 0, 0))
    box = [110, 110, 914, 914]
    d.arc(box, 30, 150, fill=C, width=64)
    d.arc(box, 210, 330, fill=C, width=64)
    for ang in (150, 330):
        a = math.radians(ang)
        px, py = 512 + 402 * math.cos(a), 512 + 402 * math.sin(a)
        t = a + math.pi / 2
        pts = [(px + 70 * math.cos(t), py + 70 * math.sin(t)),
               (px - 70 * math.cos(t), py - 70 * math.sin(t)),
               (px + 95 * math.cos(a + math.pi / 2 * 0 + 0), py + 95 * math.sin(a))]
        d.polygon([(px + 80 * math.cos(t) , py + 80 * math.sin(t)), (px - 80 * math.cos(t), py - 80 * math.sin(t)),
                   (px + 95 * math.cos(t + math.pi / 2), py + 95 * math.sin(t + math.pi / 2))], fill=C)
    return im


def tasks():
    # блокнот со строками
    im, d = canvas()
    d.rounded_rectangle([230, 170, 794, 870], radius=60, outline=C, width=W - 10)
    d.rounded_rectangle([400, 120, 624, 240], radius=40, fill=C)
    for y in (400, 540, 680):
        d.ellipse([320, y - 28, 376, y + 28], fill=C)
        line(d, [(450, y), (700, y)], 46)
    return im


ICONS = {"medkit": medkit, "bandage": bandage, "antirad": antirad, "food": food, "reload": reload, "tasks": tasks}

# заголовок DDS -- как у прочих значков (256x256, BGRA, без мипов)
HDR = open(sys.argv[2], "rb").read(128)


def save_dds(im, path):
    im = im.resize((256, 256), Image.LANCZOS)
    r, g, b, a = im.split()
    bgra = Image.merge("RGBA", (b, g, r, a)).tobytes()
    open(path, "wb").write(HDR[:128] + bgra)


if __name__ == "__main__":
    sheet = Image.new("RGBA", (256 * len(ICONS), 256), (60, 60, 66, 255))
    for i, (name, f) in enumerate(ICONS.items()):
        im = f()
        save_dds(im, f"{OUT}/ui_touch_ic_{name}.dds")
        sheet.alpha_composite(im.resize((256, 256), Image.LANCZOS), (i * 256, 0))
    sheet.save(f"{OUT}/preview_use.png")
    print("ok")
