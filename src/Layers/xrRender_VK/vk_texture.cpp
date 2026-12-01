#include "stdafx.h"
#include "vk_texture.hpp"
#include "xrCore/LocatorAPI.h"
#include <cstdlib>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace
{
struct VkTex
{
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    uint32_t width = 1;
    uint32_t height = 1;
};

struct VkSeq
{
    std::vector<VkTex> frames;
    uint32_t msPerFrame = 66;
    bool cycled = false; // true: кадры идут туда и обратно
};

std::unordered_map<std::string, VkTex> g_textures;
std::unordered_map<std::string, VkSeq> g_sequences;
VkTex g_white;
VkTex g_clear; // прозрачная заглушка для видео
bool g_whiteReady = false;

uint32_t find_memory_type(VkPhysicalDevice gpu, uint32_t typeBits, VkMemoryPropertyFlags wanted)
{
    VkPhysicalDeviceMemoryProperties mem{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
    for (uint32_t i = 0; i < mem.memoryTypeCount; ++i)
    {
        if ((typeBits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & wanted) == wanted)
            return i;
    }
    return UINT32_MAX;
}

void destroy_tex(VkDeviceContext& ctx, VkTex& t)
{
    if (t.view != VK_NULL_HANDLE) vkDestroyImageView(ctx.device, t.view, nullptr);
    if (t.image != VK_NULL_HANDLE) vkDestroyImage(ctx.device, t.image, nullptr);
    if (t.memory != VK_NULL_HANDLE) vkFreeMemory(ctx.device, t.memory, nullptr);
    t = VkTex{};
}

// Кладёт готовые пиксели в видеопамять и создаёт набор дескрипторов для шейдера.
bool upload(VkDeviceContext& ctx, VkTex& out, VkFormat format, uint32_t width, uint32_t height,
            const void* pixels, VkDeviceSize size, bool alphaMask = false)
{
    VkTex tex;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory stagingMem = VK_NULL_HANDLE;

    auto fail = [&](const char* what) -> bool {
        Msg("[xRender-VK] texture upload failed: %s", what);
        if (staging != VK_NULL_HANDLE) vkDestroyBuffer(ctx.device, staging, nullptr);
        if (stagingMem != VK_NULL_HANDLE) vkFreeMemory(ctx.device, stagingMem, nullptr);
        destroy_tex(ctx, tex);
        return false;
    };

    // 1. Временный буфер в памяти, видимой процессору, туда копируем пиксели.
    VkBufferCreateInfo bufInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufInfo.size = size;
    bufInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(ctx.device, &bufInfo, nullptr, &staging) != VK_SUCCESS) return fail("staging buffer");

    VkMemoryRequirements bufReq{};
    vkGetBufferMemoryRequirements(ctx.device, staging, &bufReq);
    uint32_t bufType = find_memory_type(ctx.gpu, bufReq.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (bufType == UINT32_MAX) return fail("staging memory type");

    VkMemoryAllocateInfo bufAlloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    bufAlloc.allocationSize = bufReq.size;
    bufAlloc.memoryTypeIndex = bufType;
    if (vkAllocateMemory(ctx.device, &bufAlloc, nullptr, &stagingMem) != VK_SUCCESS) return fail("staging alloc");
    if (vkBindBufferMemory(ctx.device, staging, stagingMem, 0) != VK_SUCCESS) return fail("staging bind");

    void* mapped = nullptr;
    if (vkMapMemory(ctx.device, stagingMem, 0, size, 0, &mapped) != VK_SUCCESS) return fail("staging map");
    std::memcpy(mapped, pixels, static_cast<size_t>(size));
    vkUnmapMemory(ctx.device, stagingMem);

    // 2. Сама текстура (изображение в быстрой памяти видеокарты).
    VkImageCreateInfo imgInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imgInfo.imageType = VK_IMAGE_TYPE_2D;
    imgInfo.format = format;
    imgInfo.extent = {width, height, 1};
    imgInfo.mipLevels = 1;
    imgInfo.arrayLayers = 1;
    imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imgInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imgInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx.device, &imgInfo, nullptr, &tex.image) != VK_SUCCESS) return fail("image");

    VkMemoryRequirements imgReq{};
    vkGetImageMemoryRequirements(ctx.device, tex.image, &imgReq);
    uint32_t imgType = find_memory_type(ctx.gpu, imgReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (imgType == UINT32_MAX) imgType = find_memory_type(ctx.gpu, imgReq.memoryTypeBits, 0);
    if (imgType == UINT32_MAX) return fail("image memory type");

    VkMemoryAllocateInfo imgAlloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    imgAlloc.allocationSize = imgReq.size;
    imgAlloc.memoryTypeIndex = imgType;
    if (vkAllocateMemory(ctx.device, &imgAlloc, nullptr, &tex.memory) != VK_SUCCESS) return fail("image alloc");
    if (vkBindImageMemory(ctx.device, tex.image, tex.memory, 0) != VK_SUCCESS) return fail("image bind");

    // 3. Одноразовая команда: скопировать из буфера в изображение и перевести его в режим "для чтения шейдером".
    VkCommandBufferAllocateInfo cmdAlloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cmdAlloc.commandPool = ctx.commandPool;
    cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdAlloc.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(ctx.device, &cmdAlloc, &cmd) != VK_SUCCESS) return fail("command buffer");

    VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &beginInfo);

    VkImageMemoryBarrier toDst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    toDst.srcAccessMask = 0;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = tex.image;
    toDst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &toDst);

    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(cmd, staging, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier toRead = toDst;
    toRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &toRead);
    vkEndCommandBuffer(cmd);

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    VkResult submitRes = vkQueueSubmit(ctx.graphicsQueue, 1, &submit, VK_NULL_HANDLE);
    if (submitRes == VK_SUCCESS)
        vkQueueWaitIdle(ctx.graphicsQueue); // просто и надёжно: ждём конца копирования
    vkFreeCommandBuffers(ctx.device, ctx.commandPool, 1, &cmd);

    vkDestroyBuffer(ctx.device, staging, nullptr);
    vkFreeMemory(ctx.device, stagingMem, nullptr);
    staging = VK_NULL_HANDLE;
    stagingMem = VK_NULL_HANDLE;
    if (submitRes != VK_SUCCESS) return fail("queue submit");

    // 4. Вид на изображение (через него его читает шейдер).
    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image = tex.image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    if (alphaMask)
    {
        // 8 бит (шрифты): цвет белый, прозрачность берём из текстуры. Цвет текста даёт вершина.
        viewInfo.components = {VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_ONE,
                               VK_COMPONENT_SWIZZLE_R};
    }
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(ctx.device, &viewInfo, nullptr, &tex.view) != VK_SUCCESS) return fail("image view");

    // 5. Набор дескрипторов: "в слоте 0 лежит эта текстура + общий сэмплер".
    VkDescriptorSetAllocateInfo setAlloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    setAlloc.descriptorPool = ctx.uiDescPool;
    setAlloc.descriptorSetCount = 1;
    setAlloc.pSetLayouts = &ctx.uiSetLayout;
    if (vkAllocateDescriptorSets(ctx.device, &setAlloc, &tex.set) != VK_SUCCESS) return fail("descriptor set");

    VkDescriptorImageInfo imageDesc{};
    imageDesc.sampler = ctx.uiSampler;
    imageDesc.imageView = tex.view;
    imageDesc.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = tex.set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &imageDesc;
    vkUpdateDescriptorSets(ctx.device, 1, &write, 0, nullptr);

    tex.width = width;
    tex.height = height;
    out = tex;
    return true;
}

