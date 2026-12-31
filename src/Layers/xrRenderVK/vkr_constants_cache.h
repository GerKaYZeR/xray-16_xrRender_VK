#pragma once

namespace xray::render::RENDER_NAMESPACE
{
// Константы шейдеров Vulkan-рендера.
//
// Тот же набор перегрузок, что у GL-рендера (glr_constants_cache.h): общий код
// зовёт их через CBackend::set_c. Значение кладётся в копию блока xr_globals,
// которая принадлежит программе, -- как состояние констант принадлежало
// программе в OpenGL. Отражение SPIR-V дало каждой константе смещение в блоке
// (vkr_constants.cpp), на видеочип блок уходит целиком и только если изменился
// (vkBackend.cpp).
//
// Матрицы раскладываются так же, как их отправлял GL-рендер: четыре вектора --
// столбцы Fmatrix -- и transpose. В памяти блока это столбцы матрицы шейдера,
// то есть привычный для GLSL порядок.
class ECORE_API R_constants
{
private:
    // Значения пишутся в копию блока, принадлежащую этому контексту: контекстов
    // несколько, и пишут они в разных потоках.
    vk_program_runtime::context_globals* current{};
    u32 contextId{};

    // Память о последних найденных программах. Каждая запись константы идёт
    // через owner(), а общая таблица программ -- под замком: тысячи записей на
    // кадр стоили около пяти процентов потока кадра. Номер поколения растёт,
    // когда программа удалена, и память тогда сбрасывается.
    struct program_slot
    {
        GLuint id{};
        vk_program_runtime* runtime{};
    };
    program_slot programCache[4]{};
    u32 programCacheGeneration{};

    ICF vk_program_runtime* program_of(GLuint id)
    {
        const u32 generation = g_vk_programs_generation.load(std::memory_order_relaxed);
        if (generation != programCacheGeneration)
        {
            for (program_slot& slot : programCache)
                slot = program_slot{};
            programCacheGeneration = generation;
        }
        program_slot& slot = programCache[id & 3];
        if (slot.id == id && slot.runtime)
            return slot.runtime;
        vk_program_runtime* runtime = vk_backend_program(id);
        if (runtime)
            slot = program_slot{ id, runtime };
        return runtime;
    }

    // Константа принадлежит своей программе, а не той, что привязана сейчас.
    //
    // The engine keeps a pointer to a constant it found earlier -- the tree
    // binder does exactly that -- and writes through it after another program
    // has been bound. OpenGL puts the value into the program the constant came
    // from, because that is what glProgramUniform is given. Writing into
    // whatever is bound instead left the trees without their scale and bias, so
    // their hemisphere term came out zero and the lighting passes skipped them.
    ICF vk_program_runtime::context_globals* owner(const R_constant_load& L)
    {
        if (!L.program)
            return current;
        vk_program_runtime* runtime = program_of(L.program);
        return runtime ? &runtime->contexts[contextId] : current;
    }

    ICF void write(vk_program_runtime::context_globals* target, GLuint offset, const void* data, u32 size)
    {
        if (!target)
            return;
        xr_vector<u8>& globals = target->values;
        if (size_t(offset) + size > globals.size())
            return;
        // Запись в незаполненный хвост массива: дальше он копируется целиком.
        if (target->arrayMax > target->arrayUsed && offset < target->arrayStart + target->arrayMax &&
            offset + size > target->arrayStart + target->arrayUsed)
        {
            target->arrayUsed = target->arrayMax;
            target->dirty = true;
        }
        u8* destination = globals.data() + offset;
        if (0 == std::memcmp(destination, data, size))
            return;
        std::memcpy(destination, data, size);
        target->dirty = true;
    }

    ICF void write(GLuint offset, const void* data, u32 size) { write(current, offset, data, size); }

    ICF void set(R_constant* C, R_constant_load& L, const Fmatrix& A)
    {
        VERIFY(RC_float == C->type);
        switch (L.cls)
        {
        // Столбцы матрицы шейдера -- это строки Fmatrix.
        //
        // The GL renderer handed the matrix over as four vectors built from the
        // columns of Fmatrix and asked the driver to transpose it. What ends up
        // in the shader is a column-major matrix whose columns are the rows of
        // Fmatrix -- that is, the engine's own memory, byte for byte. Rebuilding
        // those four vectors here and writing them into the block gives the
        // transpose of what the shader needs, and the level collapsed to a point.
        //
        // mat4x3 занимает те же 64 байта: столбец -- vec3, выровненный на 16, и
        // четвёртое число каждой строки Fmatrix ложится в заполнитель.
        case RC_4x4:
        case RC_3x4:
            write(owner(L), L.location, &A, sizeof(Fmatrix));
            break;

        // mat4x2: столбцы по два числа, шаг восемь байт.
        case RC_2x4:
        {
            const float columns[8] = { A._11, A._12, A._21, A._22, A._31, A._32, A._41, A._42 };
            write(owner(L), L.location, columns, sizeof(columns));
            break;
        }
        default:
#ifdef DEBUG
            xrDebug::Fatal(DEBUG_INFO, "Invalid constant run-time-type for '%s'", C->name.c_str());
#else
            NODEFAULT;
#endif
        }
    }

