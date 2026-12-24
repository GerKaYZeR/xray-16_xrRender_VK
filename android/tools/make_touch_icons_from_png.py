# -*- coding: utf-8 -*-
# Значки сенсорных кнопок из PNG пользователя (папка «Текстуры», 1080x1080) -> DDS 256x256 BGRA без сжатия, как остальные.
# Запуск: python make_touch_icons_from_png.py <папка PNG> <папка вывода> <образец DDS для заголовка>
import os
import struct
import sys

from PIL import Image

# имя DDS -> имя PNG (без расширения). Значок «Список игроков/Очки» один на «Задания» и «Таблицу игроков».
ICONS = {
    "ui_touch_ic_ammo_type": "смена типа патрон",
    "ui_touch_ic_medkit": "аптечка",
    "ui_touch_ic_bandage": "бинт",
    "ui_touch_ic_antirad": "антирад",
    "ui_touch_ic_food": "еда",
    "ui_touch_ic_reload": "перезарядка",
    "ui_touch_ic_tasks": "список игроков - очки",
    "ui_touch_ic_scores": "список игроков - очки",
    "ui_touch_ic_skin": "выбор формы",
    "ui_touch_ic_camera": "камера машины",
    "ui_touch_ic_screenshot": "скриншот",
    "ui_touch_ic_view1": "вид от первого лица",
    "ui_touch_ic_view2": "вид от второго лица",
    "ui_touch_ic_view3": "вид от третьего лица",
}

src, out, sample = sys.argv[1], sys.argv[2], sys.argv[3]
head = open(sample, 'rb').read(128)
assert struct.unpack_from('<II', head, 12) == (256, 256)
for name, png in ICONS.items():
    im = Image.open(os.path.join(src, png + '.png')).convert('RGBA').resize((256, 256), Image.LANCZOS)
    r, g, b, a = im.split()
    bgra = Image.merge('RGBA', (b, g, r, a)).tobytes()
    open(os.path.join(out, name + '.dds'), 'wb').write(head + bgra)
    print(name, '<-', png)
