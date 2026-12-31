#include "stdafx.h"

#include <glslang/Public/ShaderLang.h>
#include <glslang/Include/Types.h>
#include <SPIRV/GlslangToSpv.h>

#include <mutex>
#include <atomic>
#include <unordered_map>
#include <cstdio>
#include <cstring>

#include "vkHW.h"

// Шейдеры Vulkan-рендера: тот же GLSL, что у GL-рендера, в SPIR-V через glslang.
//
// Переписывать шейдеры под Vulkan не пришлось: ослабленные правила Vulkan в
// glslang собирают свободные uniform в один блок (xr_globals) и сами расставляют
// привязки сэмплеров и location. Проверено на всех шейдерах игры утилитой
// android/tools/vkshc -- правила Vulkan не добавили ни одной ошибки к тем, что
// даёт обычный GLSL ES.
//
// Стадии собираются парой, как монолитная программа GL-рендера на Android: при
// компоновке glslang сливает блоки xr_globals вершинной и пиксельной стадий в
// один с общей раскладкой, так что у константы одно смещение для обеих.

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
constexpr pcstr GLOBAL_BLOCK = "xr_globals";

// Пустая пиксельная стадия для проходов без неё (тени и прочие проходы только
// глубины) -- как GLEmptyFragmentShader у GL-рендера.
constexpr pcstr EMPTY_FRAGMENT = "#version 320 es\nprecision highp float;\nvoid main() {}\n";

void glslang_initialize()
{
    static std::once_flag once;
    std::call_once(once, []
    {
        glslang::InitializeProcess();
    });
}

TBuiltInResource glslang_resources()
{
    TBuiltInResource r{};
    r.maxLights = 32;
    r.maxClipPlanes = 6;
    r.maxTextureUnits = 32;
    r.maxTextureCoords = 32;
    r.maxVertexAttribs = 64;
    r.maxVertexUniformComponents = 4096;
    r.maxVaryingFloats = 64;
    r.maxVertexTextureImageUnits = 32;
    r.maxCombinedTextureImageUnits = 80;
    r.maxTextureImageUnits = 32;
    r.maxFragmentUniformComponents = 4096;
    r.maxDrawBuffers = 8;
    r.maxVertexUniformVectors = 128;
    r.maxVaryingVectors = 8;
    r.maxFragmentUniformVectors = 16;
    r.maxVertexOutputVectors = 16;
    r.maxFragmentInputVectors = 15;
    r.minProgramTexelOffset = -8;
    r.maxProgramTexelOffset = 7;
    r.maxClipDistances = 8;
    r.maxComputeWorkGroupCountX = 65535;
    r.maxComputeWorkGroupCountY = 65535;
    r.maxComputeWorkGroupCountZ = 65535;
    r.maxComputeWorkGroupSizeX = 1024;
    r.maxComputeWorkGroupSizeY = 1024;
    r.maxComputeWorkGroupSizeZ = 16;
    r.maxComputeUniformComponents = 1024;
    r.maxComputeTextureImageUnits = 16;
    r.maxComputeImageUniforms = 8;
    r.maxVaryingComponents = 60;
    r.maxVertexOutputComponents = 64;
    r.maxGeometryInputComponents = 64;
    r.maxGeometryOutputComponents = 128;
    r.maxFragmentInputComponents = 128;
    r.maxImageUnits = 8;
    r.maxCombinedImageUnitsAndFragmentOutputs = 8;
    r.maxCombinedShaderOutputResources = 8;
    r.maxGeometryTextureImageUnits = 16;
    r.maxGeometryOutputVertices = 256;
    r.maxGeometryTotalOutputComponents = 1024;
    r.maxGeometryUniformComponents = 1024;
    r.maxGeometryVaryingComponents = 64;
    r.maxTessControlInputComponents = 128;
    r.maxTessControlOutputComponents = 128;
    r.maxTessControlTextureImageUnits = 16;
    r.maxTessControlUniformComponents = 1024;
    r.maxTessControlTotalOutputComponents = 4096;
    r.maxTessEvaluationInputComponents = 128;
    r.maxTessEvaluationOutputComponents = 128;
    r.maxTessEvaluationTextureImageUnits = 16;
    r.maxTessEvaluationUniformComponents = 1024;
    r.maxTessPatchComponents = 120;
    r.maxPatchVertices = 32;
    r.maxTessGenLevel = 64;
    r.maxViewports = 16;
    r.maxCullDistances = 8;
    r.maxCombinedClipAndCullDistances = 8;
    r.maxSamples = 4;
    r.maxDualSourceDrawBuffersEXT = 1;
    r.limits.nonInductiveForLoops = true;
    r.limits.whileLoops = true;
    r.limits.doWhileLoops = true;
    r.limits.generalUniformIndexing = true;
    r.limits.generalAttributeMatrixVectorIndexing = true;
    r.limits.generalVaryingIndexing = true;
    r.limits.generalSamplerIndexing = true;
    r.limits.generalVariableIndexing = true;
    r.limits.generalConstantMatrixVectorIndexing = true;
    return r;
}