    ICF void set(R_constant* C, R_constant_load& L, const Fvector4& A)
    {
        VERIFY(RC_float == C->type);
        switch (L.cls)
        {
        case RC_1x1: write(owner(L), L.location, &A, sizeof(float)); break;
        case RC_1x2: write(owner(L), L.location, &A, sizeof(float) * 2); break;
        case RC_1x3: write(owner(L), L.location, &A, sizeof(float) * 3); break;
        case RC_1x4: write(owner(L), L.location, &A, sizeof(float) * 4); break;
        default:
#ifdef DEBUG
            xrDebug::Fatal(DEBUG_INFO, "Invalid constant run-time-type for '%s'", C->name.c_str());
#else
            NODEFAULT;
#endif
        }
    }

    ICF void set(R_constant* C, R_constant_load& L, float x, float y, float z, float w)
    {
        const Fvector4 value{ x, y, z, w };
        set(C, L, value);
    }

    ICF void set(R_constant* C, R_constant_load& L, float A)
    {
        VERIFY(RC_float == C->type);
        VERIFY(RC_1x1 == L.cls);
        write(owner(L), L.location, &A, sizeof(A));
    }

    ICF void set(R_constant* C, R_constant_load& L, int A)
    {
        VERIFY(RC_int == C->type || RC_bool == C->type);
        VERIFY(RC_1x1 == L.cls);
        write(owner(L), L.location, &A, sizeof(A));
    }

    // Элемент массива: шаг элемента дало отражение (L.index).
    ICF R_constant_load element(R_constant* C, u32 e)
    {
        R_constant_load L;
        if (C->destination & RC_dest_pixel) { L = C->ps; }
        if (C->destination & RC_dest_vertex) { L = C->vs; }
        if (C->destination & RC_dest_geometry) { L = C->gs; }
        if (C->destination & RC_dest_all) { L = C->pp; }
        L.location += e * L.index;
        return L;
    }

public:
    ICF void on_program_bound(u32 context_id, GLuint program)
    {
        contextId = context_id;
        vk_program_runtime* runtime = program_of(program);
        current = runtime ? &runtime->contexts[context_id] : nullptr;
    }
    ICF void next_frame() {}

    ICF void set(R_constant* C, const Fmatrix& A)
    {
        if (C->destination & RC_dest_pixel) { set(C, C->ps, A); }
        if (C->destination & RC_dest_vertex) { set(C, C->vs, A); }
        if (C->destination & RC_dest_geometry) { set(C, C->gs, A); }
        if (C->destination & RC_dest_all) { set(C, C->pp, A); }
    }

    ICF void set(R_constant* C, const Fvector4& A)
    {
        if (C->destination & RC_dest_pixel) { set(C, C->ps, A); }
        if (C->destination & RC_dest_vertex) { set(C, C->vs, A); }
        if (C->destination & RC_dest_geometry) { set(C, C->gs, A); }
        if (C->destination & RC_dest_all) { set(C, C->pp, A); }
    }

    ICF void set(R_constant* C, float x, float y, float z, float w)
    {
        const Fvector4 value{ x, y, z, w };
        set(C, value);
    }

    ICF void set(R_constant* C, float A)
    {
        if (C->destination & RC_dest_pixel) { set(C, C->ps, A); }
        if (C->destination & RC_dest_vertex) { set(C, C->vs, A); }
        if (C->destination & RC_dest_geometry) { set(C, C->gs, A); }
        if (C->destination & RC_dest_all) { set(C, C->pp, A); }
    }

    ICF void set(R_constant* C, int A)
    {
        if (C->destination & RC_dest_pixel) { set(C, C->ps, A); }
        if (C->destination & RC_dest_vertex) { set(C, C->vs, A); }
        if (C->destination & RC_dest_geometry) { set(C, C->gs, A); }
        if (C->destination & RC_dest_all) { set(C, C->pp, A); }
    }

    ICF void seta(R_constant* C, u32 e, const Fmatrix& A)
    {
        R_constant_load L = element(C, e);
        set(C, L, A);
    }

    ICF void seta(R_constant* C, u32 e, const Fvector4& A)
    {
        R_constant_load L = element(C, e);
        set(C, L, A);
    }

    ICF void seta(R_constant* C, u32 e, float x, float y, float z, float w)
    {
        const Fvector4 value{ x, y, z, w };
        seta(C, e, value);
    }

    // Подряд идущие vec4 массива одним куском (трава: четыре строки на экземпляр, до 64 экземпляров на отрисовку).
    ICF void seta_rows(R_constant* C, u32 e, const Fvector4* rows, u32 count)
    {
        if (!count)
            return;
        R_constant_load L = element(C, e);
        if (RC_1x4 == L.cls && sizeof(Fvector4) == L.index)
        {
            const u32 bytes = count * u32(sizeof(Fvector4));
            vk_program_runtime::context_globals* target = owner(L);
            if (!target || size_t(L.location) + bytes > target->values.size())
                return;
            if (e)
            {
                write(target, L.location, rows, bytes);
                return;
            }
            // Массив с начала: всё, что за этой записью, отрисовке не нужно и на видеочип не копируется.
            if (target->arrayStart != u32(L.location))
            {
                target->arrayStart = L.location;
                target->arrayMax = 0;
                target->arrayUploaded = 0;
            }
            target->arrayUsed = bytes;
            target->arrayMax = std::max(target->arrayMax, bytes);
            u8* destination = target->values.data() + L.location;
            if (bytes > target->arrayUploaded)
                target->dirty = true;
            if (0 != std::memcmp(destination, rows, bytes))
            {
                std::memcpy(destination, rows, bytes);
                target->dirty = true;
            }
            return;
        }
        for (u32 i = 0; i < count; ++i)
            seta(C, e + i, rows[i]);
    }

    ICF void flush() {}
};
} // namespace xray::render::RENDER_NAMESPACE
