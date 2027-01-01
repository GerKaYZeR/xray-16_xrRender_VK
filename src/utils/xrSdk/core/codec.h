#pragma once
// Сжатие и шифр архивов игры. LZO1X написан по описанию формата, чужого кода в нём нет (библиотека LZO -- GPL).
#include "common.h"

namespace xrsdk::codec
{
// Файлы внутри архивов. size -- размер после распаковки, он записан в оглавлении.
bool lzo_unpack(const u8* src, size_t n, bytes& out, size_t size);
// Только начало файла: сколько распаковалось из куска, столько и вернётся (заголовки текстур без чтения всего архива).
size_t lzo_unpack_head(const u8* src, size_t n, u8* out, size_t size);
bytes lzo_pack(const u8* src, size_t n);

// Оглавления: LZHUF Ёсидзаки, в первых четырёх байтах размер.
bool lzhuf_unpack(const u8* src, size_t n, bytes& out, size_t limit);

// Шифр оглавлений «Тени Чернобыля»: у мирового и русского изданий разные ключи.
enum class Key { none, worldwide, russian };
void decrypt(bytes& data, Key key);
void encrypt(bytes& data, Key key);
} // namespace xrsdk::codec
