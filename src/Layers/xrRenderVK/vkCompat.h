#pragma once

// Имена и константы OpenGL для Vulkan-рендера.
//
// Vulkan-рендер собирается с USE_OGL рядом с USE_VK. В общем коде рендера
// ветки USE_OGL почти никогда не зовут сам OpenGL -- они выбирают соглашения:
// начало координат текстуры внизу, глубина NDC от -1 до 1, ресурсы -- целые
// числа. Этим соглашениям Vulkan-рендер и следует (PROGRESS.md, «Свой
// Vulkan-рендер»), так что ветки подходят без изменений. От OpenGL им нужны
// только имена типов и несколько констант, которыми они пользуются как
// метками: тип текстуры, стадия шейдера. Значения взяты из OpenGL, чтобы метка
// значила то же, что в GL-рендере; в сам Vulkan они не уходят.
//
// Функций OpenGL здесь нет и не будет: вызов GL в коде, который собирает
// Vulkan-рендер, должен оставаться ошибкой сборки, а не тихой заглушкой.

#if !defined(USE_VK)
#   error This header is for the Vulkan renderer only
#endif

#include <cstdint>

using GLenum = unsigned int;
using GLboolean = unsigned char;
using GLbitfield = unsigned int;
using GLvoid = void;
using GLbyte = std::int8_t;
using GLubyte = std::uint8_t;
using GLshort = std::int16_t;
using GLushort = std::uint16_t;
using GLint = int;
using GLuint = unsigned int;
using GLint64 = std::int64_t;
using GLuint64 = std::uint64_t;
using GLsizei = int;
using GLfloat = float;
using GLclampf = float;
using GLchar = char;
using GLsync = void*;

// --- Что общий код спрашивает у glad ---------------------------------------

// Одна программа на пару вершинной и пиксельной стадий -- так же, как у
// GL-рендера на Android. В Vulkan это и есть естественная единица: конвейер
// собирается из пары стадий.
#define GLAD_GL_ARB_separate_shader_objects 0
// Двоичного кэша программ GL нет; у Vulkan-рендера будет свой кэш SPIR-V.
#define GLAD_GL_ARB_get_program_binary      0
#define GLAD_GL_ARB_vertex_attrib_binding   1
#define GLAD_GL_ARB_texture_float           1
#define GLAD_GL_VERSION_3_0                 1

// --- Константы-метки --------------------------------------------------------

#define GL_FALSE                        0
#define GL_TRUE                         1
#define GL_NONE                         0

// Функции сравнения: CommonTypes.h строит из них D3D_COMPARISON_FUNC.
#define GL_NEVER                        0x0200
#define GL_LESS                         0x0201
#define GL_EQUAL                        0x0202
#define GL_LEQUAL                       0x0203
#define GL_GREATER                      0x0204
#define GL_NOTEQUAL                     0x0205
#define GL_GEQUAL                       0x0206
#define GL_ALWAYS                       0x0207

// Типы текстур: CTexture и CRT хранят их, чтобы знать, что за ресурс.
#define GL_TEXTURE_2D                   0x0DE1
#define GL_TEXTURE_3D                   0x806F
#define GL_TEXTURE_CUBE_MAP             0x8513
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X  0x8515
#define GL_TEXTURE_2D_MULTISAMPLE       0x9100

// Стадии шейдеров.
#define GL_VERTEX_SHADER                0x8B31
#define GL_FRAGMENT_SHADER              0x8B30
#define GL_GEOMETRY_SHADER              0x8DD9
#define GL_TESS_CONTROL_SHADER          0x8E88
#define GL_TESS_EVALUATION_SHADER       0x8E87
#define GL_COMPUTE_SHADER               0x91B9

// Цели кадрового буфера: u_setrt раскладывает их по слотам.
#define GL_FRAMEBUFFER                  0x8D40
#define GL_READ_FRAMEBUFFER             0x8CA8
#define GL_DRAW_FRAMEBUFFER             0x8CA9
#define GL_FRAMEBUFFER_COMPLETE         0x8CD5
#define GL_COLOR_ATTACHMENT0            0x8CE0
#define GL_COLOR_ATTACHMENT1            0x8CE1
#define GL_COLOR_ATTACHMENT2            0x8CE2
#define GL_DEPTH_STENCIL_ATTACHMENT     0x821A
#define GL_COLOR_BUFFER_BIT             0x00004000

// Форматы и типы данных.
#define GL_UNSIGNED_BYTE                0x1401
#define GL_FLOAT                        0x1406
#define GL_RG                           0x8227
#define GL_RGBA                         0x1908
#define GL_RG8                          0x822B
#define GL_RGBA8                        0x8058
#define GL_RGBA32F                      0x8814

// Фильтры и заливка.
#define GL_NEAREST                      0x2600
#define GL_LINEAR                       0x2601
#define GL_FRONT_AND_BACK               0x0408
#define GL_LINE                         0x1B01
#define GL_FILL                         0x1B02