const EShMessages glslang_messages = EShMessages(EShMsgSpvRules | EShMsgVulkanRules);

void glslang_setup(glslang::TShader& shader, EShLanguage stage)
{
    shader.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, HW.apiAtLeast11 ? glslang::EShTargetVulkan_1_1 : glslang::EShTargetVulkan_1_0);
    shader.setEnvTarget(glslang::EShTargetSpv, HW.apiAtLeast11 ? glslang::EShTargetSpv_1_3 : glslang::EShTargetSpv_1_0);
    shader.setEnvInputVulkanRulesRelaxed();
    shader.setGlobalUniformBlockName(GLOBAL_BLOCK);
    shader.setGlobalUniformSet(0);
    shader.setGlobalUniformBinding(0);
    shader.setAutoMapBindings(true);
    shader.setAutoMapLocations(true);
}

// Исходник и ошибки -- рядом с игровыми данными, как у GL-рендера: logcat
// режет длинные сообщения, а без полного текста номера строк в ошибках ничего
// не говорят. Отдельными файлами: номера считаются от первой строки исходника.
void dump_failure(pcstr name, pcstr what, const xr_string& source, pcstr log)
{
    Msg("! Vulkan: shader program '%s' failed: %s", name, what);
    if (log && log[0])
    {
        string4096 head;
        xr_strcpy(head, log);
        Msg("! %s", head);
    }

#if defined(XR_PLATFORM_ANDROID)
    string_path safeName;
    xr_strcpy(safeName, name);
    for (pstr p = safeName; *p; ++p)
    {
        if (*p == '\\' || *p == '/' || *p == '|')
            *p = '_';
    }

    string_path path;
    strconcat(sizeof path, path, Core.ApplicationPath, "/failed_vk_", safeName, ".glsl");
    if (IWriter* writer = FS.w_open(path))
    {
        writer->w(source.c_str(), source.size());
        FS.w_close(writer);
    }
    if (log)
    {
        strconcat(sizeof path, path, Core.ApplicationPath, "/failed_vk_", safeName, ".errors.txt");
        if (IWriter* writer = FS.w_open(path))
        {
            writer->w(log, xr_strlen(log));
            FS.w_close(writer);
        }
    }
#else
    UNUSED(source);
#endif
}

// Выход вершинного шейдера на месте 31 (r1_cull_dist, gl_r1/r1_dynlight_io.h) становится встроенным CullDistance:
// в GLSL ES 3.2 у glslang его объявить нельзя. OpDecorate Location 31 -> BuiltIn CullDistance, той же длины.
template <typename T>
static void spirv_cull_distance(T& code)
{
    constexpr u32 opDecorate = 71, opCapability = 17, decorationLocation = 30, decorationBuiltIn = 11;
    constexpr u32 builtInCullDistance = 4, capabilityCullDistance = 33;
    bool found = false;
    for (size_t at = 5; at < code.size();)
    {
        const u32 words = code[at] >> 16, op = code[at] & 0xFFFF;
        if (!words)
            return;
        if (op == opDecorate && words == 4 && code[at + 2] == decorationLocation && code[at + 3] == 31)
        {
            code[at + 2] = decorationBuiltIn;
            code[at + 3] = builtInCullDistance;
            found = true;
        }
        at += words;
    }
    if (!found)
        return;
    const u32 capability[2] = { (2u << 16) | opCapability, capabilityCullDistance };
    code.insert(code.begin() + 5, capability, capability + 2);
}

