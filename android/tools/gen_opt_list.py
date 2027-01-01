#!/usr/bin/env python3
"""Настройки ТЧ и ЧН «как в Зове Припяти»: разметка и тексты для ui_mm_opt_list.script.

    python3 android/tools/gen_opt_list.py

Свойства элементов (переменная, группа, шаг, границы) берутся из разметки ЗП (res/gamedata/configs/ui),
место и цвета -- свои у каждой игры. Пишет в android/pack/{soc,cs}:
  ui/ui_mm_opt_list.xml              -- строки, которых нет в ui_mm_opt.xml самой игры;
  text/<язык>/ui_st_touch_opt.xml    -- подписи, которых нет в её текстах (сразу в кодировке игры).
Файлы не править руками.
"""
import re
import xml.etree.ElementTree as ET
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
UI = REPO / "res/gamedata/configs/ui"

GAMES = {
    "soc": dict(cfg="config", row_w=450, row_h=30, cap_x=20, cap_w=170, ctl_x=194, ctl_w=245, check='width="30" height="21"',
                color='r="215" g="195" b="170"', gray='r="227" g="199" b="178"', scroll='x="0" y="10" width="457" height="275"',
                btn_w=120),
    "cs": dict(cfg="configs", row_w=375, row_h=25, cap_x=17, cap_w=143, ctl_x=162, ctl_w=200, check='width="27" height="21" stretch="1"',
               color='color="ui_6"', gray='color="ui_gray"', scroll='x="0" y="10" width="385" height="283"', btn_w=105),
}

# Видео > Расширенные: ключ строки (имя узла ЗП без cap_/check_/...)
ADV = ["detail_radius", "r2_smap_size", "r1_detail_textures", "r2_detail_bump", "r2_steep_parallax", "r2_sun_quality",
       "sun_shafts", "soft_water", "soft_particles", "dof", "volumetric_light", "r3_dynamic_wet_surfaces",
       "r3_dynamic_wet_surfaces_near", "r3_dynamic_wet_surfaces_far"]
R1P = ["sun_shadow", "sun_path", "sun_dist", "torch_shadow", "lamp_shadows", "obj_light", "wet", "wet_dist", "refl_world", "ssr", "refl_power", "water_shore", "parallax", "ao"]
# Игра: ключ -> (имя узла ЗП, подпись)
GAMEPLAY = {
    "difficulty": ("list_difficulty", "ui_mm_difficulty"),
    "hud_fov": ("track_hud_fov", "ui_mm_hud_fov"),
    "tips": ("check_tips", "ui_mm_tips"),
    "crosshair": ("check_crosshair", "ui_mm_show_crosshair"),
    "dyn_crosshair": ("check_dyn_crosshair", "ui_mm_dyn_crosshair"),
    "show_weapon": ("check_show_weapon", "ui_mm_show_weapon"),
    "dist": ("check_dist", "ui_mm_crosshair_distance"),
    "crouch_toggle": ("check_crouch_toggle", "ui_mm_crouch_toggle"),
    "simple_pickup": ("check_simplified_item_pickup", "ui_mm_simplified_item_pickup"),
    "multi_pickup": ("check_multi_item_pickup", "ui_mm_multi_item_pickup"),
    "loadingstages": ("check_loadingstages", "ui_mm_loadingstages"),
    "unload": ("unload_after_pickup", "st_unload_magazine_after_pickup"),
}
# Флажки, состояние которых ведёт скрипт
SCRIPTED = {"autosave": "ui_mm_autosave", "grenades": "ui_mm_npc_grenades", "intro": "ui_mm_intro", "mods": "ui_mm_mods",
            "version_1004": "ui_mm_version_1004", "zm": "ui_mm_zone_master"}

