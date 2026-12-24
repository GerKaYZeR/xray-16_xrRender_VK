#pragma once

// Сколько констант уезжает в шейдеры за кадр -- для замеров.
extern u32 g_gl_uniform_calls;


namespace xray::render::RENDER_NAMESPACE
{
#if defined(XR_PLATFORM_ANDROID)
// Значения констант принадлежат программе OpenGL, а программы общие для всех
// бэкендов -- немедленного, каскадов солнца, пакетов теней. Когда у каждого
// бэкенда был свой кэш, один пропускал загрузку, помня своё прошлое значение,
// хотя другой уже записал в ту же программу своё: у бэкендов из пула кэш вдобавок
// не устаревал никогда (next_frame зовётся только у немедленного). Карта тени
// строилась с чужой матрицей, и солнце выпадало. Кэш теперь один, как и сами
// программы, и поэтому может жить между кадрами.
struct gl_uniform_slot
{
    u32 size{};
    u8 data[64]{};
};

struct gl_uniform_program_cache
{
    std::unordered_map<GLuint, std::vector<gl_uniform_slot>> programs;
    GLuint bound{};
};

inline gl_uniform_program_cache& gl_uniform_cache()
{
    static gl_uniform_program_cache cache;
    return cache;
}

// Программу удалили -- её номер могут выдать новой. Запись не удаляется, а
// очищается: на неё может указывать бэкенд.
inline void gl_uniform_cache_forget(GLuint program)
{
    auto& cache = gl_uniform_cache();
    const auto it = cache.programs.find(program);
    if (it != cache.programs.end())
        it->second.clear();
    if (cache.bound == program)
        cache.bound = 0;
}
#endif

class ECORE_API R_constants
{
private:
#if defined(XR_PLATFORM_ANDROID)
    std::vector<gl_uniform_slot>* currentSlots{};

    ICF bool needs_upload(GLint location, const void* data, u32 size)
    {
        if (!currentSlots || location < 0 || size > sizeof(gl_uniform_slot::data))
            return true;

        auto& slots = *currentSlots;
        if (slots.size() <= size_t(location))
            slots.resize(size_t(location) + 1);

        gl_uniform_slot& slot = slots[location];
        if (slot.size == size && 0 == memcmp(slot.data, data, size))
            return false;

        slot.size = size;
        memcpy(slot.data, data, size);
        return true;
    }

public:
    ICF void on_program_bound(GLuint program)
    {
        auto& cache = gl_uniform_cache();
        currentSlots = &cache.programs[program];
        cache.bound = program;
    }
    ICF void next_frame() {}

private:
#else
    // Кэш значений констант.
    //
    // Без него каждая отрисовка отправляла в драйвер весь свой набор констант
    // заново -- на уровне это тридцать-сорок тысяч вызовов glUniform за кадр,
    // по полсотни на каждую отрисовку, и почти все с теми же значениями, что и
    // мгновение назад. Значения хранятся отдельно для каждой программы (в
    // OpenGL состояние констант принадлежит программе) и живут один кадр:
    // programm можно удалить и создать заново с тем же номером, а внутри кадра
    // такого не бывает.
    struct CacheSlot
    {
        u32 gen{};
        u32 size{};
        u8 data[64]{};
    };

    std::unordered_map<GLuint, std::vector<CacheSlot>> uniformCache;
    std::vector<CacheSlot>* currentSlots{};
    u32 cacheGen{ 1 };

