# -*- coding: utf-8 -*-
# gen_credits.py <soc|cs|cop> <ui_credits[_base].xml> <выход> -- вставка наших страниц в титры игры.
# Работает и с оригинальным файлом, и с уже обработанным (старый блок сперва вырезается, тайминги возвращаются).
#   * В САМОМ НАЧАЛЕ, перед первой страницей оригинала (Григорович), -- «Создатель Mobile S.T.A.L.K.E.R.» и два листа
#     «участникам ЗБТ» (27.10, решение пользователя; раньше стояли после «спасибо» разработчиков, 25.10);
#   * «Движок OpenXRay» -- по-прежнему после титров разработчиков, перед третьими сторонами/издателем.
# Страницы: создатель; благодарность участникам ЗБТ (два листа ников поровну: латиница по алфавиту, затем кириллица).
import re
import sys

game, src, dst = sys.argv[1], sys.argv[2], sys.argv[3]

NAMES = """A B [as]
Carpp
Crusher Crafts
Cyberfan228
DistraickTheEnd
elf_elder
ezio
Fatik
LOSTEREST
Mamkinsunok99
Man-Gosling
Morphusss
seven
Unknownpaa
Vadislav17
VeLeS
Бисквит official
Жека бдбд
Максим Мефаев
Нафаня
Никита.А
Элин""".split("\n")
lat = sorted([n for n in NAMES if not any("а" <= c.lower() <= "я" for c in n)], key=str.lower)
cyr = sorted([n for n in NAMES if n not in lat], key=str.lower)
names = lat + cyr
HALF = (len(names) + 1) // 2   # два листа поровну
assert HALF <= 12            # больше строк на лист не помещается

# Поддержавшие проект (5.11): по убыванию суммы; суммы выводятся (решение пользователя 5.11).
SUPPORTERS = [("Shut", 1500), ("Agent_Orange", 1500), ("Killaura", 300), ("Аноним", 170), ("Аноним", 150), ("Аноним", 75),
              ("Аноним", 50), ("Сталкер32", 50), ("Аноним", 30), ("Анонимный сталкер", 20)]

ANIM = 'light_anim="credits_head" la_cyclic="0" la_texture="0" la_alpha="1"'
MARK = '<!-- Mobile S.T.A.L.K.E.R.:'

if game == 'soc':
    engine_at = 479       # после st_thanks_all, перед благодарностями библиотекам (в оригинальных таймингах)
    x, w = 85, 700        # центр 435, как у страниц «st_thanks_all»
    c_title, c_name = 'ui_clr_1', 'white'
    f_title, f_name = 'letterica25', 'graffiti32'
    y_t1, y_t2, y_names, step = 100, 135, 185, 38   # ниже заголовка «GSC:» (он на y 40..80)
    y_big_t, y_big_n = 250, 310
elif game == 'cs':
    engine_at = 242       # после st_thanks_all, перед издателем (Koch Media)
    x, w = 85, 700
    c_title, c_name = 'ui_6', 'ui_white'
    f_title, f_name = 'letterica25', 'graffiti32'
    y_t1, y_t2, y_names, step = 140, 175, 225, 38   # ниже двух заголовков (y 40 и 90)
    y_big_t, y_big_n = 250, 310
elif game == 'cop':
    engine_at = 143       # после последней страницы особых благодарностей
    x, w = 535, 600       # центр 835, как у остальных страниц ЗП
    c_title, c_name = 'ui_6', 'ui_white'
    f_title, f_name = 'letterica18', 'graffiti22'
    y_t1, y_t2, y_names, step = 160, 184, 215, 30   # ниже заголовка (y 107..147)
    y_big_t, y_big_n = 270, 290
else:
    raise SystemExit('game?')
LAST_TOTAL = 0
HS = {'soc': 0, 'cs': 1, 'cop': 1}[game]   # start_time заголовков «GSC:» (st_stuff, st_game_world) в оригинале
START_AT = 2              # первая страница оригинала начинается с 2-й секунды; наши -- перед ней


# Пробелы после кириллицы: TinyXML движка считает байт >=0xC0 началом UTF-8 и проглатывает следующие за ним '</' (25.10)
def st(t0, dur, y, font, color, text, h=40):
    return ('\t\t\t\t<auto_static start_time="%d" length_sec="%d" x="%d" y="%d" width="%d" height="%d" %s>\n'
            '\t\t\t\t\t<text align="c" font="%s" color="%s">%s</text>\n\t\t\t\t</auto_static>\n' % (
                t0, dur, x, y, w, h, ANIM, font, color, text + ('   ' if any(ord(c) > 127 for c in text) else '')))


