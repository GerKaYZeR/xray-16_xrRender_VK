#ifndef        COMMON_H
#define        COMMON_H

#ifdef VULKAN
// MSAA: номер сэмпла в шейдерах -- uint (как в HLSL), а texelFetch в GLSL ES
// принимает только int. Приводим третий аргумент всегда (у обычных текстур
// это уровень, он и так int).
#define texelFetch(s, p, i) texelFetch(s, p, int(i))
#endif

// Качество солнечных теней движок задаёт определением SUN_QUALITY, но только
// начиная с некоторого уровня; на низком оно просто отсутствует. По правилам
// препроцессора неизвестное имя в #if равно нулю, однако компилятор Adreno
// считает это ошибкой -- и три шейдера накопления солнца не собирались вовсе.
#ifndef SUN_QUALITY
#define SUN_QUALITY 0
#endif

#include "shared\common.h"

#include "glc\common_defines.h"
#include "glc\common_policies.h"
#include "glc\common_iostructs.h"
#include "glc\common_samplers.h"
#include "glc\common_cbuffers.h"
#include "glc\common_functions.h"

// #define USE_SUPER_SPECULAR

#ifdef        USE_R2_STATIC_SUN
#  define xmaterial float(1.0/4.0)
#else
#  define xmaterial float(L_material.w)
#endif

#endif