// Привязки сэмплеров, которых эта стадия не использует.
//
// Стадии собираются в паре, чтобы блок xr_globals был у них общий, и вместе с
// ним в модуль вершинной стадии попадают объявления сэмплеров пиксельной. Живым
// glslang раздаёт номера сам, а эти остаются с нулём -- там же, где лежит блок
// констант, и там же, где друг друга. Модуль с таким набором драйвер Adreno
// отвергает целиком (VK_ERROR_UNKNOWN при сборке конвейера), поэтому лишние
// объявления получают свои свободные номера. Ни в наборе дескрипторов, ни в
// раскладке они не нужны: шейдер к ним не обращается.
u32 spirv_fix_bindings(xr_vector<u32>& code)
{
    constexpr u32 SPIRV_MAGIC = 0x07230203;
    constexpr u32 OP_DECORATE = 71;
    constexpr u32 OP_VARIABLE = 59;
    constexpr u32 DECORATION_BINDING = 33;
    constexpr u32 STORAGE_UNIFORM_CONSTANT = 0;

    if (code.size() < 5 || code[0] != SPIRV_MAGIC)
        return 0;

    xr_vector<u32> constants; // идентификаторы переменных UniformConstant
    xr_vector<std::pair<u32, size_t>> bindings; // идентификатор и место числа в коде
    u32 highest = 0;

    for (size_t i = 5; i < code.size();)
    {
        const u32 count = code[i] >> 16;
        const u32 opcode = code[i] & 0xFFFF;
        if (count == 0 || i + count > code.size())
            break;

        if (opcode == OP_VARIABLE && count >= 4 && code[i + 3] == STORAGE_UNIFORM_CONSTANT)
            constants.push_back(code[i + 2]);
        else if (opcode == OP_DECORATE && count >= 4 && code[i + 2] == DECORATION_BINDING)
        {
            bindings.emplace_back(code[i + 1], i + 3);
            highest = std::max(highest, code[i + 3]);
        }
        i += count;
    }

    u32 fixed = 0;
    for (const auto& binding : bindings)
    {
        if (code[binding.second] != 0)
            continue;
        if (std::find(constants.begin(), constants.end(), binding.first) == constants.end())
            continue; // блок констант -- он и должен лежать нулевым
        code[binding.second] = ++highest;
        ++fixed;
    }
    return fixed;
}

void reflect_uniforms(glslang::TProgram& program, vk_program& result)
{
    program.buildReflection(EShReflectionDefault);

    for (int i = 0; i < program.getNumUniformBlocks(); ++i)
    {
        const glslang::TObjectReflection& block = program.getUniformBlock(i);
        if (block.name != GLOBAL_BLOCK)
            continue;
        result.globalsSize = u32(block.size);
        result.globalsBinding = block.getBinding();
    }

    for (int i = 0; i < program.getNumUniformVariables(); ++i)
    {
        const glslang::TObjectReflection& object = program.getUniform(i);
        const glslang::TType* type = object.getType();
        if (!type)
            continue;

        vk_program_uniform uniform;
        uniform.name = object.name.c_str();
        // Как у GL-рендера: массив называется без [0].
        const size_t bracket = uniform.name.find("[0]");
        if (bracket != xr_string::npos)
            uniform.name.resize(bracket);

        uniform.offset = object.offset;
        uniform.arraySize = object.size > 0 ? object.size : 1;
        uniform.arrayStride = object.arrayStride;
        uniform.binding = object.getBinding();

        switch (type->getBasicType())
        {
        case glslang::EbtSampler:
        {
            uniform.kind = vk_uniform_sampler;
            // Вид текстуры и сравнение: по ним бэкенд проверяет, годится ли
            // текстура под привязку, и подставляет заглушку, если нет.
            const glslang::TSampler& sampler = type->getSampler();
            uniform.samplerDim = sampler.dim == glslang::Esd3D ? 1 : sampler.dim == glslang::EsdCube ? 2 : 0;
            uniform.samplerShadow = sampler.isShadow();
            break;
        }
        case glslang::EbtInt:
        case glslang::EbtUint: uniform.kind = vk_uniform_int; break;
        case glslang::EbtBool: uniform.kind = vk_uniform_bool; break;
        default: uniform.kind = vk_uniform_float; break;
        }

        if (type->isMatrix())
        {
            uniform.matrixCols = type->getMatrixCols();
            uniform.matrixRows = type->getMatrixRows();
        }
        else
            uniform.vectorSize = type->getVectorSize();

        result.uniforms.push_back(std::move(uniform));
    }

    // Входы вершинного шейдера: формат вершин может дать не все, а привязки без
    // источника в Vulkan не бывает.
    for (int i = 0; i < program.getNumPipeInputs(); ++i)
    {
        const glslang::TObjectReflection& object = program.getPipeInput(i);
        const glslang::TType* type = object.getType();
        if (!type || type->getQualifier().builtIn != glslang::EbvNone)
            continue;

        vk_program_input input;
        input.location = type->getQualifier().hasLocation() ? type->getQualifier().layoutLocation : -1;
        input.components = type->isMatrix() ? type->getMatrixRows() : type->getVectorSize();
        if (input.location >= 0)
            result.inputs.push_back(input);
    }
}