def block_start(at):
    t = at
    block = ['']
    block.append(st(t, 6, y_big_t, f_title, c_title, 'st_thanks_creator'))
    block.append(st(t, 6, y_big_n, f_name, c_name, 'NXVVision'))
    t += 6
    block.append(st(t, 9, y_t1, f_title, c_title, 'st_thanks_beta_1'))
    block.append(st(t, 9, y_t2, f_title, c_title, 'st_thanks_support_2'))
    for i, (n, amount) in enumerate(SUPPORTERS):
        block.append(st(t, 9, y_names + step * i, f_name, c_name, '%s - %d руб.' % (n, amount)))
    t += 9
    for page in (names[:HALF], names[HALF:]):
        block.append(st(t, 9, y_t1, f_title, c_title, 'st_thanks_beta_1'))
        block.append(st(t, 9, y_t2, f_title, c_title, 'st_thanks_beta_2'))
        for i, n in enumerate(page):
            block.append(st(t, 9, y_names + step * i, f_name, c_name, n.replace('&', '&amp;')))
        t += 9
    # число узлов пишется в метку: по нему strip_old вырезает блок при любом числе ников
    block[0] = '\n\t\t\t\t' + MARK + ' создатель, поддержавшие и участники ЗБТ (gen_credits.py, узлов %d) -->\n' % (len(block) - 1)
    return block, t - at


def block_engine(at):
    t = at
    block = ['\n\t\t\t\t' + MARK + ' движок OpenXRay (gen_credits.py) -->\n']
    block.append(st(t, 6, y_big_t, f_title, c_title, 'st_thanks_engine'))
    block.append(st(t, 6, y_big_n, f_name, c_name, 'OpenXRay'))
    block.append(st(t, 6, y_big_n + step + 12, f_title, c_title, 'st_thanks_openxray_team'))
    t += 6
    return block, t - at


NODE = re.compile(r'[ \t]*<auto_static start_time="(\d+)".*?</auto_static>[ \t]*\n?', re.S)


def strip_old(text):
    """Вырезает прежние наши блоки (по комментарию-метке), возвращая тайминги оригинала."""
    while True:
        m = text.find(MARK)
        if m < 0:
            return text
        ls = text.rfind('\n', 0, m) + 1
        cend = text.find('-->', m) + 3
        comment = text[m:cend]
        # сколько узлов в блоке: старый общий (создатель + 2 листа + движок) -- 29, начало -- 26, движок -- 3
        written = re.search(r'узлов (\d+)', comment)
        if written:
            count = int(written.group(1))
        elif 'поддержавшие' in comment:
            count = 38
        elif 'создатель' in comment and 'движок' in comment:
            count = 29
        elif 'создатель' in comment:
            count = 26
        else:
            count = 3
        end = cend
        first = None
        last_end = 0
        for _ in range(count):
            skip = re.match(r'\s*', text[end:]).end()
            mm = NODE.match(text, end + skip)
            assert mm, 'узлов блока меньше ожидаемого'
            start = int(mm.group(1))
            lm = re.search(r'length_sec="(\d+)"', mm.group(0))
            ln = int(lm.group(1)) if lm else 0
            if first is None:
                first = start
            last_end = max(last_end, start + ln)
            end = mm.end()
        total = last_end - first
        global LAST_TOTAL
        if count != 3:
            LAST_TOTAL = total
        head = text[:ls]
        if head.endswith('\n\n'):   # пустая строка, с которой начинался блок
            head = head[:-1]
        tail = text[end:].lstrip('\n')
        tail = re.sub(r'start_time="(\d+)"',
                      lambda g: 'start_time="%d"' % (int(g.group(1)) - total if int(g.group(1)) >= first + total else int(g.group(1))),
                      tail)
        full = head + tail
        lens = list(re.finditer(r'<length_sec>([\d.]+)</length_sec>', full))
        lastl = lens[-1]
        val = float(lastl.group(1)) - total
        text = full[:lastl.start()] + '<length_sec>%s</length_sec>' % (('%d' % val) if val == int(val) else ('%g' % val)) + full[lastl.end():]
        # заголовки, растянутые при вставке, возвращаются: узел, начавшийся раньше блока и идущий через него
        def shrink(g):
            s_, l_ = int(g.group(1)), int(g.group(2))
            if s_ < first and s_ + l_ >= first + total and l_ > total:
                l_ -= total
            return 'start_time="%d" length_sec="%d"' % (s_, l_)
        if count != 29:  # старый общий блок заголовки не растягивал
            text = re.sub(r'start_time="(\d+)" length_sec="(\d+)"', shrink, text)