    ICF bool needs_upload(GLint location, const void* data, u32 size)
    {
        if (!currentSlots || location < 0 || size > sizeof(CacheSlot::data))
            return true;

        auto& slots = *currentSlots;
        if (slots.size() <= size_t(location))
            slots.resize(size_t(location) + 1);

        CacheSlot& slot = slots[location];
        if (slot.gen == cacheGen && slot.size == size && 0 == memcmp(slot.data, data, size))
            return false;

        slot.gen = cacheGen;
        slot.size = size;
        memcpy(slot.data, data, size);
        return true;
    }

public:
    // Вызывается при смене шейдерной программы и в начале кадра.
    ICF void on_program_bound(GLuint program) { currentSlots = &uniformCache[program]; }
    ICF void next_frame() { ++cacheGen; currentSlots = nullptr; }

private:
#endif
    // fp, non-array versions
    ICF void set(R_constant* C, R_constant_load& L, const Fmatrix& A)
    {
        VERIFY(RC_float == C->type);
        Fvector4 it[4];
        switch (L.cls)
        {
        case RC_2x4:
            it[0].set(A._11, A._21, A._31, A._41);
            it[1].set(A._12, A._22, A._32, A._42);
            if (GLAD_GL_ARB_separate_shader_objects)
                CHK_GL(glProgramUniformMatrix4x2fv(L.program, L.location, 1, GL_TRUE, (float*)&it));
            else
            {
                if (needs_upload(L.location, &it, sizeof(Fvector4) * 2))
                {
                    CHK_GL(glUniformMatrix4x2fv(L.location, 1, GL_TRUE, (float*)&it)); ++g_gl_uniform_calls;
                }
            }
            break;

        case RC_3x4:
            it[0].set(A._11, A._21, A._31, A._41);
            it[1].set(A._12, A._22, A._32, A._42);
            it[2].set(A._13, A._23, A._33, A._43);
            if (GLAD_GL_ARB_separate_shader_objects)
                CHK_GL(glProgramUniformMatrix4x3fv(L.program, L.location, 1, GL_TRUE, (float*)&it));
            else
            {
                if (needs_upload(L.location, &it, sizeof(Fvector4) * 3))
                {
                    CHK_GL(glUniformMatrix4x3fv(L.location, 1, GL_TRUE, (float*)&it)); ++g_gl_uniform_calls;
                }
            }
            break;

        case RC_4x4:
            it[0].set(A._11, A._21, A._31, A._41);
            it[1].set(A._12, A._22, A._32, A._42);
            it[2].set(A._13, A._23, A._33, A._43);
            it[3].set(A._14, A._24, A._34, A._44);
            if (GLAD_GL_ARB_separate_shader_objects)
                CHK_GL(glProgramUniformMatrix4fv(L.program, L.location, 1, GL_TRUE, (float*)&it));
            else
            {
                if (needs_upload(L.location, &it, sizeof(Fvector4) * 4))
                {
                    CHK_GL(glUniformMatrix4fv(L.location, 1, GL_TRUE, (float*)&it)); ++g_gl_uniform_calls;
                }
            }
            break;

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
        case RC_1x2:
            if (GLAD_GL_ARB_separate_shader_objects)
                CHK_GL(glProgramUniform2fv(L.program, L.location, 1, (float*)&A));
            else
            {
                if (needs_upload(L.location, &A, sizeof(float) * 2))
                {
                    CHK_GL(glUniform2fv(L.location, 1, (float*)&A)); ++g_gl_uniform_calls;
                }
            }
            break;

        case RC_1x3:
            if (GLAD_GL_ARB_separate_shader_objects)
                CHK_GL(glProgramUniform3fv(L.program, L.location, 1, (float*)&A));
            else
            {
                if (needs_upload(L.location, &A, sizeof(float) * 3))
                {
                    CHK_GL(glUniform3fv(L.location, 1, (float*)&A)); ++g_gl_uniform_calls;
                }
            }
            break;

        case RC_1x4:
            if (GLAD_GL_ARB_separate_shader_objects)
                CHK_GL(glProgramUniform4fv(L.program, L.location, 1, (float*)&A));
            else
            {
                if (needs_upload(L.location, &A, sizeof(float) * 4))
                {
                    CHK_GL(glUniform4fv(L.location, 1, (float*)&A)); ++g_gl_uniform_calls;
                }
            }
            break;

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
        VERIFY(RC_float == C->type);
        switch (L.cls)
        {
        case RC_1x2:
            if (GLAD_GL_ARB_separate_shader_objects)
                CHK_GL(glProgramUniform2f(L.program, L.location, x, y));
            else
            {
                const float tmp[2] = { x, y };
                if (needs_upload(L.location, tmp, sizeof(tmp)))
                {
                    CHK_GL(glUniform2f(L.location, x, y)); ++g_gl_uniform_calls;
                }
            }
            break;

        case RC_1x3:
            if (GLAD_GL_ARB_separate_shader_objects)
                CHK_GL(glProgramUniform3f(L.program, L.location, x, y, z));
            else
            {
                const float tmp[3] = { x, y, z };
                if (needs_upload(L.location, tmp, sizeof(tmp)))
                {
                    CHK_GL(glUniform3f(L.location, x, y, z)); ++g_gl_uniform_calls;
                }
            }
            break;

        case RC_1x4:
            if (GLAD_GL_ARB_separate_shader_objects)
                CHK_GL(glProgramUniform4f(L.program, L.location, x, y, z, w));
            else
            {
                const float tmp[4] = { x, y, z, w };
                if (needs_upload(L.location, tmp, sizeof(tmp)))
                {
                    CHK_GL(glUniform4f(L.location, x, y, z, w)); ++g_gl_uniform_calls;
                }
            }
            break;

        default:
#ifdef DEBUG
			xrDebug::Fatal(DEBUG_INFO, "Invalid constant run-time-type for '%s'", C->name.c_str());
#else
            NODEFAULT;
#endif
        }
    }

    // scalars, non-array versions
    ICF void set(R_constant* C, R_constant_load& L, float A)
    {
        VERIFY(RC_float == C->type);
        VERIFY(RC_1x1 == L.cls);
        if (GLAD_GL_ARB_separate_shader_objects)
            CHK_GL(glProgramUniform1f(L.program, L.location, A));
        else
        {
            const float tmp = A;
            if (needs_upload(L.location, &tmp, sizeof(tmp)))
            {
                CHK_GL(glUniform1f(L.location, A)); ++g_gl_uniform_calls;
            }
        }
    }

    ICF void set(R_constant* C, R_constant_load& L, int A)
    {
        VERIFY(RC_int == C->type);
        VERIFY(RC_1x1 == L.cls);
        if (GLAD_GL_ARB_separate_shader_objects)
            CHK_GL(glProgramUniform1i(L.program, L.location, A));
        else
        {
            const int tmp = A;
            if (needs_upload(L.location, &tmp, sizeof(tmp)))
            {
                CHK_GL(glUniform1i(L.location, A)); ++g_gl_uniform_calls;
            }
        }
    }

public:
    // fp, non-array versions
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
        if (C->destination & RC_dest_pixel) { set(C, C->ps, x, y, z, w); }
        if (C->destination & RC_dest_vertex) { set(C, C->vs, x, y, z, w); }
        if (C->destination & RC_dest_geometry) { set(C, C->gs, x, y, z, w); }
        if (C->destination & RC_dest_all) { set(C, C->pp, x, y, z, w); }
    }

