# Значки «Голосовать: за» и «против» -- в стиле make_icons2.py: белые линии на
# прозрачном, холст 1080, цвет 200,200,203, толщина 46.
import sys
from PIL import Image, ImageDraw

S = 1080
C = (200, 200, 203, 255)
W = 46
OUT = sys.argv[1]


def canvas():
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im)


def line(d, pts, w=W):
    d.line(pts, fill=C, width=w, joint="curve")
    for p in (pts[0], pts[-1]):
        d.ellipse([p[0] - w / 2, p[1] - w / 2, p[0] + w / 2, p[1] + w / 2], fill=C)


def ballot(d):
    # урна снизу, как у значка голосования
    d.rounded_rectangle([290, 620, 790, 860], radius=30, outline=C, width=W)
    line(d, [(420, 620), (660, 620)], 30)


def vote_yes():
    im, d = canvas()
    ballot(d)
    d.ellipse([370, 190, 710, 530], outline=C, width=W)
    line(d, [(450, 365), (520, 435), (635, 290)], 44)
    return im


def vote_no():
    im, d = canvas()
    ballot(d)
    d.ellipse([370, 190, 710, 530], outline=C, width=W)
    line(d, [(470, 290), (610, 430)], 44)
    line(d, [(610, 290), (470, 430)], 44)
    return im


def radio2():
    # рация, как у значка «Рация», и крупная «2» справа -- второе меню команд
    im, d = canvas()
    d.rounded_rectangle([300, 400, 580, 840], radius=50, outline=C, width=W)
    line(d, [(360, 400), (360, 230)])
    for y in (530, 610, 690):
        line(d, [(370, 470 + (y - 470)), (510, y)], 30)
    line(d, [(650, 330), (700, 290), (780, 290), (820, 340), (800, 420), (650, 600), (830, 600)], 44)
    return im


def admin():
    # щит со звездой
    im, d = canvas()
    pts = [(540, 190), (820, 290), (800, 560), (540, 870), (280, 560), (260, 290)]
    d.polygon(pts, outline=C, width=W)
    import math
    cx, cy, R, r = 540, 500, 160, 68
    star = []
    for k in range(10):
        a = -math.pi / 2 + k * math.pi / 5
        rr = R if k % 2 == 0 else r
        star.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    d.polygon(star, fill=C)
    return im


for name, f in (("vote_yes", vote_yes), ("vote_no", vote_no), ("radio2", radio2), ("admin", admin)):
    f().save(f"{OUT}/icon_{name}.png")
prev = Image.new("RGBA", (S * 4 // 3, S // 3), (40, 40, 44, 255))
for i, name in enumerate(("vote_yes", "vote_no", "radio2", "admin")):
    t = Image.open(f"{OUT}/icon_{name}.png").resize((S // 3, S // 3), Image.LANCZOS)
    prev.alpha_composite(t, (i * S // 3, 0))
prev.save(f"{OUT}/preview_vote.png")
print("ok")
