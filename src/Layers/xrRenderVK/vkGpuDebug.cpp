#include "stdafx.h"
#pragma hdrstop

#include "vkGpuDebug.h"

#ifdef XR_GPU_DEBUG
#include "vkHW.h"
#include "vkResources.h"
#include "xrCore/FS.h"
#include "xrEngine/IGame_Level.h"

#include <cmath>
#include <cstdarg>
#include <ctime>
#include <mutex>
#include <unordered_map>

namespace xray::render::RENDER_NAMESPACE::gpudbg
{
int g_level = 1, g_test = 0;

namespace
{
constexpr u32 FRAMES = 4, DRAW_BITS = 13, DRAWS = (1u << DRAW_BITS) - 1;
constexpr u32 UPLOADS = R__NUM_CONTEXTS; // ячейка меток загрузки текстур
constexpr u32 TEXTURES = 12;

struct record
{
    pcstr program{};
    GLuint programId{};
    VkPipeline pipeline{};
    GLuint vb{}, vb2{}, ib{};
    u32 stride{}, stride2{}, count{}, first{};
    s32 base{};
    GLuint textures[TEXTURES]{};
    GLuint color{}, depth{};
    const void* globals{};
    u32 globalsSize{};
    VkViewport viewport{};
    VkRect2D scissor{};
    u16 width{}, height{}, pass{};
    u8 textureCount{}, primitive{}, cull{}, z{}, zFunc{}, stencil{};
    bool indexed{}, blend{}, wrong{};
};

struct frame_log
{
    u32 frame{ u32(-1) };
    xr_vector<record> draws;
};
frame_log logs[R__NUM_CONTEXTS][FRAMES];

VkBuffer marks{};
vk_allocation marksMemory{};
bool marksFailed{};
u32 uploadSerial{};

struct view_state
{
    u32 serial{};
    u32 retiredFrame{}; // 0 -- жива
};
struct set_record
{
    u32 count{};
    VkImageView views[VK_MAX_TEXTURE_STAGES]{};
    u32 serials[VK_MAX_TEXTURE_STAGES]{};
    u32 checked{};
};
std::mutex lock;
std::unordered_map<VkImageView, view_state> views;
std::unordered_map<VkBuffer, u32> buffers; // удаление назначено в кадре
std::unordered_map<VkDescriptorSet, set_record> sets;
u32 viewSerial{}, deaths{ 1 };

std::unordered_map<u64, u64> ranges; // диапазон индексов -> наименьший и наибольший индекс

struct problem_record
{
    string512 text;
    u32 count{}, firstFrame{}, lastFrame{};
};
std::unordered_map<u64, problem_record> problems;

struct event_record
{
    pcstr what{};
    u32 frame{}, a{}, b{};
    char name[72]{};
};
constexpr u32 EVENTS = 1024;
event_record events[EVENTS];
u32 eventNext{};

u32 frame_now() { return Device.dwFrame & ((1u << (32 - DRAW_BITS)) - 1); }

u64 mix(u64 a, u64 b) { return (a ^ b) * 0x9E3779B97F4A7C15ull ^ (a >> 29); }

// Каждая находка попадает в журнал один раз на шейдер, дальше считается.
void problem(u32 kind, record& r, pcstr format, ...)
{
    r.wrong = true;
    string512 text;
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);