def insert(text, block, at, total):
    """Вставляет блок перед первым узлом со start_time >= at; всё, что идёт с at, сдвигается на total."""
    mm = None
    for m in re.finditer(r'[ \t]*<auto_static start_time="(\d+)"', text):
        if int(m.group(1)) >= at:
            mm = m
            break
    if mm:
        pos = mm.start()
        prev = text.rfind('-->', 0, pos)
        if prev != -1 and text[prev + 3:pos].strip() == '':
            pos = text.rfind('<!--', 0, prev)
            pos = text.rfind('\n', 0, pos) + 1
    else:
        pos = text.rindex('</main_wnd>')
        pos = text.rfind('\n', 0, pos) + 1
    head, tail = text[:pos], text[pos:]

    # узлы, начавшиеся раньше точки вставки и идущие через неё (заголовок «Разработчики»), растягиваются
    def stretch(m):
        s, l = int(m.group(1)), int(m.group(2))
        if s < at and s + l > at:
            l += total
        return 'start_time="%d" length_sec="%d"' % (s, l)
    head = re.sub(r'start_time="(\d+)" length_sec="(\d+)"', stretch, head)

    tail = re.sub(r'start_time="(\d+)"', lambda g: 'start_time="%d"' % (int(g.group(1)) + total if int(g.group(1)) >= at else int(g.group(1))), tail)
    text = head + ''.join(block) + '\n' + tail
    lens = list(re.finditer(r'<length_sec>([\d.]+)</length_sec>', text))
    last = lens[-1]
    newlen = float(last.group(1)) + total
    text = text[:last.start()] + '<length_sec>%s</length_sec>' % (('%d' % newlen) if newlen == int(newlen) else ('%g' % newlen)) + text[last.end():]
    return text


HDR = re.compile(r'([ \t]*<auto_static start_time=")(\d+)(" length_sec=")(\d+)(")((?:(?!</auto_static>).)*</auto_static>[ \t]*\n?)', re.S)


def is_hdr(body):
    return ('>st_stuff<' in body) or ('>st_game_world<' in body)


def hdr_restore(text):
    """Заголовки «GSC:» после вырезания нашего блока: старт 2 (сдвинутый) -> оригинальный, длина по концу."""
    def f(m):
        if not is_hdr(m.group(6)) or LAST_TOTAL == 0 or int(m.group(2)) != START_AT + LAST_TOTAL:
            return m.group(0)
        return m.group(1) + str(HS) + m.group(3) + str(START_AT + int(m.group(4)) - HS) + m.group(5) + m.group(6)
    return HDR.sub(f, text)


HDR_END = {}


def hdr_record(text):
    for m in HDR.finditer(text):
        if is_hdr(m.group(6)):
            HDR_END[">st_stuff<" in m.group(6)] = int(m.group(2)) + int(m.group(4))


def hdr_split(text, total):
    """«GSC:» начинается со страницы Григоровича, а над нашими страницами -- «Mobile S.T.A.L.K.E.R.»."""
    def f(m):
        if not is_hdr(m.group(6)) or int(m.group(2)) != HS:
            return m.group(0)
        s_, l_ = int(m.group(2)), int(m.group(4))
        at = START_AT + total
        mine = ''
        if '>st_stuff<' in m.group(6):
            mine = (m.group(1) + str(START_AT) + m.group(3) + str(total) + m.group(5) + m.group(6)).replace('>st_stuff<', '>Mobile S.T.A.L.K.E.R.<')
        return mine + m.group(1) + str(at) + m.group(3) + str(HDR_END[">st_stuff<" in m.group(6)] + total - at) + m.group(5) + m.group(6)
    return HDR.sub(f, text)


raw = open(src, 'rb').read()
text = raw.decode('cp1251')
crlf = '\r\n' in text
text = text.replace('\r\n', '\n')

text = HDR.sub(lambda m: "" if ">Mobile S.T.A.L.K.E.R.<" in m.group(6) else m.group(0), text)   # свой заголовок убираем (вставится заново)
text = strip_old(text)
text = hdr_restore(text)
hdr_record(text)
# ТЧ: у вторых колонок («фамилии») width="0" -- в OpenXRay это не «по тексту», а нулевая ширина, и фамилии рисовались
# по букве в столбик (27.10, Poco). Даём реальную ширину; текст выровнен влево от x.
text = text.replace('width="0"', 'width="300"')
blockA, totalA = block_start(START_AT)
text = insert(text, blockA, START_AT, totalA)
text = hdr_split(text, totalA)
blockB, totalB = block_engine(engine_at + totalA)
text = insert(text, blockB, engine_at + totalA, totalB)

if crlf:
    text = text.replace('\n', '\r\n')
open(dst, 'wb').write(text.encode('cp1251'))
print(game, 'начало +%d с, движок +%d с' % (totalA, totalB))