LANGS = ["rus", "eng", "fra", "ger", "ita", "spa", "ukr"]
TEXT = {
    # Нет в обеих играх
    "both": {
        "ui_mm_r1p_sun_shadow": ("Тени от солнца", "Sun shadows", "Ombres du soleil", "Sonnenschatten", "Ombre del sole", "Sombras del sol", "Тіні від сонця"),
        "ui_mm_r1p_sun_path": ("Движение солнца", "Moving sun", "Soleil en mouvement", "Wandernde Sonne", "Sole in movimento", "Sol en movimiento", "Рух сонця"),
        "ui_mm_r1p_sun_dist": ("Дальность теней солнца", "Sun shadow distance", "Portée des ombres du soleil", "Sonnenschatten: Weite", "Distanza ombre del sole", "Distancia sombras del sol", "Дальність тіней сонця"),
        "ui_mm_r1p_torch_shadow": ("Тени от фонаря", "Flashlight shadows", "Ombres de la lampe torche", "Taschenlampenschatten", "Ombre della torcia", "Sombras de la linterna", "Тіні від ліхтаря"),
        "ui_mm_r1p_lamp_shadows": ("Тени от ламп", "Lamp shadows", "Ombres des lampes", "Lampenschatten", "Ombre delle lampade", "Sombras de lámparas", "Тіні від ламп"),
        "ui_mm_r1p_obj_light": ("Свет ламп на предметах", "Lamp light on objects", "Lumière des lampes : objets", "Lampenlicht auf Objekten", "Luce lampade su oggetti", "Luz de lámparas en objetos", "Світло ламп на предметах"),
        "ui_mm_r1p_wet": ("Мокрые поверхности", "Wet surfaces", "Surfaces mouillées", "Nasse Oberflächen", "Superfici bagnate", "Superficies mojadas", "Мокрі поверхні"),
        "ui_mm_r1p_wet_dist": ("Дальность луж", "Puddle distance", "Portée des flaques", "Pfützenreichweite", "Distanza pozzanghere", "Distancia de charcos", "Дальність калюж"),
        "ui_mm_r1p_refl_world": ("Мир в отражениях", "World in reflections", "Monde dans les reflets", "Welt in Spiegelungen", "Mondo nei riflessi", "Mundo en los reflejos", "Світ у відбиттях"),
        "ui_mm_r1p_ssr": ("Отражения SSR", "SSR reflections", "Reflets SSR", "SSR-Spiegelungen", "Riflessi SSR", "Reflejos SSR", "Відбиття SSR"),
        "ui_mm_r1p_refl_power": ("Сила отражений", "Reflection strength", "Force des reflets", "Spiegelungsstärke", "Intensità riflessi", "Intensidad de reflejos", "Сила відбиттів"),
        "ui_mm_r1p_water_shore": ("Мягкий берег", "Soft shoreline", "Rivage adouci", "Weiche Uferlinie", "Riva sfumata", "Orilla suave", "М'який берег"),
        "ui_mm_r1p_parallax": ("Объёмный рельеф", "Relief depth", "Relief en profondeur", "Relieftiefe", "Profondità del rilievo", "Profundidad del relieve", "Об'ємний рельєф"),
        "ui_mm_r1p_ao": ("Затенение щелей", "Crevice shading", "Ombrage des creux", "Fugenschattierung", "Ombre nelle fessure", "Sombras en grietas", "Затінення щілин"),
        "ui_mm_detail_radius": ("Дальность травы", "Grass distance", "Distance de l'herbe", "Grasreichweite", "Distanza dell'erba", "Distancia de la hierba", "Дальність трави"),
        "ui_mm_r2_smap_size": ("Размер карт теней", "Shadow map size", "Taille des ombres", "Schattenkartengröße", "Dimensione mappe ombre", "Tamaño mapas de sombra", "Розмір карт тіней"),
        "ui_mm_r1_detail_textures": ("Детальные текстуры", "Detail textures", "Textures détaillées", "Detailtexturen", "Texture dettagliate", "Texturas detalladas", "Детальні текстури"),
        "ui_mm_r3_dynamic_wet_surfaces_near": ("Намокание вблизи", "Wet surfaces: near", "Humidité : près", "Nässe: nah", "Bagnato: vicino", "Mojado: cerca", "Намокання поблизу"),
        "ui_mm_r3_dynamic_wet_surfaces_far": ("Намокание вдали", "Wet surfaces: far", "Humidité : loin", "Nässe: fern", "Bagnato: lontano", "Mojado: lejos", "Намокання вдалині"),
        "ui_mm_hud_fov": ("Угол обзора рук", "Hands field of view", "Champ de vision des mains", "Sichtfeld der Hände", "Campo visivo delle mani", "Campo de visión de manos", "Кут огляду рук"),
        "ui_mm_crouch_toggle": ("Присед без удержания", "Toggle crouch", "S'accroupir sans maintenir", "Ducken umschalten", "Accovacciarsi senza tenere", "Agacharse sin mantener", "Присід без утримання"),
        "ui_mm_simplified_item_pickup": ("Простой подбор предметов", "Simplified item pickup", "Ramassage simplifié", "Vereinfachtes Aufheben", "Raccolta semplificata", "Recogida simplificada", "Простий підбір предметів"),
        "ui_mm_multi_item_pickup": ("Подбор удержанием", "Hold to pick up", "Maintenir pour ramasser", "Halten zum Aufheben", "Tieni per raccogliere", "Mantener para recoger", "Підбір утриманням"),
        "ui_mm_loadingstages": ("Стадии загрузки", "Loading stages", "Étapes de chargement", "Ladefortschritt", "Fasi di caricamento", "Fases de carga", "Стадії завантаження"),
        "st_unload_magazine_after_pickup": ("Разряжать при подборе", "Unload on pickup", "Décharger au ramassage", "Beim Aufheben entladen", "Scarica alla raccolta", "Descargar al recoger", "Розряджати при підборі"),
        "st_opt_extreme": ("максимально", "Extreme", "Extrême", "Extrem", "Estremo", "Extrema", "максимально"),
    },
    # Есть в текстах Чистого неба, нет у Тени Чернобыля
    "soc": {
        "st_opt_off": ("отключено", "Disabled", "Désactivé", "Deaktiviert", "Disattivato", "Desactivado", "вимкнено"),
        "st_opt_low": ("низко", "Low", "Faible", "Niedrig", "Basso", "Bajo", "низько"),
        "st_opt_medium": ("средне", "Medium", "Moyen", "Mittel", "Medio", "Medio", "середньо"),
        "st_opt_high": ("высоко", "High", "Élevé", "Hoch", "Alto", "Alto", "високо"),
        "st_opt_ultra": ("ультра", "Ultra", "Ultra", "Ultra", "Ultra", "Ultra", "ультра"),
        "ui_mm_r2_detail_bump": ("Детальный рельеф", "Detail bump", "Relief détaillé", "Detailrelief", "Rilievo dettagliato", "Relieve detallado", "Детальний рельєф"),
        "ui_mm_r2_steep_parallax": ("Параллакс", "Parallax", "Parallaxe", "Parallax", "Parallasse", "Paralaje", "Паралакс"),
        "ui_mm_r2_sun_quality": ("Качество солнца", "Sun quality", "Qualité du soleil", "Sonnenqualität", "Qualità del sole", "Calidad del sol", "Якість сонця"),
        "ui_mm_sun_shafts": ("Солнечные лучи", "Sun rays", "Rayons du soleil", "Sonnenstrahlen", "Raggi di sole", "Rayos de sol", "Сонячні промені"),
        "ui_mm_soft_water": ("Мягкая вода", "Soft water", "Eau adoucie", "Weiches Wasser", "Acqua morbida", "Agua suave", "М'яка вода"),
        "ui_mm_soft_particles": ("Мягкие частицы", "Soft particles", "Particules adoucies", "Weiche Partikel", "Particelle morbide", "Partículas suaves", "М'які частинки"),
        "ui_mm_dof": ("Глубина резкости", "Depth of field", "Profondeur de champ", "Tiefenschärfe", "Profondità di campo", "Profundidad de campo", "Глибина різкості"),
        "ui_mm_volumetric_light": ("Объёмный свет", "Volumetric light", "Lumière volumétrique", "Volumetrisches Licht", "Luce volumetrica", "Luz volumétrica", "Об'ємне світло"),
        "ui_mm_r3_dynamic_wet_surfaces": ("Намокание поверхностей", "Wet surfaces", "Surfaces mouillées", "Nasse Oberflächen", "Superfici bagnate", "Superficies mojadas", "Намокання поверхонь"),
    },
}