    const u32 frame = Device.dwFrame;
    std::scoped_lock guard(lock);
    problem_record& p = problems[mix(kind, u64(r.program))];
    if (!p.count)
    {
        xr_strcpy(p.text, text);
        p.firstFrame = frame;
        if (problems.size() <= 100)
            Msg("! GPU-отладчик: %s: %s (кадр %u, проход %u)", r.program, text, frame, u32(r.pass));
    }
    ++p.count;
    p.lastFrame = frame;
}

bool marks_ready()
{
    if (marks || marksFailed || !HW.device)
        return marks != VK_NULL_HANDLE;
    marksFailed = true;
    if (!HW.cmdWriteBufferMarker)
    {
        Msg("! GPU-отладчик: у драйвера нет VK_AMD_buffer_marker -- зависание найдётся только с точностью до прохода");
        return false;
    }
    VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size = (R__NUM_CONTEXTS + 1) * 8;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(HW.device, &info, nullptr, &marks) != VK_SUCCESS)
        return false;
    VkMemoryRequirements need;
    vkGetBufferMemoryRequirements(HW.device, marks, &need);
    if (!vk_memory_allocate(need, vk_memory_usage::host, marksMemory) || !marksMemory.mapped ||
        vkBindBufferMemory(HW.device, marks, marksMemory.memory, marksMemory.offset) != VK_SUCCESS)
    {
        vkDestroyBuffer(HW.device, marks, nullptr);
        marks = VK_NULL_HANDLE;
        return false;
    }
    std::memset(marksMemory.mapped, 0, size_t(info.size));
    marksFailed = false;
    Msg("* GPU-отладчик: включён, уровень %d", g_level);
    return true;
}

void mark_begin(VkCommandBuffer cmd, u32 slot, u32 value)
{
    if (marks_ready())
        HW.cmdWriteBufferMarker(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, marks, slot * 8, value);
}

void mark_end(VkCommandBuffer cmd, u32 slot, u32 value)
{
    if (marks_ready())
        HW.cmdWriteBufferMarker(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, marks, slot * 8 + 4, value);
}

// Запись о следующем вызове; nullptr -- кадр больше 8191 вызова.
record* next(u32 context)
{
    const u32 frame = frame_now();
    frame_log& log = logs[context][frame % FRAMES];
    if (log.frame != frame)
    {
        log.frame = frame;
        log.draws.clear();
    }
    if (log.draws.size() >= DRAWS)
        return nullptr;
    return &log.draws.emplace_back();
}

u32 mark_of(u32 context)
{
    const u32 frame = frame_now();
    return (frame << DRAW_BITS) | u32(logs[context][frame % FRAMES].draws.size());
}

void check_geometry(const vk_draw_desc& draw, record& r)
{
    vk_buffer vb, vb2, ib;
    if (!vk_buffer_info(draw.vertexBuffer, vb) || !vb.buffer)
        return problem(1, r, "буфер вершин %u не существует", u32(draw.vertexBuffer));
    if (!draw.stride)
        return problem(2, r, "шаг вершин 0");
    if (draw.count > 3000000)
        problem(3, r, "вызов на %u индексов", draw.count);
    if (draw.primitive == D3DPT_TRIANGLELIST && draw.count % 3)
        problem(4, r, "список треугольников, а индексов %u", draw.count);

    u64 lo = draw.first, hi = u64(draw.first) + draw.count - 1;
    if (draw.indexed)
    {
        if (!vk_buffer_info(draw.indexBuffer, ib) || !ib.buffer)
            return problem(5, r, "буфер индексов %u не существует", u32(draw.indexBuffer));
        if ((u64(draw.first) + draw.count) * 2 > ib.size)
            return problem(6, r, "индексы %u..%u за концом буфера (в нём %u)", draw.first, draw.first + draw.count, u32(ib.size / 2));
        if (!ib.memory.mapped)
            return;
        const u64 key = mix(mix(mix(u64(draw.indexBuffer), ib.writes), draw.first), draw.count);
        u64 range = 0;
        bool known = false;
        if (!ib.dynamic)
        {
            std::scoped_lock guard(lock);
            const auto it = ranges.find(key);
            if ((known = it != ranges.end()))
                range = it->second;
        }
        if (!known)
        {
            const u16* at = static_cast<const u16*>(ib.memory.mapped) + draw.first;
            u16 least = 0xFFFF, most = 0;
            for (u32 i = 0; i < draw.count; ++i)
            {
                least = std::min(least, at[i]);
                most = std::max(most, at[i]);
            }
            range = u64(least) << 32 | most;
            if (!ib.dynamic)
            {
                std::scoped_lock guard(lock);
                ranges.emplace(key, range);
            }
        }
        const s64 low = s64(draw.baseVertex) + s64(range >> 32), high = s64(draw.baseVertex) + s64(range & 0xFFFF);
        if (low < 0)
            return problem(7, r, "вершины с отрицательным номером: база %d, индекс %u", draw.baseVertex, u32(range >> 32));
        lo = u64(low);
        hi = u64(high);
    }
    if ((hi + 1) * draw.stride > vb.size)
        problem(8, r, "вершины %u..%u за концом буфера (в нём %u по %u байт)", u32(lo), u32(hi), u32(vb.size / draw.stride), draw.stride);
    if (draw.vertexBuffer2)
    {
        if (!vk_buffer_info(draw.vertexBuffer2, vb2) || !vb2.buffer)
            problem(9, r, "второй буфер вершин %u не существует", u32(draw.vertexBuffer2));
        else if (draw.stride2 && (hi + 1) * draw.stride2 > vb2.size)
            problem(10, r, "вторые вершины %u..%u за концом буфера (в нём %u)", u32(lo), u32(hi), u32(vb2.size / draw.stride2));
    }

    bool dying = false;
    {
        std::scoped_lock guard(lock);
        for (const VkBuffer b : { vb.buffer, ib.buffer, vb2.buffer })
            dying = dying || (b && buffers.count(b));
    }
    if (dying)
        problem(11, r, "буфер вершин или индексов уже назначен к удалению");
}

