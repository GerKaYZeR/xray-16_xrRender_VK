#pragma once
// Полигон для проверки шейдеров: свои картинки с рельефом, дерево, камыш, лужи, лампы, навес и решётка под лучи солнца.
// Всё рисуется и строится здесь же, ни одного файла игры.
#include "common.h"

namespace xrsdk
{
// Кладёт textures/poligon, meshes/poligon и scenes/poligon.xrscene. Свои строки дописывает в textures/textures.ltx.
bool write_testground(const fs::path& gamedata, std::string& error);
} // namespace xrsdk