// --- Дисковый кэш SPIR-V ---------------------------------------------------------------------------------------
// glslang собирает каждую программу заново при каждом запуске и при первом показе НПС/оружия (рывки, 10-40 мс на
// программу). Готовый SPIR-V с отражением кладётся в vk_spirv_cache.bin (дозапись), ключ -- хеш текстов стадий и
// настроек сборки. Повреждённая запись просто пропускается.
namespace spv_cache
{
constexpr u32 MAGIC = 0x56505358; // 'XSPV'
constexpr u32 VERSION = 1;
constexpr size_t MAX_FILE = size_t(192) << 20;
constexpr size_t HEADER = 40;

struct key128
{
    u64 a{}, b{};
    bool operator==(const key128& o) const { return a == o.a && b == o.b; }
};
struct key_hash
{
    size_t operator()(const key128& k) const { return size_t(k.a ^ (k.b * 0x9E3779B97F4A7C15ull)); }
};
struct entry
{
    size_t offset;
    u32 size;
};

std::mutex lock;
bool loaded = false;
bool writable = true;
xr_vector<u8> blob; // payload всех записей подряд
std::unordered_map<key128, entry, key_hash> index;

void path_of(string_path& path)
{
    FS.update_path(path, "$app_data_root$", "vk_spirv_cache.bin");
    for (char* c = path; *c; ++c)
        if (*c == 0x5c)
            *c = '/';
}

u64 fnv(const void* data, size_t size, u64 h)
{
    const u8* p = static_cast<const u8*>(data);
    for (size_t i = 0; i < size; ++i)
    {
        h ^= p[i];
        h *= 0x100000001B3ull;
    }
    return h;
}

key128 make_key(const xr_string& vertex, const xr_string& fragment, u32 flags)
{
    key128 k;
    k.a = 0xCBF29CE484222325ull;
    k.b = 0x84222325CBF29CE4ull;
    const u32 header[2] = { VERSION, flags };
    k.a = fnv(header, sizeof header, k.a);
    k.b = fnv(header, sizeof header, k.b);
    const u64 sizes[2] = { vertex.size(), fragment.size() };
    k.a = fnv(sizes, sizeof sizes, k.a);
    k.b = fnv(sizes, sizeof sizes, k.b);
    k.a = fnv(vertex.data(), vertex.size(), k.a);
    k.a = fnv(fragment.data(), fragment.size(), k.a);
    k.b = fnv(fragment.data(), fragment.size(), k.b);
    k.b = fnv(vertex.data(), vertex.size(), k.b);
    return k;
}

void load_locked()
{
    if (loaded)
        return;
    loaded = true;
    string_path path;
    path_of(path);
    FILE* f = fopen(path, "rb");
    if (!f)
        return;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || size_t(n) > MAX_FILE)
    {
        fclose(f);
        writable = n <= 0; // слишком большой -- не растим дальше
        return;
    }
    xr_vector<u8> file;
    file.resize(size_t(n));
    const bool ok = fread(file.data(), 1, file.size(), f) == file.size();
    fclose(f);
    if (!ok)
        return;
    size_t at = 0;
    u32 count = 0;
    while (at + HEADER <= file.size())
    {
        u32 magic, size;
        key128 key;
        u64 check;
        memcpy(&magic, &file[at], 4);
        memcpy(&size, &file[at + 4], 4);
        memcpy(&key.a, &file[at + 8], 8);
        memcpy(&key.b, &file[at + 16], 8);
        memcpy(&check, &file[at + 24], 8);
        if (magic != MAGIC || at + HEADER + size > file.size())
            break;
        const u8* payload = &file[at + HEADER];
        if (fnv(payload, size, 0xCBF29CE484222325ull) == check)
        {
            index[key] = { blob.size(), size };
            blob.insert(blob.end(), payload, payload + size);
            ++count;
        }
        at += HEADER + size;
    }
    Msg("* Vulkan: кэш SPIR-V прочитан, программ %u, %u КБ", count, u32(blob.size() / 1024));
}