void check_set(VkDescriptorSet set, record& r)
{
    u32 bad = 0, age = 0;
    bool gone = false;
    {
        std::scoped_lock guard(lock);
        const auto it = sets.find(set);
        if (it == sets.end() || it->second.checked == deaths)
            return;
        set_record& s = it->second;
        bool clean = true;
        for (u32 i = 0; i < s.count; ++i)
        {
            if (!s.serials[i])
                continue;
            const auto v = views.find(s.views[i]);
            if (v == views.end() || v->second.serial != s.serials[i])
            {
                bad = i + 1;
                gone = true;
            }
            else if (v->second.retiredFrame)
            {
                clean = false;
                if (const u32 frames = Device.dwFrame - v->second.retiredFrame; frames >= 1 && !bad)
                {
                    bad = i + 1;
                    age = frames;
                }
            }
        }
        if (clean && !bad)
            s.checked = deaths;
    }
    if (!bad)
        return;
    vk_texture t;
    const GLuint id = bad <= r.textureCount ? r.textures[bad - 1] : 0;
    pcstr name = id && vk_texture_info(id, t) && t.name.c_str() ? t.name.c_str() : "?";
    if (gone)
        problem(20, r, "набор ссылается на УНИЧТОЖЕННУЮ картинку (место %u, сейчас там '%s')", bad - 1, name);
    else
        problem(21, r, "набор ссылается на картинку, удалённую %u кадров назад (место %u, '%s')", age, bad - 1, name);
}

pcstr constant_name(GLuint program, u32 offset, string256& out)
{
    vk_program info;
    if (vk_program_get(program, info))
        for (const vk_program_uniform& u : info.uniforms)
        {
            const int size = u.arrayStride ? u.arrayStride * std::max(u.arraySize, 1) : std::max(u.matrixCols, 1) * 16;
            if (u.offset >= 0 && int(offset) >= u.offset && int(offset) < u.offset + size)
            {
                xr_sprintf(out, "%s[%u]", u.name.c_str(), (offset - u.offset) / 16);
                return out;
            }
        }
    xr_sprintf(out, "смещение %u", offset);
    return out;
}