def cop_nodes(name, section):
    text = (UI / name).read_text(encoding="utf-8", errors="replace")
    body = re.search(rf"<{section}>.*?</{section}>", text, re.S).group(0)
    return ET.fromstring(re.sub(r"<!--.*?-->", "", body, flags=re.S))


def control(g, node, name):
    """Элемент ЗП с местом и цветами игры g."""
    kind = {"check": "check", "unload": "check", "track": "track", "list": "combo", "combo": "combo"}[node.tag.split("_")[0]]
    item = node.find("options_item")
    keep = "".join(f' {k}="{node.get(k)}"' for k in ("min", "max", "step", "is_integer", "invert", "list_length") if node.get(k))
    opts = " ".join(f'{k}="{v}"' for k, v in item.attrib.items())
    size = g["check"] if kind == "check" else f'width="{g["ctl_w"]}" height="21"'
    out = [f'\t\t<ctl_{name} x="{g["ctl_x"]}" y="0" {size}{keep}>', f"\t\t\t<options_item {opts}/>"]
    if kind == "combo":
        out += combo_look(g)
    return kind, out + [f"\t\t</ctl_{name}>"]


def combo_look(g):
    return ["\t\t\t<text_color>", '\t\t\t\t<e r="216" g="186" b="140"/>', f'\t\t\t\t<d {g["gray"]}/>', "\t\t\t</text_color>",
            '\t\t\t<list_font_s r="240" g="217" b="182"/>', '\t\t\t<list_font r="216" g="186" b="140" font="letterica16"/>']