struct writer
{
    xr_vector<u8> out;
    template <typename T>
    void put(const T& v)
    {
        const u8* p = reinterpret_cast<const u8*>(&v);
        out.insert(out.end(), p, p + sizeof(T));
    }
    void words(const xr_vector<u32>& w)
    {
        put(u32(w.size()));
        const u8* p = reinterpret_cast<const u8*>(w.data());
        out.insert(out.end(), p, p + w.size() * sizeof(u32));
    }
};

struct reader
{
    const u8* p;
    size_t left;
    bool ok = true;
    template <typename T>
    T get()
    {
        T v{};
        if (left < sizeof(T))
        {
            ok = false;
            return v;
        }
        memcpy(&v, p, sizeof(T));
        p += sizeof(T);
        left -= sizeof(T);
        return v;
    }
    bool words(xr_vector<u32>& w)
    {
        const u32 n = get<u32>();
        if (!ok || size_t(n) * 4 > left)
            return ok = false;
        w.resize(n);
        memcpy(w.data(), p, size_t(n) * 4);
        p += size_t(n) * 4;
        left -= size_t(n) * 4;
        return true;
    }
};

bool fetch(const key128& key, vk_program& out)
{
    std::scoped_lock guard(lock);
    load_locked();
    const auto it = index.find(key);
    if (it == index.end())
        return false;
    reader r{ blob.data() + it->second.offset, it->second.size };
    if (!r.words(out.spirvVertex) || !r.words(out.spirvFragment))
        return false;
    out.globalsSize = r.get<u32>();
    out.globalsBinding = r.get<int>();
    const u32 uniforms = r.get<u32>();
    if (!r.ok || uniforms > 4096)
        return false;
    out.uniforms.clear();
    out.uniforms.reserve(uniforms);
    for (u32 i = 0; i < uniforms && r.ok; ++i)
    {
        vk_program_uniform u;
        const u32 len = r.get<u32>();
        if (!r.ok || len > r.left)
            return false;
        u.name.assign(reinterpret_cast<const char*>(r.p), len);
        r.p += len;
        r.left -= len;
        u.kind = vk_uniform_kind(r.get<int>());
        u.vectorSize = r.get<int>();
        u.matrixCols = r.get<int>();
        u.matrixRows = r.get<int>();
        u.offset = r.get<int>();
        u.arraySize = r.get<int>();
        u.arrayStride = r.get<int>();
        u.binding = r.get<int>();
        u.samplerDim = r.get<int>();
        u.samplerShadow = r.get<u8>() != 0;
        out.uniforms.push_back(std::move(u));
    }
    const u32 inputs = r.get<u32>();
    if (!r.ok || inputs > 256)
        return false;
    out.inputs.clear();
    for (u32 i = 0; i < inputs && r.ok; ++i)
    {
        vk_program_input in;
        in.location = r.get<int>();
        in.components = r.get<int>();
        out.inputs.push_back(in);
    }
    return r.ok;
}