void check_constants(const draw_info& info, record& r)
{
    static thread_local VkBuffer lastBuffer{};
    static thread_local u32 lastOffset{ u32(-1) };
    if (!info.globalsData || (lastBuffer == info.globals && lastOffset == info.globalsOffset))
        return;
    lastBuffer = info.globals;
    lastOffset = info.globalsOffset;
    if (info.globalsOffset % std::max<u32>(u32(HW.gpuProperties.limits.minUniformBufferOffsetAlignment), 1))
        problem(30, r, "смещение констант %u не кратно требуемому", info.globalsOffset);
    // Копия движка, а не память видеочипа: чтение отображённой памяти медленное.
    const xr_vector<u8>& values = info.runtime->contexts[info.draw->context].values;
    const u32* at = reinterpret_cast<const u32*>(values.data());
    const u32 count = u32(values.size() / 4);
    for (u32 i = 0; i < count; ++i)
        if ((at[i] & 0x7F800000u) == 0x7F800000u && at[i] != 0xFFFFFFFFu)
        {
            string256 name;
            return problem(31, r, "в константах %s: %s", (at[i] & 0x7FFFFFu) ? "не число (NaN)" : "бесконечность",
                constant_name(r.programId, i * 4, name));
        }
}

void check_targets(const draw_info& info, record& r)
{
    const VkViewport& v = r.viewport;
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !(v.width > 0.f) || v.height == 0.f || !std::isfinite(v.height) ||
        !std::isfinite(v.minDepth) || !std::isfinite(v.maxDepth))
        problem(40, r, "область вывода %.1f %.1f %.1fx%.1f, глубина %.3f..%.3f", v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth);
    const VkRect2D& s = r.scissor;
    if (s.offset.x < 0 || s.offset.y < 0 || !s.extent.width || !s.extent.height ||
        u32(s.offset.x) + s.extent.width > info.width || u32(s.offset.y) + s.extent.height > info.height)
        problem(41, r, "отсечение %d %d %ux%u при цели %ux%u", s.offset.x, s.offset.y, s.extent.width, s.extent.height,
            info.width, info.height);
    for (u32 i = 0; i < r.textureCount; ++i)
        if (const GLuint id = r.textures[i]; id && (id == info.draw->color[0] || id == info.draw->color[1] || id == info.draw->color[2]))
            problem(42, r, "читает картинку, в которую рисует (место %u)", i);
}

// Раз в 8 кадров на первом уровне: каждая картинка -- это замок и копия описания.
void check_textures(const draw_info& info, record& r)
{
    if (g_level < 2 && Device.dwFrame % 8)
        return;
    for (u32 i = 0; i < r.textureCount; ++i)
    {
        vk_texture t;
        if (!r.textures[i])
            continue; // заглушка: вместо пустого места движок сам ставит серую
        if (!vk_texture_info(r.textures[i], t) || !t.image)
            problem(50, r, "картинки %u (место %u) больше нет", u32(r.textures[i]), i);
        else if (t.layout == VK_IMAGE_LAYOUT_UNDEFINED && t.kind == vk_texture_sampled)
            problem(51, r, "картинка '%s' (место %u) ещё не загружена", t.name.c_str() ? t.name.c_str() : "?", i);
        else if (t.layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && info.draw->context == CHW::IMM_CTX_ID)
            problem(52, r, "картинка '%s' (место %u) не переведена в чтение", t.name.c_str() ? t.name.c_str() : "?", i);
    }
}

// --- Отчёт ---

struct writer
{
    FILE* file{};
    void line(bool toLog, pcstr format, ...)
    {
        string1024 text;
        va_list args;
        va_start(args, format);
        vsnprintf(text, sizeof text, format, args);
        va_end(args);
        if (file)
            fprintf(file, "%s\n", text);
        if (toLog)
            Msg("! GPU-отладчик: %s", text);
    }
};

