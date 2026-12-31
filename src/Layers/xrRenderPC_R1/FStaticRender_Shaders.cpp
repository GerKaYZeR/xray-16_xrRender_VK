#include "stdafx.h"
#include "FStaticRender.h"

#include "Layers/xrRender/ShaderResourceTraits.h"
#include "r1_precision.h"
#include "Layers/xrRender/varying_precision.h"
#include "Layers/xrRender/sampler_precision.h"
#include "Layers/xrRender/vertex_s16.h"

// Шейдеры «Статического освещения» (r1): GLSL ES из shaders/gl_r1 через слой
// Vulkan (glslang -> SPIR-V), как у ступеней r2a...r4 (xrRenderPC_GL/rgl_shaders.cpp,
// откуда взяты сборка исходников с #include и передача в CreateHWShader).
// Определения -- те же, что давал DX9-вариант R1: только скиннинг.

namespace xray::render::RENDER_NAMESPACE
{
template <typename T>
static GLuint create_shader(pcstr* buffer, size_t const buffer_size, cpcstr filename,
    T*& result, const GLenum* format)
{
    auto [type, output] = ShaderTypeTraits<T>::CreateHWShader(buffer, buffer_size, result->sh, format, filename);

    // Parse constant, texture, sampler binding
    if (output != 0)
    {
        result->sh = output;
        if (type == 'p')
            result->constants.parse(&output, ShaderTypeTraits<T>::GetShaderDest());
    }
    return output;
}

static GLuint create_shader(cpcstr pTarget, pcstr* buffer, size_t const buffer_size,
    cpcstr filename, void*& result, const GLenum* format)
{
    switch (pTarget[0])
    {
    case 'p':
        return create_shader(buffer, buffer_size, filename, (SPS*&)result, format);
    case 'v':
        return create_shader(buffer, buffer_size, filename, (SVS*&)result, format);
    case 'g':
        return create_shader(buffer, buffer_size, filename, (SGS*&)result, format);
    case 'c':
        return create_shader(buffer, buffer_size, filename, (SCS*&)result, format);
    case 'h':
        return create_shader(buffer, buffer_size, filename, (SHS*&)result, format);
    case 'd':
        return create_shader(buffer, buffer_size, filename, (SDS*&)result, format);
    default:
        NODEFAULT;
        return 0;
    }
}

class shader_name_holder
{
    size_t pos{};
    string_path name;

public:
    void append(cpcstr string)
    {
        const size_t size = xr_strlen(string);
        for (size_t i = 0; i < size; ++i)
        {
            name[pos] = string[i];
            ++pos;
        }
    }

    void append(u32 value)
    {
        name[pos] = '0' + char(value); // NOLINT
        ++pos;
    }

    void finish()
    {
        name[pos] = '\0';
    }

    pcstr c_str() const { return name; }
};

class shader_options_holder
{
    size_t pos{};
    string512 m_options[128];

public:
    void add(cpcstr string)
    {
        strconcat(m_options[pos++], string, "\n");
    }

    void add(cpcstr name, cpcstr value)
    {
        // It's important to have postfix increment!
        strconcat(m_options[pos++], "#define ", name, "\t", value, "\n");
    }

    void finish()
    {
        m_options[pos][0] = '\0';
    }

    [[nodiscard]] size_t size() const { return pos; }
    string512& operator[](size_t idx) { return m_options[idx]; }
};

class shader_sources_manager
{
    pcstr* m_sources{};
    size_t m_sources_lines{};
    xr_vector<pstr> m_source, m_includes;

public:
    ~shader_sources_manager()
    {
        // Free string resources
        xr_free(m_sources);
        for (pstr include : m_includes)
            xr_free(include);
        m_source.clear();
        m_includes.clear();
    }

    [[nodiscard]] auto get() const { return m_sources; }
    [[nodiscard]] auto length() const { return m_sources_lines; }

    void compile(IReader* file, shader_options_holder& options)
    {
        load_includes(file);
        apply_options(options);
    }

private:
    // TODO: OGL: make ignore commented includes
    void load_includes(IReader* file)
    {
        cpcstr sourceData = static_cast<cpcstr>(file->pointer());
        const size_t dataLength = file->length();

        // Copy source file data into a null-terminated buffer
        cpstr data = xr_alloc<char>(dataLength + 2);
        CopyMemory(data, sourceData, dataLength);
        data[dataLength] = '\n';
        data[dataLength + 1] = '\0';
        m_includes.push_back(data);
        m_source.push_back(data);

        string_path path;
        pstr str = data;
        while (strstr(str, "#include") != nullptr)
        {
            // Get filename of include directive
            str = strstr(str, "#include"); // Find the include directive
            char* fn = strchr(str, '"') + 1; // Get filename, skip quotation
            *str = '\0'; // Terminate previous source
            str = strchr(fn, '"'); // Get end of filename path
            *str = '\0'; // Terminate filename path

            // Create path to included shader
            strconcat(path, RImplementation.getShaderPath(), fn);
            FS.update_path(path, _game_shaders_, path);
            while (cpstr sep = strchr(path, '/'))
                *sep = '\\';

            // Open and read file, recursively load includes
            IReader* R = FS.r_open(path);
            R_ASSERT2(R, path);
            load_includes(R);
            FS.r_close(R);

            // Add next source, skip quotation
            ++str;
            m_source.push_back(str);
        }
    }