void store(const key128& key, const vk_program& program)
{
    writer w;
    w.words(program.spirvVertex);
    w.words(program.spirvFragment);
    w.put(program.globalsSize);
    w.put(program.globalsBinding);
    w.put(u32(program.uniforms.size()));
    for (const vk_program_uniform& u : program.uniforms)
    {
        w.put(u32(u.name.size()));
        w.out.insert(w.out.end(), u.name.begin(), u.name.end());
        w.put(int(u.kind));
        w.put(u.vectorSize);
        w.put(u.matrixCols);
        w.put(u.matrixRows);
        w.put(u.offset);
        w.put(u.arraySize);
        w.put(u.arrayStride);
        w.put(u.binding);
        w.put(u.samplerDim);
        w.put(u8(u.samplerShadow ? 1 : 0));
    }
    w.put(u32(program.inputs.size()));
    for (const vk_program_input& in : program.inputs)
    {
        w.put(in.location);
        w.put(in.components);
    }

    std::scoped_lock guard(lock);
    load_locked();
    if (!writable || index.count(key) || blob.size() + w.out.size() > MAX_FILE)
        return;
    xr_vector<u8> record;
    const u32 magic = MAGIC, size = u32(w.out.size());
    const u64 check = fnv(w.out.data(), w.out.size(), 0xCBF29CE484222325ull);
    const auto append = [&record](const void* data, size_t n)
    {
        const u8* p = static_cast<const u8*>(data);
        record.insert(record.end(), p, p + n);
    };
    append(&magic, 4);
    append(&size, 4);
    append(&key.a, 8);
    append(&key.b, 8);
    append(&check, 8);
    append(&magic, 4); // дополнение заголовка до 40 байт
    append(&magic, 4);
    record.insert(record.end(), w.out.begin(), w.out.end());
    string_path path;
    path_of(path);
    if (FILE* f = fopen(path, "ab"))
    {
        const bool ok = fwrite(record.data(), 1, record.size(), f) == record.size();
        fclose(f);
        if (!ok)
        {
            writable = false;
            return;
        }
        index[key] = { blob.size(), size };
        blob.insert(blob.end(), w.out.begin(), w.out.end());
    }
    else
        writable = false;
}
} // namespace spv_cache
} // namespace

void vk_program_dump(GLuint id)
{
#if defined(XR_PLATFORM_ANDROID)
    vk_program program;
    if (!vk_program_get(id, program))
        return;

    string_path safeName;
    xr_strcpy(safeName, program.name.c_str());
    for (pstr p = safeName; *p; ++p)
    {
        if (*p == '\\' || *p == '/' || *p == '|')
            *p = '_';
    }

    const auto write = [&safeName](pcstr suffix, const xr_vector<u32>& code)
    {
        if (code.empty())
            return;
        string_path path;
        strconcat(sizeof path, path, Core.ApplicationPath, "/failed_vk_", safeName, suffix);
        if (IWriter* writer = FS.w_open(path))
        {
            writer->w(code.data(), u32(code.size() * sizeof(u32)));
            FS.w_close(writer);
        }
    };
    write(".vert.spv", program.spirvVertex);
    write(".frag.spv", program.spirvFragment);
    Msg("~ Vulkan: SPIR-V программы %s выгружен", program.name.c_str());
#else
    UNUSED(id);
#endif
}

std::pair<char, GLuint> VKCompileShader(GLenum stage, pcstr* buffer, size_t size, pcstr name)
{
    // Стадия запоминается как исходник: в SPIR-V она уходит в паре с другой, при
    // сборке программы, -- иначе у стадий были бы разные раскладки xr_globals.
    vk_shader shader;
    shader.stage = stage;
    shader.name = name ? name : "";
    for (size_t i = 0; i < size; ++i)
    {
        if (buffer[i])
            shader.source += buffer[i];
    }
    return { 's', vk_shader_add(std::move(shader)) };
}

// Служебная пара стадий рендера на обычном GLSL для Vulkan (проход вывода):
// привязки расставлены в исходнике, общего блока констант нет.
bool vk_compile_internal(pcstr name, pcstr vertexSource, pcstr fragmentSource, xr_vector<u32>& vertex,
    xr_vector<u32>& fragment)
{
    glslang_initialize();
    const TBuiltInResource resources = glslang_resources();

    glslang::TShader vertexShader(EShLangVertex);
    glslang::TShader fragmentShader(EShLangFragment);
    const auto setup = [&](glslang::TShader& shader, EShLanguage stage, pcstr source)
    {
        shader.setStrings(&source, 1);
        shader.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
        shader.setEnvClient(glslang::EShClientVulkan, HW.apiAtLeast11 ? glslang::EShTargetVulkan_1_1 : glslang::EShTargetVulkan_1_0);
        shader.setEnvTarget(glslang::EShTargetSpv, HW.apiAtLeast11 ? glslang::EShTargetSpv_1_3 : glslang::EShTargetSpv_1_0);
        // Fix for PC builds - ensure proper GLSL version for desktop Vulkan
        if (shader.parse(&resources, 450, false, glslang_messages))
            return true;
        Msg("! Vulkan: %s (%s): %s", name, stage == EShLangVertex ? "vertex" : "fragment", shader.getInfoLog());
        return false;
    };
    if (!setup(vertexShader, EShLangVertex, vertexSource) || !setup(fragmentShader, EShLangFragment, fragmentSource))
        return false;

    glslang::TProgram program;
    program.addShader(&vertexShader);
    program.addShader(&fragmentShader);
    if (!program.link(glslang_messages))
    {
        Msg("! Vulkan: %s (link): %s", name, program.getInfoLog());
        return false;
    }

    glslang::SpvOptions options;
    spv::SpvBuildLogger logger;
    std::vector<unsigned int> spirv;
    glslang::GlslangToSpv(*program.getIntermediate(EShLangVertex), spirv, &logger, &options);
    vertex.assign(spirv.begin(), spirv.end());
    spirv.clear();
    glslang::GlslangToSpv(*program.getIntermediate(EShLangFragment), spirv, &logger, &options);
    fragment.assign(spirv.begin(), spirv.end());
    return !vertex.empty() && !fragment.empty();
}

