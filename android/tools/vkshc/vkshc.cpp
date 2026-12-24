// vkshc -- прогон шейдеров движка через glslang.
//
// Исходник собирается так же, как CRender::shader_compile на Android: строки
// опций впереди, затем файл с текстовой подстановкой каждого #include "x"
// (без учёта комментариев -- как в shader_sources_manager). Режимы:
//   es  -- GLSL ES без Vulkan: контроль, что ошибки не от строгости glslang;
//   vk  -- Vulkan, ослабленные правила: свободные uniform собираются в один
//          блок, привязки и location расставляются автоматически, на выходе
//          SPIR-V.
//
// vkshc <каталог shaders/gl> <es|vk> <base|skin|adv> [файл...]

#include <glslang/Public/ShaderLang.h>
#include <glslang/Include/Types.h>
#include <SPIRV/GlslangToSpv.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::string g_root;

static bool read_file(const std::string& path, std::string& out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
        return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

static bool expand(std::string name, std::string& out, std::string& err, int depth = 0)
{
    std::replace(name.begin(), name.end(), '\\', '/');
    // Файловая система движка приводит имена к нижнему регистру (xr_fs_strlwr).
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    std::string data;
    if (depth > 32 || !read_file(g_root + "/" + name, data))
    {
        err = "не открылся include: " + name;
        return false;
    }
    data += "\n";
    size_t pos = 0;
    for (;;)
    {
        const size_t i = data.find("#include", pos);
        if (i == std::string::npos)
            break;
        out.append(data, pos, i - pos);
        const size_t q1 = data.find('"', i);
        const size_t q2 = q1 == std::string::npos ? q1 : data.find('"', q1 + 1);
        if (q2 == std::string::npos)
        {
            err = "кривой include в " + name;
            return false;
        }
        if (!expand(data.substr(q1 + 1, q2 - q1 - 1), out, err, depth + 1))
            return false;
        pos = q2 + 1;
    }
    out.append(data, pos, std::string::npos);
    return true;
}

static TBuiltInResource resources()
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

// Строки опций -- по образцу rgl_shaders.cpp (ветка XR_PLATFORM_ANDROID).
static std::string options(const std::string& name, const std::string& ext, const std::string& set)
{
    std::vector<std::string> o = {
        "#version 320 es",
        "#define XR_GLSL_ES 1",
        "precision highp float;",
        "precision highp int;",
        "precision highp sampler2D;",
        "precision highp sampler3D;",
        "precision highp samplerCube;",
        "precision highp sampler2DShadow;",
        "#pragma optimize (on)",
        "// " + name + "." + ext,
    };
    const auto def = [&](const char* n, const char* v) { o.push_back(std::string("#define ") + n + "\t" + v); };
    def("SMAP_size", "2048");
    def("FP16_FILTER", "1");
    def("FP16_BLEND", "1");
    def("USE_HWSMAP", "1");
    def("USE_HWSMAP_PCF", "1");
    def("USE_BRANCHING", "1");
    def("USE_VTF", "1");
    if (set == "skin")
        def("SKIN_2", "1");
    else
        def("SKIN_NONE", "1");
    if (set == "adv")
    {
        def("USE_SOFT_PARTICLES", "1");
        def("USE_DOF", "1");
        def("SUN_SHAFTS_QUALITY", "1");
        def("SSAO_QUALITY", "1");
        def("SUN_QUALITY", "1");
    }
    def("SM_4_1", "1");
    std::string s;
    for (auto& l : o)
        s += l + "\n";
    return s;
}

struct Result
{
    bool ok{};
    std::string log;
    size_t spirv_words{};
    int globals_size{ -1 };
    int samplers{};
};

static Result compile(const std::string& file, const std::string& mode, const std::string& set)
{
    Result res;
    const std::string ext = fs::path(file).extension().string().substr(1);
    const std::string name = fs::path(file).stem().string();
    const EShLanguage stage = ext == "vs" ? EShLangVertex : EShLangFragment;

    std::string src = options(name, ext, set), err;
    if (!expand(file, src, err))
    {
        res.log = err;
        return res;
    }

    glslang::TShader shader(stage);
    const char* strings[] = { src.c_str() };
    shader.setStrings(strings, 1);

    EShMessages msgs = EShMsgDefault;
    if (mode == "vk")
    {
        shader.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
        shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
        shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
        shader.setEnvInputVulkanRulesRelaxed();
        shader.setGlobalUniformBlockName("xr_globals");
        shader.setGlobalUniformSet(0);
        shader.setGlobalUniformBinding(0);
        shader.setAutoMapBindings(true);
        shader.setAutoMapLocations(true);
        msgs = EShMessages(EShMsgSpvRules | EShMsgVulkanRules);
    }
    else
    {
        shader.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientNone, 0);
    }

    const TBuiltInResource r = resources();
    if (!shader.parse(&r, 100, false, msgs))
    {
        res.log = shader.getInfoLog();
        return res;
    }

    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(msgs))
    {
        res.log = std::string("link: ") + program.getInfoLog();
        return res;
    }
    if (mode == "vk")
    {
        if (!program.mapIO())
        {
            res.log = std::string("mapIO: ") + program.getInfoLog();
            return res;
        }
        std::vector<unsigned> spirv;
        spv::SpvBuildLogger logger;
        glslang::SpvOptions opt;
        glslang::GlslangToSpv(*program.getIntermediate(stage), spirv, &logger, &opt);
        res.spirv_words = spirv.size();
        const std::string msg = logger.getAllMessages();
        if (!msg.empty())
            res.log += "spv: " + msg;
        program.buildReflection(EShReflectionAllBlockVariables);
        for (int i = 0; i < program.getNumUniformBlocks(); ++i)
            if (program.getUniformBlock(i).name == "xr_globals")
                res.globals_size = program.getUniformBlock(i).size;
        for (int i = 0; i < program.getNumUniformVariables(); ++i)
        {
            const auto* t = program.getUniform(i).getType();
            if (t && t->getBasicType() == glslang::EbtSampler)
                ++res.samplers;
        }
    }
    res.ok = true;
    return res;
}

