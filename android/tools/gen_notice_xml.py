# -*- coding: utf-8 -*-
# Разметка окон ui_mobile_notice.script (приветствие, «Отправить логи»). Рамка -- ui_frame_error 510x240; тёмный
# прямоугольник внутри неё -- x 416..757, y 300..411 (измерено по снимкам бетатестеров 25.10), левее -- ржавая панель.
# Текст и ссылка -- внутри тёмного прямоугольника; флажок и подпись -- ниже его, флажок слева от подписи (как в окнах
# игры: подпись отдельной статикой, а не текстом самого флажка -- из-за него рисовался лишний значок); кнопки -- внизу,
# с зазором. 4:3 и 16:9 (ширина и x -- 0.75 от центра). Запуск: python gen_notice_xml2.py <папка>
import os
import sys

COL = (216, 186, 140)
YEL = (255, 204, 0)
OUT = sys.argv[1]


def build(wide):
    k = 0.75 if wide else 1.0

    def X(x):
        return int(round(512 + k * (x - 512)))

    def W(w):
        return int(round(w * k))

    def col(c):
        return 'r="%d" g="%d" b="%d"' % c

    def tc(c, h):
        return ('<text_color><e %s a="255"/><d %s a="255"/><t %s a="255"/><h %s a="255"/></text_color>' % (
            col(c), col(c), col(h), col(h)))

    BG_X, BG_Y, BG_W, BG_H = 257, 259, 510, 240
    TX, TW = 420, 333          # область текста внутри тёмного прямоугольника
    s = []
    s.append('<w>')
    s.append('\t<!-- Окна ui_mobile_notice.script: приветствие открытого тестирования и «Отправить логи» (24.10, 25.10). -->')
    s.append('\t<!-- Создано gen_notice_xml2.py. -->')
    s.append('\t<notice>')
    s.append('\t\t<background x="%d" y="%d" width="%d" height="%d" stretch="1">' % (X(BG_X), BG_Y, W(BG_W), BG_H))
    s.append('\t\t\t<texture>ui_frame_error</texture>')
    s.append('\t\t</background>')
    # текст: до 66 по высоте; скрипт уменьшает шрифт, пока не влезет (mobile_notice:fit_text)
    s.append('\t\t<text x="%d" y="%d" width="%d" height="66" complex_mode="1">' % (X(TX), 303, W(TW)))
    s.append('\t\t\t<text font="letterica18" %s align="c" vert_align="c"/>' % col(COL))
    s.append('\t\t</text>')
    s.append('\t\t<link x="%d" y="%d" width="%d" height="24" hR="255" hG="230" hB="110">' % (X(TX), 373, W(TW)))
    s.append('\t\t\t<text font="letterica18" %s align="c">ui_mobile_welcome_link</text>' % col(YEL))
    s.append('\t\t\t' + tc(YEL, (255, 230, 110)))
    s.append('\t\t</link>')
    s.append('\t\t<link_line x="%d" y="%d" width="%d" height="24">' % (X(TX), 380, W(TW)))
    s.append('\t\t\t<text font="letterica18" %s align="c">________________</text>' % col(YEL))
    s.append('\t\t</link_line>')
    # флажок слева, подпись справа от него
    s.append('\t\t<check x="%d" y="%d" width="%d" height="21" stretch="1"/>' % (X(409), 411, W(30)))
    s.append('\t\t<check_cap x="%d" y="%d" width="%d" height="21">' % (X(451), 411, W(280)))
    s.append('\t\t\t<text font="letterica16" %s align="l" vert_align="c">ui_mobile_dont_show</text>' % col(COL))
    s.append('\t\t</check_cap>')
    s.append('\t\t<btn_1 x="%d" y="%d" width="%d" height="26">' % (X(420), 440, W(87)))
    s.append('\t\t\t<text font="letterica16" %s align="c">ui_mobile_btn_telegram</text>' % col(COL))
    s.append('\t\t\t<texture>ui_button_ordinary</texture>')
    s.append('\t\t</btn_1>')
    s.append('\t\t<btn_2 x="%d" y="%d" width="%d" height="26">' % (X(541), 440, W(87)))
    s.append('\t\t\t<text font="letterica16" %s align="c">ui_mobile_btn_ok</text>' % col(COL))
    s.append('\t\t\t<texture>ui_button_ordinary</texture>')
    s.append('\t\t</btn_2>')
    s.append('\t</notice>')
    s.append('</w>')
    return "\n".join(s) + "\n"


for name, wide in (("ui_mobile_notice.xml", False), ("ui_mobile_notice_16.xml", True)):
    open(os.path.join(OUT, name), "w", encoding="utf-8", newline="\n").write(build(wide))
print("ok")
