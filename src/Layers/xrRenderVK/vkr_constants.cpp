#include "stdafx.h"
#pragma hdrstop

#include "../xrRender/r_constants.h"

namespace xray::render::RENDER_NAMESPACE
{
// Таблица констант программы -- из отражения SPIR-V (vkShaders.cpp).
//
// Та же таблица, что строит GL-рендер по glGetActiveUniform, но поля загрузки
// значат другое:
//   константа: location -- смещение в блоке xr_globals, index -- шаг элемента
//              массива (у GL -- номер uniform, здесь он не нужен);
//   сэмплер:   index -- номер стадии, то есть место текстуры в списке прохода,
//              location -- привязка в наборе дескрипторов.
BOOL R_constant_table::parse(void* _desc, u32 destination)
{
    const GLuint program = *static_cast<GLuint*>(_desc);

    vk_program info;
    if (!vk_program_get(program, info))
        return TRUE;

    // Номера стадий сэмплеров -- плотные, с нуля, по порядку привязок: как и в
    // GL-рендере, текстуры прохода раскладываются по этим номерам.
    xr_vector<const vk_program_uniform*> samplers;
    for (const vk_program_uniform& uniform : info.uniforms)
    {
        if (uniform.kind == vk_uniform_sampler)
            samplers.push_back(&uniform);
    }
    std::stable_sort(samplers.begin(), samplers.end(), [](const vk_program_uniform* a, const vk_program_uniform* b)
    {
        return a->binding < b->binding;
    });

    u16 stageCount = 0;
    for (const vk_program_uniform* uniform : samplers)
    {
        ref_constant C = get(uniform->name.c_str());
        if (C)
            continue; // стадия уже выдана -- по ней собран список текстур

        C = table.emplace_back(xr_new<R_constant>());
        C->name = uniform->name.c_str();
        C->destination = RC_dest_sampler;
        C->type = RC_sampler;
        C->handler = nullptr; // привязка сэмплера известна из программы, задавать её нечем и незачем

        R_constant_load& L = C->samp;
        const u16 stage = stageCount++;
        if (destination & RC_dest_all)
            L.index = stage;
        else
            L.index = u16(stage + ((destination & RC_dest_pixel) ? 0 : CTexture::rstVertex));
        L.cls = RC_sampler;
        L.location = GLuint(uniform->binding);
        L.program = program;
    }

    for (const vk_program_uniform& uniform : info.uniforms)
    {
        if (uniform.kind == vk_uniform_sampler)
            continue;

        u16 type = RC_float;
        if (uniform.kind == vk_uniform_int)
            type = RC_int;
        else if (uniform.kind == vk_uniform_bool)
            type = RC_bool;

        u16 cls = u16(-1);
        if (uniform.matrixCols)
        {
            // float4x4 -- mat4, float3x4 -- mat4x3 (shared/common.h).
            if (uniform.matrixCols == 4 && uniform.matrixRows == 4)
                cls = RC_4x4;
            else if (uniform.matrixCols == 4 && uniform.matrixRows == 3)
                cls = RC_3x4;
            else if (uniform.matrixCols == 4 && uniform.matrixRows == 2)
                cls = RC_2x4;
        }
        else
        {
            switch (uniform.vectorSize)
            {
            case 1: cls = RC_1x1; break;
            case 2: cls = RC_1x2; break;
            case 3: cls = RC_1x3; break;
            case 4: cls = RC_1x4; break;
            }
        }

        if (cls == u16(-1))
        {
            Msg("! Vulkan: unsupported constant type of '%s' in '%s' (matrix %dx%d, vector %d)", uniform.name.c_str(),
                info.name.c_str(), uniform.matrixCols, uniform.matrixRows, uniform.vectorSize);
            continue;
        }

        ref_constant C = get(uniform.name.c_str());
        if (!C)
        {
            C = table.emplace_back(xr_new<R_constant>());
            C->name = uniform.name.c_str();
            C->destination = destination;
            C->type = type;
        }
        else
        {
            C->destination |= destination;
            VERIFY(C->type == type);
        }

        // Шаг элемента массива.
        //
        // In std140 an array element is padded to sixteen bytes, and a matrix
        // array to sixteen per column. Reflection is supposed to say so, but
        // when it reports nothing the value is computed here: writing every
        // element of sbones_array or of the grass array at one offset leaves a
        // skinned model collapsed and a field of grass unplaced.
        u16 stride = u16(uniform.arrayStride);
        if (!stride)
        {
            // Отражение шага не дало -- считаем сами. В std140 элемент массива
            // выровнен на шестнадцать байт, у матрицы -- каждый столбец.
            stride = u16(uniform.matrixCols ? 16 * uniform.matrixCols : 16);
        }
        R_constant_load& L = C->get_load(destination);
        L.index = stride;
        L.cls = cls;
        L.location = GLuint(uniform.offset);
        L.program = program;
    }

    std::sort(table.begin(), table.end(), [](const ref_constant& C1, const ref_constant& C2)
    {
        return xr_strcmp(C1->name, C2->name) < 0;
    });

    return TRUE;
}
} // namespace xray::render::RENDER_NAMESPACE