void describe(writer& w, bool toLog, u32 n, const record& r, pcstr note, bool full)
{
    w.line(toLog, "  #%u проход %u: %s%s, %s %u с %u, база %d%s%s", n, u32(r.pass), r.program ? r.program : "?",
        r.blend ? " (смешивание)" : "", r.indexed ? "индексов" : "вершин", r.count, r.first, r.base,
        r.wrong ? " <<< ЕСТЬ ЗАМЕЧАНИЯ" : "", note);
    if (!full)
        return;
    vk_buffer vb, vb2, ib;
    vk_buffer_info(r.vb, vb);
    vk_buffer_info(r.vb2, vb2);
    vk_buffer_info(r.ib, ib);
    w.line(false, "      буферы: вершины %u байт шаг %u%s, вторые %u шаг %u, индексы %u байт%s", u32(vb.size), r.stride,
        vb.dynamic ? " (меняется)" : "", u32(vb2.size), r.stride2, u32(ib.size), ib.dynamic ? " (меняется)" : "");
    w.line(false, "      состояние: примитив %u, отсечение граней %u, глубина %u/%u, трафарет %u, конвейер %p", u32(r.primitive),
        u32(r.cull), u32(r.z), u32(r.zFunc), u32(r.stencil), (void*)r.pipeline);
    w.line(false, "      вывод: %.0f %.0f %.0fx%.0f глубина %.3f..%.3f, отсечение %d %d %ux%u, цель %ux%u", r.viewport.x, r.viewport.y,
        r.viewport.width, r.viewport.height, r.viewport.minDepth, r.viewport.maxDepth, r.scissor.offset.x, r.scissor.offset.y,
        r.scissor.extent.width, r.scissor.extent.height, u32(r.width), u32(r.height));
    for (u32 i = 0; i < r.textureCount; ++i)
    {
        vk_texture t;
        if (r.textures[i] && vk_texture_info(r.textures[i], t))
            w.line(false, "      картинка %u: %s, %ux%u, уровней %u с %u, формат %d, раскладка %d, память %llu+%llu", i,
                t.name.c_str() ? t.name.c_str() : "?", t.width, t.height, t.levels, t.residentBaseMip, int(t.format), int(t.layout),
                (unsigned long long)t.memory.offset, (unsigned long long)t.memory.size);
        else
            w.line(false, "      картинка %u: %s", i, r.textures[i] ? "УЖЕ УДАЛЕНА" : "пусто (заглушка)");
    }
    vk_program info;
    if (!r.globals || !vk_program_get(r.programId, info))
        return;
    const float* values = static_cast<const float*>(r.globals);
    for (const vk_program_uniform& u : info.uniforms)
    {
        if (u.offset < 0 || u32(u.offset) + 16 > r.globalsSize)
            continue;
        const u32 rows = std::min<u32>(u.arraySize > 1 ? std::min(u.arraySize, 4) : std::max(u.matrixCols, 1), (r.globalsSize - u.offset) / 16);
        string1024 text;
        int at = xr_sprintf(text, "      %s%s:", u.name.c_str(), u.arraySize > 4 ? " (первые 4)" : "");
        for (u32 row = 0; row < rows && at < 900; ++row)
        {
            const float* f = values + u.offset / 4 + row * 4;
            at += snprintf(text + at, sizeof text - at, " [%.4g %.4g %.4g %.4g]", f[0], f[1], f[2], f[3]);
        }
        w.line(false, "%s", text);
    }
}

void device_fault(writer& w)
{
    if (!HW.hasDeviceFault)
        return;
    const auto get = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(vkGetDeviceProcAddr(HW.device, "vkGetDeviceFaultInfoEXT"));
    VkDeviceFaultCountsEXT counts{ VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT };
    if (!get || get(HW.device, &counts, nullptr) < 0)
        return;
    xr_vector<VkDeviceFaultAddressInfoEXT> addresses(counts.addressInfoCount);
    xr_vector<VkDeviceFaultVendorInfoEXT> vendors(counts.vendorInfoCount);
    xr_vector<u8> binary(size_t(counts.vendorBinarySize));
    VkDeviceFaultInfoEXT info{ VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT };
    info.pAddressInfos = addresses.data();
    info.pVendorInfos = vendors.data();
    info.pVendorBinaryData = binary.data();
    if (get(HW.device, &counts, &info) < 0)
        return;
    w.line(true, "драйвер: %s", info.description);
    for (u32 i = 0; i < counts.addressInfoCount; ++i)
        w.line(true, "  адрес 0x%llx, вид %d, точность %llu", (unsigned long long)addresses[i].reportedAddress,
            int(addresses[i].addressType), (unsigned long long)addresses[i].addressPrecision);
    for (u32 i = 0; i < counts.vendorInfoCount; ++i)
        w.line(true, "  %s: код %llx, данные %llx", vendors[i].description, (unsigned long long)vendors[i].vendorFaultCode,
            (unsigned long long)vendors[i].vendorFaultData);
}
} // namespace