    // scalars, non-array versions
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

    // fp, array versions
    ICF void seta(R_constant* C, u32 e, const Fmatrix& A)
    {
        R_constant_load L;
        if (C->destination & RC_dest_pixel) { L = C->ps; }
        if (C->destination & RC_dest_vertex) { L = C->vs; }
        if (C->destination & RC_dest_geometry) { L = C->gs; }
        if (C->destination & RC_dest_all) { L = C->pp; }
        L.location += e;
        set(C, L, A);
    }

    ICF void seta(R_constant* C, u32 e, const Fvector4& A)
    {
        R_constant_load L;
        if (C->destination & RC_dest_pixel) { L = C->ps; }
        if (C->destination & RC_dest_vertex) { L = C->vs; }
        if (C->destination & RC_dest_geometry) { L = C->gs; }
        if (C->destination & RC_dest_all) { L = C->pp; }
        L.location += e;
        set(C, L, A);
    }

    ICF void seta(R_constant* C, u32 e, float x, float y, float z, float w)
    {
        R_constant_load L;
        if (C->destination & RC_dest_pixel) { L = C->ps; }
        if (C->destination & RC_dest_vertex) { L = C->vs; }
        if (C->destination & RC_dest_geometry) { L = C->gs; }
        if (C->destination & RC_dest_all) { L = C->pp; }
        L.location += e;
        set(C, L, x, y, z, w);
    }

    // TODO: OGL: Implement constant caching through UBOs
    ICF void flush() { }
};
} // namespace xray::render::RENDER_NAMESPACE