static std::string normalize(const std::string& line)
{
    static const std::regex pos(R"(\d+:\d+:)");
    static const std::regex quoted(R"('[^']*')");
    std::string s = std::regex_replace(line, pos, "");
    s = std::regex_replace(s, quoted, "'*'");
    return s.substr(0, 140);
}

int main(int argc, char** argv)
{
    if (argc < 4)
    {
        std::fprintf(stderr, "vkshc <shaders/gl> <es|vk> <base|skin|adv> [файл...]\n");
        return 2;
    }
    g_root = argv[1];
    const std::string mode = argv[2], set = argv[3];

    std::vector<std::string> files;
    for (int i = 4; i < argc; ++i)
        files.push_back(argv[i]);
    if (files.empty())
        for (auto& e : fs::directory_iterator(g_root))
        {
            const auto ext = e.path().extension().string();
            if (ext == ".vs" || ext == ".ps")
                files.push_back(e.path().filename().string());
        }
    std::sort(files.begin(), files.end());

    glslang::InitializeProcess();

    int ok = 0, failed = 0, maxGlobals = 0, maxSamplers = 0;
    std::string maxGlobalsFile, maxSamplersFile;
    std::map<std::string, std::pair<int, std::string>> groups;
    std::ofstream log("vkshc_" + mode + "_" + set + ".log");

    for (auto& f : files)
    {
        const Result r = compile(f, mode, set);
        if (r.ok)
        {
            ++ok;
            if (r.globals_size > maxGlobals)
                maxGlobals = r.globals_size, maxGlobalsFile = f;
            if (r.samplers > maxSamplers)
                maxSamplers = r.samplers, maxSamplersFile = f;
        }
        else
            ++failed;

        log << "== " << f << (r.ok ? " ok" : " FAILED") << " spirv=" << r.spirv_words
            << " globals=" << r.globals_size << " samplers=" << r.samplers << "\n" << r.log << "\n";

        if (!r.ok)
        {
            std::istringstream ls(r.log);
            std::string line;
            bool first = true;
            while (std::getline(ls, line))
            {
                if (line.find("ERROR") == std::string::npos && line.rfind("link", 0) != 0 &&
                    line.rfind("mapIO", 0) != 0 && line.find("include") == std::string::npos)
                    continue;
                if (line.find("compilation terminated") != std::string::npos)
                    continue;
                if (!first)
                    continue; // первая ошибка -- причина, остальные чаще её следствие
                first = false;
                auto& g = groups[normalize(line)];
                if (!g.first++)
                    g.second = f;
            }
        }
    }

    std::printf("%s/%s: всего %zu, собрано %d, ошибок %d\n", mode.c_str(), set.c_str(), files.size(), ok, failed);
    if (mode == "vk")
        std::printf("  наибольший блок констант: %d байт (%s), больше всего сэмплеров: %d (%s)\n", maxGlobals,
            maxGlobalsFile.c_str(), maxSamplers, maxSamplersFile.c_str());
    std::vector<std::pair<std::string, std::pair<int, std::string>>> sorted(groups.begin(), groups.end());
    std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.second.first > b.second.first; });
    for (size_t i = 0; i < sorted.size() && i < 25; ++i)
        std::printf("  %3d  %s   [%s]\n", sorted[i].second.first, sorted[i].first.c_str(),
            sorted[i].second.second.c_str());

    glslang::FinalizeProcess();
    return failed ? 1 : 0;
}