// Читает .dds через файловую систему движка (архивы тоже) и загружает в видеопамять.
bool load_dds(VkDeviceContext& ctx, const char* name, VkTex& out)
{
    string_path fn;
    bool found = FS.exist(fn, "$game_textures$", name, ".dds");
    if (!found)
    {
        // Анимированные текстуры (.seq, например курсор): пока берём первый кадр name_01.dds.
        const std::string firstFrame = std::string(name) + "_01";
        found = FS.exist(fn, "$game_textures$", firstFrame.c_str(), ".dds");
    }
    if (!found)
    {
        Msg("[xRender-VK] texture '%s': no .dds (video / other), using placeholder", name);
        return false;
    }

    IReader* file = FS.r_open(fn);
    if (!file)
    {
        Msg("[xRender-VK] texture '%s': cannot open, using white", name);
        return false;
    }

    const u8* data = static_cast<const u8*>(file->begin());
    const size_t length = file->length();
    bool ok = false;

    if (length < 128 || std::memcmp(data, "DDS ", 4) != 0)
    {
        Msg("[xRender-VK] texture '%s': not a DDS file, using white", name);
    }
    else
    {
        u32 h[32];
        std::memcpy(h, data, sizeof(h));
        const u32 height = h[3];
        const u32 width = h[4];
        const u32 pfFlags = h[20];
        const u32 fourcc = h[21];
        const u32 bits = h[22];
        const u32 rMask = h[23], gMask = h[24], bMask = h[25], aMask = h[26];
        const u8* pixels = data + 128;
        const size_t avail = length - 128;

        if (pfFlags & 0x4) // сжатый формат (четыре буквы)
        {
            VkFormat fmt = VK_FORMAT_UNDEFINED;
            u32 blockBytes = 0;
            if (fourcc == 0x31545844) { fmt = VK_FORMAT_BC1_RGBA_UNORM_BLOCK; blockBytes = 8; }       // DXT1
            else if (fourcc == 0x33545844) { fmt = VK_FORMAT_BC2_UNORM_BLOCK; blockBytes = 16; }      // DXT3
            else if (fourcc == 0x35545844) { fmt = VK_FORMAT_BC3_UNORM_BLOCK; blockBytes = 16; }      // DXT5

            if (fmt == VK_FORMAT_UNDEFINED)
            {
                Msg("[xRender-VK] texture '%s': unsupported fourcc %08x, using white", name, fourcc);
            }
            else if (!ctx.textureCompressionBC)
            {
                // Здесь потом появится перекодировка для Mali (CPU / etcpak).
                Msg("[xRender-VK] texture '%s': GPU has no BC support, using white", name);
            }
            else
            {
                const size_t need = size_t((width + 3) / 4) * size_t((height + 3) / 4) * blockBytes;
                if (need > avail)
                    Msg("[xRender-VK] texture '%s': file is truncated, using white", name);
                else
                    ok = upload(ctx, out, fmt, width, height, pixels, need);
            }
        }
        else if (bits == 32 && rMask == 0x00ff0000 && gMask == 0x0000ff00 && bMask == 0x000000ff)
        {
            // Несжатая BGRA (в памяти байты B, G, R, A), совпадает с VK_FORMAT_B8G8R8A8_UNORM.
            const size_t need = size_t(width) * size_t(height) * 4;
            if (need > avail)
            {
                Msg("[xRender-VK] texture '%s': file is truncated, using white", name);
            }
            else if (aMask == 0xff000000)
            {
                ok = upload(ctx, out, VK_FORMAT_B8G8R8A8_UNORM, width, height, pixels, need);
            }
            else
            {
                // Альфа-канала в файле нет: делаем непрозрачной.
                std::vector<u8> tmp(pixels, pixels + need);
                for (size_t i = 3; i < need; i += 4)
                    tmp[i] = 255;
                ok = upload(ctx, out, VK_FORMAT_B8G8R8A8_UNORM, width, height, tmp.data(), need);
            }
        }
        else if (bits == 8)
        {
            // 8 бит на пиксель (шрифты): маска прозрачности.
            const size_t need = size_t(width) * size_t(height);
            if (need > avail)
                Msg("[xRender-VK] texture '%s': file is truncated, using white", name);
            else
                ok = upload(ctx, out, VK_FORMAT_R8_UNORM, width, height, pixels, need, true);
        }
        else
        {
            Msg("[xRender-VK] texture '%s': unsupported pixel format (%u bit), using white", name, bits);
        }

        if (ok)
            Msg("[xRender-VK] texture '%s': %ux%u loaded", name, width, height);
    }

    FS.r_close(file);
    return ok;
}