    void apply_options(shader_options_holder& options)
    {
        // Compile sources list
        m_sources_lines = m_source.size() + options.size();
        m_sources = xr_alloc<pcstr>(m_sources_lines);

        // Make define lines
        for (size_t i = 0; i < options.size(); ++i)
        {
            m_sources[i] = options[i];
        }
        CopyMemory(m_sources + options.size(), m_source.data(), m_source.size() * sizeof(pstr));
    }
};

HRESULT CRender::shader_compile(pcstr name, IReader* fs, pcstr pFunctionName, pcstr pTarget, u32 Flags, void*& result)
{
    UNUSED(pFunctionName);
    UNUSED(Flags);

    shader_options_holder options;
    shader_name_holder sh_name;
    string64 c_name;

    options.add("#version 320 es");
#ifdef USE_VK
    // Отсев треугольников вне света лампы (r1_dynlight_io.h) -- где чип это умеет.
    if (pTarget[0] == 'v' && HW.hasCullDistance)
        options.add("#define R1_LIGHT_CULL 1");
#endif
    options.add("#define XR_GLSL_ES 1");
    // Точность: как у остальных мобильных рендеров -- highp (см. rgl_shaders.cpp).
    options.add("precision highp float;");
    options.add("precision highp int;");
    options.add("precision highp sampler2D;");
    options.add("precision highp sampler3D;");
    options.add("precision highp samplerCube;");
    options.add("precision highp sampler2DShadow;");

    xr_sprintf(c_name, "// %s.%s (r1)", name, pTarget);
    options.add(c_name);

    // Пиксельная стадия: туман и альфа-тест в конце шейдера (common.h, r1_ps_final).
    if (pTarget[0] == 'p')
        options.add("#define R1_PS 1");

    // Освещение вершин в 16 бит (XR_MP в gl_r1/common.h и *.vs, PLAN 15.7); r1_fp16 0 -- полная точность.
    if (!ps_r1_fp16)
        options.add("#define XR_MP");

    const auto appendShaderOption = [&](u32 option, cpcstr macro, cpcstr value)
    {
        if (option)
            options.add(macro, value);
        sh_name.append(option);
    };

    // Тень Чернобыля: шейдеры r1 её архивов в нескольких местах иные, чем у ЧН, с которых портирован gl_r1
    // (свет неба в картах освещения -- в цвете, небо x2, альфа облаков, лампы, деревья). Сверено 15.10.
    appendShaderOption(ShadowOfChernobylMode, "R1_SOC", "1");
    appendShaderOption(o.forceskinw, "SKIN_COLOR", "1");
    appendShaderOption(m_skinning < 0, "SKIN_NONE", "1");
    appendShaderOption(0 == m_skinning, "SKIN_0", "1");
    appendShaderOption(1 == m_skinning, "SKIN_1", "1");
    appendShaderOption(2 == m_skinning, "SKIN_2", "1");
    appendShaderOption(3 == m_skinning, "SKIN_3", "1");
    appendShaderOption(4 == m_skinning, "SKIN_4", "1");
    // Улучшенный R1: пер-пиксельные нормали (s_bump), спекуляр, карта теней солнца.
    appendShaderOption(ps_r1p ? 1 : 0, "R1P", "1");
    appendShaderOption(r1p_full() ? 1 : 0, "R1P_FULL", "1");
#if !defined(XR_PLATFORM_ANDROID)
    appendShaderOption(r1p_full() ? 1 : 0, "R1P_SSR", "1"); // отражения с экрана: на телефонах их нет
#endif

    options.finish();
    sh_name.finish();

    char extension[3];
    strncpy_s(extension, pTarget, 2);

    string_path filename;
    strconcat(sizeof(filename), filename, "gl_r1" DELIMITER, name, ".", extension, DELIMITER, sh_name.c_str());

    // Двоичного кеша нет и у Vulkan-ступеней: SPIR-V собирается при загрузке,
    // готовые конвейеры кеширует сам бэкенд.
    shader_sources_manager sources;
    sources.compile(fs, options);

    // Половинная точность (r1_fp16, после vid_restart; затронуты lite2, lite, r1):
    //  - пиксельная стадия: локальные half -> mediump (r1_precision.h, PLAN 4.9);
    //  - вершинная и пиксельная: выходы/входы цвета и тумана (COLORn, FOG) -> mediump (varying_precision.h, PLAN 15.1).
    // Тот же текст одним куском; r1_fp16 0 -- прежняя полная точность (A/B).
    // ����� ���������� ������� -- ����� ��������� SNORM->����� (vertex_s16.h, PLAN 16.1), ���������� �� r1_fp16.
    if ((ps_r1_fp16 && pTarget[0] == 'p') || pTarget[0] == 'v')
    {
        std::string text;
        for (size_t i = 0; i < sources.length(); ++i)
            text += sources.get()[i];
        unsigned relaxed = 0, varyings = 0, samplers = 0, inputs = 0;
        if (pTarget[0] == 'v')
            text = vertex_s16::apply(text, inputs);
        if (ps_r1_fp16)
        {
            if (pTarget[0] == 'p')
                text = r1_precision::relax(text, relaxed);
            text = varying_precision::relax(text, pTarget[0], varyings);
            text = sampler_precision::relax(text, samplers); // PLAN 15.2
        }
        if (relaxed || varyings || samplers || inputs)
        {
            pcstr one = text.c_str();
            const GLuint program = create_shader(pTarget, &one, 1, filename, result, nullptr);
            return program ? S_OK : E_FAIL;
        }
    }
    const GLuint program = create_shader(pTarget, sources.get(), sources.length(), filename, result, nullptr);

    return program ? S_OK : E_FAIL;
}
} // namespace xray::render::RENDER_NAMESPACE