u32 draw_begin(VkCommandBuffer cmd, const draw_info& info)
{
    if (!g_level)
        return 1;
    const vk_draw_desc& draw = *info.draw;
    record* at = next(draw.context);
    if (!at)
        return 1;
    record& r = *at;
    r.program = info.runtime->name.c_str() ? info.runtime->name.c_str() : "?";
    r.programId = draw.program;
    r.pipeline = info.pipeline;
    r.vb = draw.vertexBuffer;
    r.vb2 = draw.vertexBuffer2;
    r.ib = draw.indexed ? draw.indexBuffer : 0;
    r.stride = draw.stride;
    r.stride2 = draw.stride2;
    r.count = draw.count;
    r.first = draw.first;
    r.base = draw.baseVertex;
    r.indexed = draw.indexed;
    r.color = draw.color[0];
    r.depth = draw.depth;
    r.globals = info.globalsData;
    r.globalsSize = info.globalsData ? info.runtime->globalsSize : 0;
    r.viewport = *info.viewport;
    r.scissor = *info.scissor;
    r.width = u16(info.width);
    r.height = u16(info.height);
    r.pass = u16(info.pass);
    r.primitive = u8(draw.primitive);
    r.cull = u8(draw.cullMode);
    r.z = draw.zEnable ? 1 : 0;
    r.zFunc = u8(draw.zFunc);
    r.stencil = draw.stencilEnable ? 1 : 0;
    r.blend = info.blend;
    for (const vk_program_runtime::sampler_slot& slot : info.runtime->samplers)
    {
        if (r.textureCount >= TEXTURES)
            break;
        const CTexture* t = slot.stage < VK_MAX_TEXTURE_STAGES ? draw.textures[slot.stage] : nullptr;
        r.textures[r.textureCount++] = t ? t->surface_get() : 0;
    }

    check_geometry(draw, r);
    check_set(info.set, r);
    check_constants(info, r);
    check_targets(info, r);
    check_textures(info, r);

    const u32 mark = mark_of(draw.context);
    if (g_level > 1)
        mark_begin(cmd, draw.context, mark);
    if (g_test > 0 && draw.context == CHW::IMM_CTX_ID && int(mark & DRAWS) == g_test)
    {
        g_test = 0;
        Msg("! GPU-отладчик: проверка -- вызов #%u (%s) сделан бесконечным, видеочип сейчас встанет", mark & DRAWS, r.program);
        return 0x40000000;
    }
    return 1;
}

void draw_end(VkCommandBuffer cmd, u32 context)
{
    if (!g_level)
        return;
    const u32 mark = mark_of(context);
    if (g_level > 1 || (mark & 15) == 0)
        mark_end(cmd, context, mark);
}

void command(VkCommandBuffer cmd, u32 context, pcstr what, GLuint texture)
{
    if (!g_level)
        return;
    record* r = next(context);
    if (!r)
        return;
    r->program = what;
    r->textures[0] = texture;
    r->textureCount = texture ? 1 : 0;
    const u32 mark = mark_of(context);
    if (g_level > 1)
        mark_begin(cmd, context, mark);
    mark_end(cmd, context, mark - 1); // всё, что до команды
}

void upload_begin(VkCommandBuffer cmd)
{
    if (g_level)
        mark_begin(cmd, UPLOADS, ++uploadSerial);
}

void upload_end(VkCommandBuffer cmd)
{
    if (g_level)
        mark_end(cmd, UPLOADS, uploadSerial);
}