bool iequals(const std::string& a, const char* b)
{
    const size_t n = std::strlen(b);
    if (a.size() != n)
        return false;
    for (size_t k = 0; k < n; ++k)
    {
        if (std::tolower(static_cast<unsigned char>(a[k])) != std::tolower(static_cast<unsigned char>(b[k])))
            return false;
    }
    return true;
}

std::string trim_copy(const char* s)
{
    std::string r(s);
    const char* ws = " \t\r\n";
    const size_t b = r.find_first_not_of(ws);
    if (b == std::string::npos)
        return std::string();
    const size_t e = r.find_last_not_of(ws);
    return r.substr(b, e - b + 1);
}

// Файл .seq: необязательная строка "cycled", строка с числом кадров в секунду,
// дальше по одному имени текстуры в строке (так читают его и оригинальные рендереры).
bool load_sequence(VkDeviceContext& ctx, const char* name, VkSeq& seq)
{
    string_path fn;
    if (!FS.exist(fn, "$game_textures$", name, ".seq"))
        return false;

    IReader* file = FS.r_open(fn);
    if (!file)
        return false;

    std::vector<std::string> lines;
    while (!file->eof())
    {
        char buffer[256];
        file->r_string(buffer, sizeof(buffer));
        std::string s = trim_copy(buffer);
        if (!s.empty())
            lines.push_back(s);
    }
    FS.r_close(file);

    Msg("[xRender-VK] sequence '%s': %u lines in .seq", name, static_cast<u32>(lines.size()));
    for (size_t k = 0; k < lines.size() && k < 12; ++k)
        Msg("[xRender-VK]   seq line: '%s'", lines[k].c_str());

    size_t i = 0;
    if (i < lines.size() && iequals(lines[i], "cycled"))
    {
        seq.cycled = true;
        ++i;
    }
    uint32_t fps = 15;
    if (i < lines.size() && lines[i].find_first_not_of("0123456789") == std::string::npos)
    {
        fps = static_cast<uint32_t>(std::atoi(lines[i].c_str()));
        ++i;
    }
    if (fps == 0)
        fps = 15;
    seq.msPerFrame = 1000 / fps;
    if (seq.msPerFrame == 0)
        seq.msPerFrame = 1;

    for (; i < lines.size(); ++i)
    {
        VkTex tex;
        if (load_dds(ctx, lines[i].c_str(), tex))
            seq.frames.push_back(tex);
    }

    if (seq.frames.empty())
        return false;

    Msg("[xRender-VK] sequence '%s': %u frames, %u ms per frame, cycled=%d", name,
        static_cast<u32>(seq.frames.size()), seq.msPerFrame, seq.cycled ? 1 : 0);
    return true;
}