GLuint vk_program_link(pcstr name, GLuint ps, GLuint vs, GLuint gs)
{
    ZoneScoped;
    glslang_initialize();

    vk_shader vertex;
    if (!vk_shader_get(vs, vertex))
    {
        Msg("! Vulkan: shader program '%s' has no vertex stage", name);
        return 0;
    }

    vk_shader fragment;
    const bool hasFragment = vk_shader_get(ps, fragment);

    vk_shader geometry;
    if (gs && vk_shader_get(gs, geometry))
        Msg("! Vulkan: geometry stage of '%s' is ignored", name);

    const TBuiltInResource resources = glslang_resources();

    glslang::TShader vertexShader(EShLangVertex);
    // Нет VK_EXT_depth_clip_control (Mali и др.): Vulkan режет глубину по [0, w], а шейдеры
    // выдают [-w, w], как в GL. Переводим в конце вершинного шейдера -- та же глубина окна
    // и то же отсечение, что с negativeOneToOne.
    // 22.12, PLAN 4.11: та же обёртка поворачивает итоговый проход прямо в экран, где поворот не делает драйвер
    // (константа специализации 201 xr_rotate: 0 -- нет, 1 -- 90°, 2 -- 270°; при 0 ветку выкидывает драйвер). Поэтому
    // обёртка теперь у всех вершинных шейдеров, а перевод глубины -- только без depth_clip_control, как раньше.
    xr_string remapped = vertex.source;
    {
        // Вариантов main в исходнике несколько (под #if) -- переименовываем все, живёт один.
        bool found = false;
        for (size_t at = remapped.find("void main"); at != xr_string::npos; at = remapped.find("void main", at + 15))
        {
            remapped.replace(at, 9, "void xr_vs_main");
            found = true;
        }
        if (found)
        {
            remapped += "\nlayout(constant_id = 201) const uint xr_rotate = 0u;\nvoid main()\n{\n    xr_vs_main();\n";
            if (!HW.hasDepthClipControl)
                remapped += "    gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;\n";
            remapped += "    if (xr_rotate == 1u)\n        gl_Position.xy = gl_Position.yx;\n"
                        "    else if (xr_rotate == 2u)\n        gl_Position.xy = -gl_Position.yx;\n}\n";
        }
        else
            remapped.clear();
    }
    // Положение вершины -- invariant: в R1 одна и та же геометрия рисуется основным проходом и проходами света
    // (разные вершинные шейдеры, глубина с проверкой «меньше или равно»). Без invariant компилятор драйвера
    // сворачивает умножение матрицы по-разному в разных шейдерах, глубина расходится на последние биты, и
    // освещение пропадает на отдельных пикселях -- текстуры мерцают (замечание пользователя о статическом освещении).
    xr_string vertexText = remapped.empty() ? vertex.source : remapped;
    {
        // invariant ставится до первого использования gl_Position: после переобъявления блока gl_PerVertex,
        // а если его нет -- сразу за строками #version / #extension.
        size_t at = xr_string::npos;
        const size_t block = vertexText.find("out gl_PerVertex");
        if (block != xr_string::npos)
        {
            const size_t end = vertexText.find("};", block);
            if (end != xr_string::npos)
                at = end + 2;
        }
        if (at == xr_string::npos)
        {
            at = 0;
            while (at < vertexText.size())
            {
                size_t eol = vertexText.find('\n', at);
                if (eol == xr_string::npos)
                    eol = vertexText.size();
                const xr_string line = vertexText.substr(at, eol - at);
                const bool header = line.find("#version") == 0 || line.find("#extension") == 0 || line.find_first_not_of(" \t\r") == xr_string::npos;
                if (!header)
                    break;
                at = eol < vertexText.size() ? eol + 1 : eol;
            }
        }
        vertexText.insert(at, "\ninvariant gl_Position;\n");
    }
    const xr_string fragmentText = hasFragment ? fragment.source : xr_string(EMPTY_FRAGMENT);
    const spv_cache::key128 cacheKey = spv_cache::make_key(
        vertexText, fragmentText, (HW.hasDepthClipControl ? 1u : 0u) | (HW.apiAtLeast11 ? 2u : 0u));
    {
        vk_program cached;
        if (spv_cache::fetch(cacheKey, cached))
        {
            cached.name = name;
            cached.vs = vs;
            cached.ps = ps;
            cached.gs = gs;
            return vk_program_add(std::move(cached));
        }
    }
    const u64 compileStarted = CPU::QPC();
    const char* vertexSource = vertexText.c_str();
    vertexShader.setStrings(&vertexSource, 1);
    glslang_setup(vertexShader, EShLangVertex);
    if (!vertexShader.parse(&resources, 100, false, glslang_messages))
    {
        dump_failure(name, "vertex stage", vertex.source, vertexShader.getInfoLog());
        return 0;
    }

    glslang::TShader fragmentShader(EShLangFragment);
    const char* fragmentSource = hasFragment ? fragment.source.c_str() : EMPTY_FRAGMENT;
    fragmentShader.setStrings(&fragmentSource, 1);
    glslang_setup(fragmentShader, EShLangFragment);
    if (!fragmentShader.parse(&resources, 100, false, glslang_messages))
    {
        dump_failure(name, "fragment stage", hasFragment ? fragment.source : xr_string(EMPTY_FRAGMENT),
            fragmentShader.getInfoLog());
        return 0;
    }

    glslang::TProgram program;
    program.addShader(&vertexShader);
    program.addShader(&fragmentShader);
    if (!program.link(glslang_messages) || !program.mapIO())
    {
        dump_failure(name, "link", vertex.source, program.getInfoLog());
        return 0;
    }

    vk_program result;
    result.name = name;
    result.vs = vs;
    result.ps = ps;
    result.gs = gs;

    glslang::SpvOptions options;
    spv::SpvBuildLogger logger;
    std::vector<unsigned int> spirv;

    glslang::GlslangToSpv(*program.getIntermediate(EShLangVertex), spirv, &logger, &options);
    result.spirvVertex.assign(spirv.begin(), spirv.end());
    spirv.clear();
    glslang::GlslangToSpv(*program.getIntermediate(EShLangFragment), spirv, &logger, &options);
    result.spirvFragment.assign(spirv.begin(), spirv.end());

    if (vertexText.find("r1_cull_dist") != xr_string::npos)
        spirv_cull_distance(result.spirvVertex);
    const u32 fixedVertex = spirv_fix_bindings(result.spirvVertex);
    const u32 fixedFragment = spirv_fix_bindings(result.spirvFragment);
    if (fixedVertex || fixedFragment)
    {
        static u32 reported = 0;
        if (reported++ < 3)
            Msg("~ Vulkan: в '%s' переставлены привязки неиспользуемых сэмплеров: %u в вершинной, %u в пиксельной",
                name, fixedVertex, fixedFragment);
    }

    const std::string spvMessages = logger.getAllMessages();
    if (!spvMessages.empty())
        Msg("~ Vulkan: SPIR-V for '%s': %s", name, spvMessages.c_str());

    reflect_uniforms(program, result);
    {
        // Сколько стоит сборка без кэша: суммарно по запуску, строка раз в 16 программ.
        static std::atomic<u64> totalTicks{ 0 };
        static std::atomic<u32> built{ 0 };
        const u64 spent = CPU::QPC() - compileStarted;
        const u64 total = totalTicks.fetch_add(spent) + spent;
        const u32 count = built.fetch_add(1) + 1;
        if (count % 16 == 0)
            Msg("* Vulkan: собрано программ без кэша %u, всего %.0f мс (последняя %.1f мс)", count,
                double(total) * 1000.0 / double(CPU::qpc_freq), double(spent) * 1000.0 / double(CPU::qpc_freq));
    }
    spv_cache::store(cacheKey, result);

    return vk_program_add(std::move(result));
}
} // namespace xray::render::RENDER_NAMESPACE