void view_born(VkImageView view)
{
    if (!view)
        return;
    std::scoped_lock guard(lock);
    views[view] = { ++viewSerial, 0 };
}

void retired(VkImageView view, VkBuffer buffer)
{
    std::scoped_lock guard(lock);
    if (view)
        if (const auto it = views.find(view); it != views.end())
            it->second.retiredFrame = std::max(Device.dwFrame, 1u);
    if (buffer)
        buffers[buffer] = Device.dwFrame;
    ++deaths;
}

void destroyed(VkImageView view, VkBuffer buffer)
{
    std::scoped_lock guard(lock);
    if (view)
        views.erase(view);
    if (buffer)
        buffers.erase(buffer);
    ++deaths;
}

void set_written(VkDescriptorSet set, const VkDescriptorImageInfo* images, u32 count)
{
    std::scoped_lock guard(lock);
    set_record& s = sets[set];
    s = {};
    s.count = std::min(count, VK_MAX_TEXTURE_STAGES);
    for (u32 i = 0; i < s.count; ++i)
    {
        s.views[i] = images[i].imageView;
        const auto it = views.find(images[i].imageView);
        s.serials[i] = it != views.end() ? it->second.serial : 0; // 0 -- картинка самого бэкенда, за ней не следим
    }
}

void event(pcstr what, GLuint texture, u32 a, u32 b)
{
    if (!g_level)
        return;
    vk_texture t;
    pcstr name = texture && vk_texture_info(texture, t) && t.name.c_str() ? t.name.c_str() : "";
    std::scoped_lock guard(lock);
    event_record& e = events[eventNext++ % EVENTS];
    e.what = what;
    e.frame = Device.dwFrame;
    e.a = a;
    e.b = b;
    if (name[0])
        strncpy_s(e.name, name, sizeof(e.name) - 1);
    else
        xr_sprintf(e.name, "картинка %u", u32(texture));
}