VkDescriptorSet sequence_frame(const VkSeq& seq, uint32_t* outWidth, uint32_t* outHeight)
{
    const uint32_t n = static_cast<uint32_t>(seq.frames.size());
    const uint32_t frame = SDL_GetTicks() / seq.msPerFrame;
    uint32_t id;
    if (seq.cycled)
    {
        id = frame % (n * 2);
        if (id >= n)
            id = (n - 1) - (id % n);
    }
    else
    {
        id = frame % n;
    }
    const VkTex& f = seq.frames[id];
    if (outWidth) *outWidth = f.width;
    if (outHeight) *outHeight = f.height;
    return f.set;
}

// true, если name - анимированная текстура (.seq). Тогда outSet - кадр на текущий момент.
bool sequence_lookup(VkDeviceContext& ctx, const char* name, const std::string& key,
                     uint32_t* outWidth, uint32_t* outHeight, VkDescriptorSet& outSet)
{
    auto it = g_sequences.find(key);
    if (it == g_sequences.end())
    {
        string_path probe;
        if (FS.exist(probe, "$game_textures$", name, ".dds"))
            return false; // обычная текстура
        VkSeq seq;
        if (!load_sequence(ctx, name, seq))
            return false;
        it = g_sequences.emplace(key, std::move(seq)).first;
    }
    outSet = sequence_frame(it->second, outWidth, outHeight);
    return true;
}

bool ensure_white(VkDeviceContext& ctx)
{
    if (g_whiteReady)
        return true;
    const uint32_t pixel = 0xffffffffu;
    if (!upload(ctx, g_white, VK_FORMAT_B8G8R8A8_UNORM, 1, 1, &pixel, sizeof(pixel)))
        return false;
    const uint32_t clearPixel = 0x00000000u;
    if (!upload(ctx, g_clear, VK_FORMAT_B8G8R8A8_UNORM, 1, 1, &clearPixel, sizeof(clearPixel)))
        return false;
    g_whiteReady = true;
    return true;
}
} // namespace

VkDescriptorSet vk_texture_get(VkDeviceContext& ctx, const char* name, uint32_t* outWidth, uint32_t* outHeight)
{
    if (outWidth) *outWidth = 1;
    if (outHeight) *outHeight = 1;

    if (!ctx.initialized || ctx.uiDescPool == VK_NULL_HANDLE)
        return VK_NULL_HANDLE;
    if (!ensure_white(ctx))
        return VK_NULL_HANDLE;
    if (!name || !name[0])
        return g_white.set;

    std::string key(name);
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    auto it = g_textures.find(key);
    if (it == g_textures.end())
    {
        VkDescriptorSet seqSet = VK_NULL_HANDLE;
        if (sequence_lookup(ctx, name, key, outWidth, outHeight, seqSet))
            return seqSet;

        VkTex tex;
        if (!load_dds(ctx, name, tex))
        {
            // Видео (.ogm) пока не показываем: прозрачная текстура. Остальное - белая.
            string_path videoFn;
            const bool isVideo = FS.exist(videoFn, "$game_textures$", name, ".ogm");
            tex.set = isVideo ? g_clear.set : g_white.set; // не владеет ничем, при очистке пропускается
        }
        it = g_textures.emplace(key, tex).first;
    }

    if (outWidth) *outWidth = it->second.width;
    if (outHeight) *outHeight = it->second.height;
    return it->second.set;
}

void vk_texture_shutdown(VkDeviceContext& ctx)
{
    for (auto& entry : g_textures)
        destroy_tex(ctx, entry.second);
    g_textures.clear();
    for (auto& entry : g_sequences)
        for (auto& frame : entry.second.frames)
            destroy_tex(ctx, frame);
    g_sequences.clear();
    destroy_tex(ctx, g_white);
    destroy_tex(ctx, g_clear);
    g_whiteReady = false;
}