def caption(g, name, text):
    return [f'\t\t<cap_{name} x="{g["cap_x"]}" y="0" width="{g["cap_w"]}" height="21">',
            f'\t\t\t<text font="letterica16" {g["color"]}>{text}</text>', f"\t\t</cap_{name}>"]


def layout(gid, g):
    adv = cop_nodes("ui_mm_opt_16.xml", "video_adv")
    r1p = cop_nodes("ui_mm_opt_r1p_16.xml", "video_r1p")
    gp = cop_nodes("ui_mm_opt_16.xml", "tab_gameplay")
    out = ['<?xml version="1.0" encoding="utf-8"?>', "<!-- android/tools/gen_opt_list.py: руками не править -->", "<w>",
           "\t<opt_list>", f'\t\t<templ_item width="{g["row_w"]}" height="{g["row_h"]}"/>',
           f'\t\t<templ_btn width="{g["row_w"]}" height="34"/>',
           f'\t\t<scroll_gp {g["scroll"]} right_ident="0" left_ident="0" top_indent="0" bottom_indent="0" vert_interval="0" always_show_scroll="0"/>']

    def find(tree, key):
        for n in tree:
            if n.tag in tuple(p + key for p in ("check_", "track_", "list_", "combo_")):
                return n, tree.find("cap_" + key).find("text").text.strip()
        raise KeyError(key)

    rows = [(k, *find(adv, k)) for k in ADV] + [("r1p_" + k, *find(r1p, k)) for k in R1P]
    if gid == "soc":  # в ЧН эта строка своя
        rows.append(("msaa", adv.find("combo_ssample"), "ui_mm_supersample"))
    rows += [("gp_" + k, gp.find(tag), text) for k, (tag, text) in GAMEPLAY.items()]
    for name, node, text in rows:
        out += caption(g, name, text) + control(g, node, name)[1]

    for name, text in SCRIPTED.items():
        out += caption(g, "gp_" + name, text) + [f'\t\t<ctl_gp_{name} x="{g["ctl_x"]}" y="0" {g["check"]}/>']
    # Свои переменные порта
    for name, entry, text in (("grass", "r__grass_shadow", "ui_mm_grass_shadow"), ("fog", "r__fog", "ui_mm_fog")):
        out += caption(g, name, text) + [f'\t\t<ctl_{name} x="{g["ctl_x"]}" y="0" {g["check"]}>',
                                         f'\t\t\t<options_item entry="{entry}" group="mm_opt_video_adv"/>', f"\t\t</ctl_{name}>"]
    out += caption(g, "gp_fps", "ui_mm_show_fps")
    out += [f'\t\t<ctl_gp_fps x="{g["ctl_x"]}" y="0" {g["check"]}>', '\t\t\t<options_item entry="rs_fps" group="mm_opt_gameplay"/>', "\t\t</ctl_gp_fps>"]
    for name in ("text_lang", "voice_lang"):
        out += caption(g, "gp_" + name, "ui_mm_" + name)
        out += [f'\t\t<ctl_gp_{name} x="{g["ctl_x"]}" y="0" width="{g["ctl_w"]}" height="21">',
                f'\t\t\t<options_item entry="android_{name}" group="mm_opt_gameplay"/>'] + combo_look(g) + [f"\t\t</ctl_gp_{name}>"]
    edit = ['\t\t\t<texture>ui_linetext_e</texture>', '\t\t\t<text x="3" font="letterica16" r="240" g="217" b="182"/>']
    x = g["ctl_x"] + 40
    out += [f'\t\t<edit_gp_autosave x="{x}" y="0" width="36" height="21">'] + edit + ["\t\t</edit_gp_autosave>",
            f'\t\t<cap_gp_autosave_min x="{x + 52}" y="0" width="60" height="21">',
            f'\t\t\t<text font="letterica16" {g["color"]}>ui_mm_autosave_min</text>', "\t\t</cap_gp_autosave_min>"]
    # Поле рисуется шире заданного (~1,2 раза)
    out += caption(g, "gp_fov", "ui_mm_fov")
    out += [f'\t\t<ctl_gp_fov x="{g["ctl_x"]}" y="0" width="{g["ctl_w"] - 66}" height="21" step="0.5" min="45" max="90">',
            '\t\t\t<options_item entry="fov" group="mm_opt_gameplay"/>', "\t\t</ctl_gp_fov>",
            f'\t\t<edit_gp_fov x="{g["ctl_x"] + g["ctl_w"] - 60}" y="0" width="50" height="21">'] + edit + ["\t\t</edit_gp_fov>"]
    for i, name in enumerate(("install_mod", "delete_mods")):
        out += [f'\t\t<btn_{name} x="{g["cap_x"] + i * (g["btn_w"] + 8)}" y="0" width="{g["btn_w"]}" height="29">',
                f'\t\t\t<text align="c" font="letterica16" r="227" g="199" b="178">ui_mm_{name}</text>',
                "\t\t\t<texture>ui_button_ordinary</texture>", f"\t\t</btn_{name}>"]
    out += ["\t</opt_list>", "</w>", ""]
    data = "\n".join(out)
    ET.fromstring(data.encode("utf-8"))
    path = REPO / f"android/pack/{gid}/gamedata/{g['cfg']}/ui/ui_mm_opt_list.xml"
    path.write_text(data, encoding="utf-8", newline="\n")


def texts(gid, g):
    table = dict(TEXT["both"], **(TEXT["soc"] if gid == "soc" else {}))
    for i, lang in enumerate(LANGS):
        enc = "windows-1251" if lang in ("rus", "ukr") else "windows-1252"
        out = [f'<?xml version="1.0" encoding="{enc}" ?>', "<!-- android/tools/gen_opt_list.py -->", "<string_table>"]
        for key, row in table.items():
            assert len(row) == len(LANGS), key
            out += [f'\t<string id="{key}">', f"\t\t<text>{row[i]}</text>", "\t</string>"]
        path = REPO / f"android/pack/{gid}/gamedata/{g['cfg']}/text/{lang}/ui_st_touch_opt.xml"
        path.write_bytes(("\n".join(out + ["</string_table>", ""])).encode(enc))


for gid, g in GAMES.items():
    layout(gid, g)
    texts(gid, g)