void report(pcstr why, int result)
{
    if (!g_level)
        return;
    static std::mutex once;
    std::scoped_lock one(once);

    writer w;
    string_path path, name;
    const time_t now = time(nullptr);
    strftime(name, sizeof name, "gpu_hang_%m%d_%H%M%S.txt", localtime(&now));
    FS.update_path(path, "$logs$", name);
#if !defined(XR_PLATFORM_WINDOWS)
    convert_path_separators(path);
#endif
    w.file = fopen(path, "wb");

    w.line(true, "===== %s (%d) =====", why, result);
    w.line(false, "видеочип %s, драйвер %x, кадр %u, %ux%u, камера %.1f %.1f %.1f", HW.gpuProperties.deviceName,
        HW.gpuProperties.driverVersion, Device.dwFrame, Device.dwWidth, Device.dwHeight, Device.vCameraPosition.x,
        Device.vCameraPosition.y, Device.vCameraPosition.z);
    device_fault(w);

    const volatile u32* seen = marks ? static_cast<const volatile u32*>(marksMemory.mapped) : nullptr;
    if (seen)
        w.line(true, "загрузка текстур: пачка %u начата, %u закончена, записано %u%s", seen[UPLOADS * 2], seen[UPLOADS * 2 + 1],
            uploadSerial, seen[UPLOADS * 2] != seen[UPLOADS * 2 + 1] ? " <<< ВИДЕОЧИП ВСТАЛ В ЗАГРУЗКЕ" : "");
    for (u32 context = 0; context < R__NUM_CONTEXTS; ++context)
    {
        if (!seen)
            break;
        const u32 begun = seen[context * 2], ended = seen[context * 2 + 1];
        if (!begun && !ended)
            continue;
        if (g_level < 2)
        {
            // Известно только, что закончено: виновник среди ближайших следующих, за концом кадра -- в начале нового.
            constexpr u32 AHEAD = 64;
            const u32 at = ended >> DRAW_BITS, done = ended & DRAWS;
            w.line(true, "поток %u%s: закончен вызов %u кадра %u", context, context == CHW::IMM_CTX_ID ? " (основной)" : "", done, at);
            u32 left = AHEAD;
            for (u32 frame = at; frame < at + 2 && left; ++frame)
            {
                const frame_log& log = logs[context][frame % FRAMES];
                if (log.frame != frame)
                    break;
                const u32 total = u32(log.draws.size()), first = frame == at ? done + 1 : 1, last = std::min(total, first + left - 1);
                if (first > total)
                    continue;
                left -= last - first + 1;
                w.line(true, "  под подозрением вызовы %u..%u кадра %u (всего в нём %u):", first, last, frame, total);
                for (u32 i = first; i <= last; ++i)
                    describe(w, i - first < 20, i, log.draws[i - 1], i == first ? " <- первый незаконченный" : "", true);
            }
            for (u32 frame = at; frame < at + 2; ++frame)
            {
                const frame_log& log = logs[context][frame % FRAMES];
                if (log.frame != frame)
                    break;
                w.line(false, "  весь кадр %u:", frame);
                for (u32 i = 1; i <= u32(log.draws.size()); ++i)
                    describe(w, false, i, log.draws[i - 1], frame == at && i == done ? " <- закончен последним" : "", false);
            }
            continue;
        }
        const u32 frame = begun >> DRAW_BITS, n = begun & DRAWS;
        const frame_log& log = logs[context][frame % FRAMES];
        if (log.frame != frame || n > log.draws.size())
        {
            w.line(true, "поток %u: дошёл до вызова %u кадра %u, записи о нём уже нет", context, n, frame);
            continue;
        }
        const u32 total = u32(log.draws.size());
        // Метка начала обгоняет работу, метка конца отстаёт: виновник между ними. Чип рисует плитками и проходит вызовы
        // прохода заново на каждой, поэтому начало бывает и раньше конца.
        u32 from = (ended >> DRAW_BITS) == frame && (ended & DRAWS) <= n ? (ended & DRAWS) + 1 : n > 16 ? n - 15 : 1;
        from = std::min(from, n);
        w.line(true, "поток %u%s: кадр %u, начат вызов %u из %u, закончен %u (кадр %u)", context,
            context == CHW::IMM_CTX_ID ? " (основной)" : "", frame, n, total, ended & DRAWS, ended >> DRAW_BITS);
        w.line(true, "  под подозрением вызовы %u..%u:", from, n);
        for (u32 i = from; i <= n; ++i)
            describe(w, n - i < 8, i, log.draws[i - 1], i == n ? " <- последний начатый" : "", true);
        w.line(false, "  весь кадр %u:", frame);
        for (u32 i = 1; i <= total; ++i)
            describe(w, false, i, log.draws[i - 1], i == n ? " <- чип здесь" : "", false);
    }

    {
        std::scoped_lock guard(lock);
        w.line(true, "замечаний к тому, что отдавал движок: %u", u32(problems.size()));
        for (const auto& [key, p] : problems)
            w.line(false, "  %u раз, кадры %u..%u: %s", p.count, p.firstFrame, p.lastFrame, p.text);
        w.line(false, "последние события с картинками:");
        for (u32 i = eventNext > 300 ? eventNext - 300 : 0; i < eventNext; ++i)
        {
            const event_record& e = events[i % EVENTS];
            w.line(false, "  кадр %u: %s %s (%u, %u)", e.frame, e.what, e.name, e.a, e.b);
        }
    }
    if (w.file)
    {
        fclose(w.file);
        Msg("! GPU-отладчик: подробности в %s", path);
    }
}

void shutdown()
{
    if (marks)
    {
        vkDestroyBuffer(HW.device, marks, nullptr);
        vk_memory_free(marksMemory);
    }
    marks = VK_NULL_HANDLE;
    marksFailed = false;
    std::scoped_lock guard(lock);
    views.clear();
    buffers.clear();
    sets.clear();
    ranges.clear();
}
} // namespace xray::render::RENDER_NAMESPACE::gpudbg
#endif
