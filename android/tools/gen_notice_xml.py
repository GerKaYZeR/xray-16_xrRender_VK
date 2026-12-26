# -*- coding: utf-8 -*-
# Разметка окон ui_mobile_notice.script («Отправить логи», вылет, перезапуск) и
# ui_mobile_remote.script (рамка, области текста и кнопки). Рамка -- ui_frame_error 510x240; тёмный
# прямоугольник внутри неё -- x 416..757, y 300..411 (измерено по снимкам бетатестеров 25.10), левее -- ржавая панель.
# Текст -- внутри тёмного прямоугольника; кнопки -- внизу: btn_3 (третья и как левый
# край ряда окон с сайта), btn_1 и btn_2. 4:3 и 16:9 (ширина и x -- 0.75 от центра).
# Запуск: python3 android/tools/gen_notice_xml.py <папка>
import os
import sys

COL = (216, 186, 140)
OUT = sys.argv[1]


def build(wide):
    k = 0.75 if wide else 1.0

    def X(x):
        return int(round(512 + k * (x - 512)))

    def W(w):
        return int(round(w * k))

    def col(c):
        return 'r="%d" g="%d" b="%d"' % c

    BG_X, BG_Y, BG_W, BG_H = 257, 259, 510, 240
    TX, TW = 420, 333          # область текста внутри тёмного прямоугольника
    s = []
    s.append('<w>')
    s.append('\t<!-- Окна ui_mobile_notice.script и ui_mobile_remote.script: «Отправить логи», вылет, перезапуск. -->')
    s.append('\t<!-- Создано gen_notice_xml.py. -->')
    s.append('\t<notice>')
    s.append('\t\t<background x="%d" y="%d" width="%d" height="%d" stretch="1">' % (X(BG_X), BG_Y, W(BG_W), BG_H))
    s.append('\t\t\t<texture>ui_frame_error</texture>')
    s.append('\t\t</background>')
    # текст: скрипт уменьшает шрифт, пока не влезет (mobile_notice:fit_text)
    s.append('\t\t<text x="%d" y="%d" width="%d" height="66" complex_mode="1">' % (X(TX), 303, W(TW)))
    s.append('\t\t\t<text font="letterica18" %s align="c" vert_align="c"/>' % col(COL))
    s.append('\t\t</text>')
    s.append('\t\t<btn_3 x="%d" y="%d" width="%d" height="26">' % (X(429), 440, W(130)))
    s.append('\t\t\t<text font="letterica16" %s align="c">ui_mobile_btn_ok</text>' % col(COL))
    s.append('\t\t\t<texture>ui_button_ordinary</texture>')
    s.append('\t\t</btn_3>')
    s.append('\t\t<btn_1 x="%d" y="%d" width="%d" height="26">' % (X(563), 440, W(84)))
    s.append('\t\t\t<text font="letterica16" %s align="c">ui_mobile_btn_send</text>' % col(COL))
    s.append('\t\t\t<texture>ui_button_ordinary</texture>')
    s.append('\t\t</btn_1>')
    s.append('\t\t<btn_2 x="%d" y="%d" width="%d" height="26">' % (X(651), 440, W(84)))
    s.append('\t\t\t<text font="letterica16" %s align="c">ui_mobile_btn_ok</text>' % col(COL))
    s.append('\t\t\t<texture>ui_button_ordinary</texture>')
    s.append('\t\t</btn_2>')
    s.append('\t</notice>')
    s.append('</w>')
    return "\n".join(s) + "\n"


for name, wide in (("ui_mobile_notice.xml", False), ("ui_mobile_notice_16.xml", True)):
    open(os.path.join(OUT, name), "w", encoding="utf-8", newline="\n").write(build(wide))
print("ok")
