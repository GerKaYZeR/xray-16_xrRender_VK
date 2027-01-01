#include "stdafx.h"

#include <unordered_set>

#include "vkTextureUtils.h"
#include "vkTexturePrep.h"
#include "vkBcAstc.h"
#include "Ktx2.h"
#if defined(XR_PLATFORM_ANDROID)
#include <sys/system_properties.h>
#endif
#include "xrEngine/PerfReport.h"

#include <gli/gli.hpp>
#include "vkAstcRepack.h"

// DDS с флагом «есть мип-уровни» и нулевым счётчиком (мод «Фриплей»: wpn_rpg-7, wpn_grenade, wpn_mp5) загрузчик gli
// принимает за 0 уровней и зацикливается в storage_linear (загрузка «Кэширование объектов» стоит вечно).
// Считаем такой файл одноуровневым.
static gli::texture vk_load_dds_safe(const char* data, size_t size)
{
    if (size >= 128 && memcmp(data, "DDS ", 4) == 0)
    {
        u32 flags = 0, mips = 0;
        memcpy(&flags, data + 8, 4);
        memcpy(&mips, data + 28, 4);
        if ((flags & 0x20000u) && (mips == 0 || mips > 32))
        {
            std::vector<char> copy(data, data + size);
            const u32 one = 1;
            memcpy(copy.data() + 28, &one, 4);
            Msg("! DDS: неверный счётчик мип-уровней (%u), считаю один уровень", mips);
            return gli::load(copy.data(), copy.size());
        }
    }
#if defined(XR_ARCHITECTURE_ARM)
    // gli читает заголовок как структуру, а файл в архиве лежит по любому адресу: на 32 битах парное чтение (ldrd) с
    // невыровненного адреса -- SIGBUS.
    if (uintptr_t(data) & 7)
    {
        std::vector<char> copy(data, data + size);
        return gli::load(copy.data(), copy.size());
    }
#endif
    return gli::load(data, size);
}

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace xray::render::RENDER_NAMESPACE
{
void fix_texture_name(pstr fn)
{
    pstr _ext = strext(fn);
    if (_ext &&
        (0 == xr_stricmp(_ext, ".tga") ||
            0 == xr_stricmp(_ext, ".dds") ||
            0 == xr_stricmp(_ext, ".bmp") ||
            0 == xr_stricmp(_ext, ".ogm")))
        *_ext = 0;
}

int get_texture_load_lod(LPCSTR fn)
{
    CInifile::Sect& sect = pSettings->r_section("reduce_lod_texture_list");
#if RENDER == R_R1
    // «Для слабых устройств»: текстуры не крупнее половины (как texture_lod 2).
    const int psTextureLOD = ps_vk_lite ? std::max(::psTextureLOD, ps_vk_lite > 1 ? 3 : 2) : ::psTextureLOD;
#endif

    for (const auto& item : sect.Data)
    {
        if (strstr(fn, item.first.c_str()))
        {
            if (psTextureLOD < 1)
                return 0;
            if (psTextureLOD < 3)
                return 1;
            return 2;
        }
    }

    if (psTextureLOD < 2)
        return 0;
    if (psTextureLOD < 4)
        return 1;
    return 2;
}

#if defined(XR_PLATFORM_ANDROID)
// Свободная память системы (MemAvailable), МБ; не чаще раза в 250 мс -- /proc читать недёшево.
int vk_mem_available_mb()
{
    static int cached = -1;
    static u32 at = 0;
    const u32 now = Device.dwTimeContinual;
    if (cached >= 0 && now - at < 250)
        return cached;
    at = now;
    if (FILE* f = fopen("/proc/meminfo", "rb"))
    {
        char line[128];
        while (fgets(line, sizeof line, f))
        {
            long kb = 0;
            if (sscanf(line, "MemAvailable: %ld kB", &kb) == 1)
            {
                cached = int(kb / 1024);
                break;
            }
        }
        fclose(f);
    }
    return cached;
}
#endif

u32 calc_texture_size(int lod, u32 mip_cnt, size_t orig_size)
{
    if (1 == mip_cnt)
        return orig_size;

    int _lod = lod;
    float res = float(orig_size);

    while (_lod > 0)
    {
        --_lod;
        res -= res / 1.333f;
    }
    return iFloor(res);
}

#if defined(XR_PLATFORM_ANDROID)
// Режим «предпросмотр»: грузятся только мип-уровни не крупнее 128 пикселей (ставит CTexture::apply_load).
bool g_vk_tex_preview_mode = false;
bool g_vk_tex_preview_made = false;
bool g_vk_tex_inline_prepared = false; // последняя texture_load готовила текстуру сама, в потоке кадра (учёт рывков) // texture_load действительно уменьшила текстуру
#endif

#if defined(XR_PLATFORM_ANDROID)
namespace
{
// Кэш уменьшенных копий (см. vkTexturePrep.h).
struct lite_state
{
    std::mutex mtx;
    std::unordered_map<std::string, std::shared_ptr<vk_tex_prepared>> map;
    std::unordered_set<std::string> tried; // кому уже заказывали копию: повторно не заказываем
    size_t bytes{};
};
lite_state& lite()
{
    static lite_state* s = new lite_state();
    return *s;
}
constexpr size_t kLiteCap = 48u << 20; // потолок кэша копий в ОЗУ
constexpr u32 kLiteMaxDim = 64;

void vk_lite_store(const char* name, const vk_tex_prepared& P)
{
    if (P.white || P.cube || P.target != GL_TEXTURE_2D || P.layers_faces != 1 || P.d != 1 || P.levels == 0 ||
        P.data.size() != P.levels)
        return;
    u32 k = 0;
    while (k + 1 < P.levels && std::max(P.w >> k, P.h >> k) > kLiteMaxDim)
        ++k;
    if (std::max(std::max(P.w >> k, 1u), std::max(P.h >> k, 1u)) > 2 * kLiteMaxDim)
        return; // мелких уровней в файле нет
    if (k == 0 && !P.preview_made)
        return; // сама текстура мала: заглушка ей не нужна
    auto L = std::make_shared<vk_tex_prepared>();
    xr_strcpy(L->fn, P.fn);
    L->target = P.target;
    L->format = P.format;
    L->w = std::max(P.w >> k, 1u);
    L->h = std::max(P.h >> k, 1u);
    L->d = 1;
    L->levels = P.levels - k;
    L->layers_faces = 1;
    L->preview_made = true;
    L->cube = false;
    for (u32 i = k; i < P.levels; ++i)
        L->data.push_back(P.data[i]);
    L->img_size = L->bytes();
    lite_state& st = lite();
    std::scoped_lock lock(st.mtx);
    if (st.bytes + L->img_size > kLiteCap || st.map.count(name))
        return;
    st.bytes += L->img_size;
    st.map.emplace(name, std::move(L));
}
} // namespace

bool vk_texture_lite_has(LPCSTR name)
{
    lite_state& st = lite();
    std::scoped_lock lock(st.mtx);
    return st.map.count(name) != 0;
}

std::shared_ptr<vk_tex_prepared> vk_texture_lite_get(LPCSTR name)
{
    lite_state& st = lite();
    std::scoped_lock lock(st.mtx);
    const auto it = st.map.find(name);
    return it == st.map.end() ? nullptr : it->second;
}

void vk_texture_lite_reset()
{
    lite_state& st = lite();
    std::scoped_lock lock(st.mtx);
    st.map.clear();
    st.tried.clear();
    st.bytes = 0;
}

u32 vk_texture_lite_count()
{
    lite_state& st = lite();
    std::scoped_lock lock(st.mtx);
    return u32(st.map.size());
}

u32 vk_texture_lite_kb()
{
    lite_state& st = lite();
    std::scoped_lock lock(st.mtx);
    return u32(st.bytes >> 10);
}
#endif

// Верхние уровни, которые не грузим: ползунок качества текстур (только мир: интерфейс, шрифты и заставки всегда целиком --
// меню и текст мылились, 20.10) и предпросмотр. Не мельче 32 по большей стороне и хотя бы один уровень.
static u32 ktx2_skip_levels(pcstr fn, const ktx2::image& img, bool preview, bool& preview_made)
{
    u32 skip = 0;
#if defined(XR_PLATFORM_ANDROID)
    const u32 side = std::max(img.width, img.height), count = u32(img.levels.size());
    const bool ui_texture = strstr(fn, "\\ui\\") || strstr(fn, "\\intro\\") || strstr(fn, "ui_font") || strstr(fn, "\\fonts\\");
    if (!ui_texture)
        skip = u32(std::max(get_texture_load_lod(fn), 0));
    const u32 before = skip;
    while (preview && skip + 1 < count && side >> skip > 128)
        ++skip;
    preview_made = skip > before;
    while (skip > 0 && (skip >= count || side >> skip < 32))
        --skip;
#endif
    return skip;
}

// Готовые текстуры KTX2 (их делает xrdb_astc; имя в архиве прежнее, .dds, вид файла узнаётся по сигнатуре): блоки уже в том
// формате, который читает чип, остаётся распаковать zlib. nullptr -- файл испорчен или чип такого формата не читает.
static std::shared_ptr<vk_tex_prepared> vk_texture_prepare_ktx2(pcstr fn, const void* data, size_t size, bool preview)
{
    ktx2::image img;
    if (pcstr why = ktx2::open(data, size, img))
    {
        Msg("! KTX2 '%s': %s", fn, why);
        return nullptr;
    }
    const VkFormat format = VkFormat(img.format);
    if (!vk_format_supports(format, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
    {
        Msg("! KTX2 '%s': видеочип не читает формат %u, нужны исходные текстуры игры", fn, img.format);
        return nullptr;
    }

    auto P = std::make_shared<vk_tex_prepared>();
    xr_strcpy(P->fn, fn);
    P->img_size = size;
    P->cube = img.faces == 6;
    P->target = P->cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
    P->format.format = format;
    const u32 skip = P->cube ? 0 : ktx2_skip_levels(fn, img, preview, P->preview_made);
    P->w = std::max(img.width >> skip, 1u);
    P->h = std::max(img.height >> skip, 1u);
    P->levels = u32(img.levels.size()) - skip;
    P->layers_faces = img.faces;
    P->data.resize(size_t(P->layers_faces) * P->levels);

    xr_vector<u8> all;
    for (u32 level = 0; level < P->levels; ++level)
    {
        const size_t face = img.levels[skip + level].face;
        xr_vector<u8>& first = P->cube ? all : P->data[level];
        first.resize(face * img.faces);
        if (!ktx2::unpack(img, skip + level, first.data()))
        {
            Msg("! KTX2 '%s': уровень %u повреждён", fn, skip + level);
            return nullptr;
        }
        for (u32 f = 0; P->cube && f < img.faces; ++f)
            P->data[size_t(f) * P->levels + level].assign(all.data() + face * f, all.data() + face * (f + 1));
    }
    static std::atomic<u32> count{ 0 };
    if (const u32 n = ++count; n == 1 || n % 200 == 0)
        Msg("* Текстуры KTX2: %u шт.", n);
    return P;
}

std::shared_ptr<vk_tex_prepared> vk_texture_prepare(LPCSTR fRName, bool preview)
{
    R_ASSERT1_CURE(fRName && fRName[0], { return nullptr; });

    string_path fn;
    {
        string_path fname;
        xr_strcpy(fname, fRName);
        fix_texture_name(fname);

        if (!FS.exist(fn, "$game_textures$", fname, ".dds") && strstr(fname, "_bump"))
        {
            Msg("! Fallback to default bump map: %s", fname);
            if (strstr(fname, "_bump#"))
                R_ASSERT1_CURE(FS.exist(fn, "$game_textures$", "ed\\ed_dummy_bump#", ".dds"), return nullptr);
            else
                R_ASSERT1_CURE(FS.exist(fn, "$game_textures$", "ed\\ed_dummy_bump", ".dds"), return nullptr);
        }
        else
        {
            bool exist = false;

            for (cpcstr folder : { "$level$", "$game_saves$", "$game_textures$" })
            {
                exist = FS.exist(fn, folder, fname, ".dds");
                if (exist)
                    break;
            }

            if (!exist)
            {
                Msg("! Can't find texture '%s'", fname);
                if (!FS.exist(fn, "$game_textures$", "ed\\ed_not_existing_texture", ".dds"))
                    return nullptr;
            }
        }
    }

    IReader* S = FS.r_open(fn);
    R_ASSERT2_CURE(S, fn, { return nullptr; });
    size_t img_size = S->length();

    if (ktx2::is_ktx2(S->pointer(), img_size))
    {
        if (auto P = vk_texture_prepare_ktx2(fn, S->pointer(), img_size, preview))
        {
            FS.r_close(S);
#if defined(XR_PLATFORM_ANDROID)
            vk_lite_store(fRName, *P);
#endif
            return P;
        }
    }

    gli::texture texture = vk_load_dds_safe((char*)S->pointer(), img_size); // испорченный KTX2 здесь даёт пустую текстуру
    if (texture.empty())
    {
        // Битый .dds (мод Ганслингер, wpn_crosshair_bino.dds): раньше R_ASSERT (вылет). Теперь как для отсутствующей
        // текстуры -- запись в журнал и подстановка ed_not_existing_texture.
        Msg("! Can't load texture '%s' (broken .dds), using ed_not_existing_texture", fn);
        FS.r_close(S);
        S = nullptr;
        if (!FS.exist(fn, "$game_textures$", "ed\\ed_not_existing_texture", ".dds"))
            return nullptr;
        S = FS.r_open(fn);
        if (!S)
            return nullptr;
        img_size = S->length();
        texture = vk_load_dds_safe((char*)S->pointer(), img_size);
        if (texture.empty())
        {
            FS.r_close(S);
            return nullptr;
        }
    }

    auto P = std::make_shared<vk_tex_prepared>();
    xr_strcpy(P->fn, fn);
    P->img_size = img_size;
    P->cube = is_target_cube(texture.target());
    GLenum target = GL_TEXTURE_2D;
    switch (texture.target())
    {
    case gli::TARGET_CUBE: target = GL_TEXTURE_CUBE_MAP; break;
    case gli::TARGET_3D: target = GL_TEXTURE_3D; break;
    default: break;
    }

    vk_texture_format format;
    // vk_bc_decode: 1 -- распаковывать все BC на процессоре, 2 -- только небольшие
    // (до 512; проверка запасного пути на чипе, который BC читает).
    const bool force_decode = g_vk_bc_decode == 1 || (g_vk_bc_decode == 2 && std::max(texture.extent().x, texture.extent().y) <= 512);
    if (vk_format_from_gli(int(texture.format()), format, force_decode))
    {
#if defined(XR_PLATFORM_ANDROID)
        // Частицы (pfx\, fx\): DXT1 без флага альфы на DX9 всё равно прозрачен в «чёрной» точке трёхцветного
        // блока, а Vulkan BC1_RGB (и наша распаковка вида 6) делает её непрозрачной -- у взрыва гранаты по краям
        // спрайтов дыма выходили светлые квадраты (на Mali без BC -- ярко, белые; 24.10). Для текстур частиц --
        // как на ПК: BC1 с альфой. Мир (lmap, оружие) остаётся с непрозрачной точкой (пересвет на Mali, 21.10).
        if (texture.format() == gli::FORMAT_RGB_DXT1_UNORM_BLOCK8 || texture.format() == gli::FORMAT_RGB_DXT1_SRGB_BLOCK8)
        {
            if (strstr(fn, "\\pfx\\") || strstr(fn, "/pfx/") || strstr(fn, "\\fx\\") || strstr(fn, "/fx/"))
            {
                if (format.bcDecode == 6)
                    format.bcDecode = 1;
                else if (format.format == VK_FORMAT_BC1_RGB_UNORM_BLOCK)
                    format.format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
                else if (format.format == VK_FORMAT_BC1_RGB_SRGB_BLOCK)
                    format.format = VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
            }
        }
#endif
        // Верхние мип-уровни, которые не грузим. Решение пользователя 20.10 (второе): никаких понижений, которые
        // игрок не выбирал сам. Защита «свободно меньше 800 МБ -- распаковываемые (Mali) текстуры на уровень
        // меньше» убрана: она мылила текстуры и прореживала траву (альфа-тест на мелком мип-уровне) на любом
        // пресете. Уровень пропускается по ползунку качества текстур и в «Для слабых устройств»; при нехватке памяти -- только запись в журнал.
        u32 skip = 0;
        if (!is_target_cube(texture.target()) && texture.target() != gli::TARGET_3D)
        {

#if defined(XR_PLATFORM_ANDROID)
            if (format.bcDecode)
            {
            // Интерфейс, шрифты и заставки -- всегда целиком: на пониженном мип-уровне меню и текст мылились, а окна
            // опций и загрузки ЧН выходили пустыми пятнами (бетатестеры, 20.10). Урезка -- только мир.
            const bool ui_texture = strstr(fn, "\\ui\\") || strstr(fn, "/ui/") || strstr(fn, "\\intro\\") ||
                strstr(fn, "/intro/") || strstr(fn, "ui_font") || strstr(fn, "\\fonts\\");
            if (!ui_texture)
                skip = u32(std::max(get_texture_load_lod(fn), 0));
            }
#endif
#if defined(XR_PLATFORM_ANDROID)
            if (preview)
            {
                const u32 before = skip;
                while (skip + 1 < u32(texture.levels()) && std::max(texture.extent(skip).x, texture.extent(skip).y) > 128)
                    ++skip;
                if (skip > before)
                    P->preview_made = true;
            }
#endif
            // Не мельче 32 по большей стороне и хотя бы один уровень.
            while (skip > 0 && (skip >= u32(texture.levels()) ||
                std::max(texture.extent(skip).x, texture.extent(skip).y) < 32))
                --skip;
        }
#if defined(XR_PLATFORM_ANDROID)
        {
            pcstr short_name = strstr(fn, "textures");
            xr_mark_event("текстура %s", short_name ? short_name : fn);
        }

        // Мобильные текстуры (чипы без BC: Mali и др.). Блоки BC перекладываются в ASTC 4x4 -- формат, который
        // такие чипы читают сами, -- с теми же опорными цветами и индексами: 8 бит на пиксель вместо 32 у распаковки
        // в RGBA8, вчетверо меньше памяти и трафика при выборке. Отклонение от распаковки -- не больше 2 из 255
        // (промежуточные цвета BC1 1/3 и 2/3 в ASTC -- 21/64 и 43/64; проверка на 3358 текстурах ЗП: PSNR 57 дБ).
        // BC3 с разной альфой внутри блока (карты нормалей с глянцем, листва) -- в две плоскости весов с порогом отклонения
        // альфы (debug.xray.astc_bc3, 24 из 255); текстура, у которой хоть один блок не укладывается в порог, распаковывается
        // в RGBA8, как раньше. Выключение -- vk_astc 0.
        xr_vector<xr_vector<u8>> astc_levels;
        if (g_vk_astc && format.bcDecode && format.bcDecode != 4 && format.bcDecode != 5 &&
            texture.target() != gli::TARGET_3D)
        {
            const bool srgb = format.format == VK_FORMAT_R8G8B8A8_SRGB;
            const VkFormat wanted = srgb ? VK_FORMAT_ASTC_4x4_SRGB_BLOCK : VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
            static const bool supported[2] = {
                vk_format_supports(VK_FORMAT_ASTC_4x4_UNORM_BLOCK,
                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT),
                vk_format_supports(VK_FORMAT_ASTC_4x4_SRGB_BLOCK,
                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) };
            static const int astc_test = []
            {
                char v[PROP_VALUE_MAX]{};
                return __system_property_get("debug.xray.astc_test", v) > 0 ? atoi(v) : 0;
            }();
            bc_astc::test_mode = astc_test;
            // Порог отклонения BC3 с разной альфой (карты нормалей с глянцем): debug.xray.astc_bc3, по умолчанию 48 из 255 (до 6.12 -- 24),
            // 0 -- такие текстуры остаются в RGBA8 (без потерь).
            static const int astc_bc3 = []
            {
                char v[PROP_VALUE_MAX]{};
                return __system_property_get("debug.xray.astc_bc3", v) > 0 ? atoi(v) : 48; // 6.12: было 24 (отчёт b52f40: 657 из 1000 отказов)
            }();
            // Только карты нормалей/высот (_bump): в них альфа -- глянец, отклонение не видно. На плавных текстурах (небо,
            // облака, диффузные карты) блоки с разным отклонением цвета и альфы превращались в видимые квадраты (Poco, 5.11).
            // «_bump#» (высоты) тоже входят: без них земля и трава (detail_grnd_*_bump#) оставались в RGBA8, рабочий набор упирался в
            // потолок видеопамяти HyperOS, и текстуры под ногами шли уменьшенными (Poco, 5.11).
            const bool bump_map = strstr(fn, "_bump") != nullptr;
            bc_astc::bc3_threshold = bump_map ? astc_bc3 : 0;
            if (supported[srgb ? 1 : 0])
            {
                bool ok = true;
                size_t astc_bytes = 0, rgba_bytes = 0;
                for (size_t layer = 0; layer < texture.layers() && ok; ++layer)
                    for (size_t face = 0; face < texture.faces() && ok; ++face)
                        for (size_t level = skip; level < texture.levels() && ok; ++level)
                        {
                            const auto le = texture.extent(level);
                            const u32 lw = u32(std::max(le.x, 1)), lh = u32(std::max(le.y, 1));
                            xr_vector<u8>& out = astc_levels.emplace_back();
                            out.resize(size_t((lw + 3) / 4) * ((lh + 3) / 4) * 16);
                            ok = bc_astc::level_to_astc(format.bcDecode, lw, lh, texture.data(layer, face, level),
                                texture.size(level), out.data());
                            astc_bytes += out.size();
                            rgba_bytes += size_t(lw) * lh * 4;
                        }
                static std::atomic<u32> made{ 0 }, refused{ 0 };
                static std::atomic<u64> saved{ 0 };
                if (ok)
                {
                    format.format = wanted;
                    format.bcDecode = 0;
                    saved += rgba_bytes - astc_bytes;
                    const u32 n = ++made;
                    if (n == 1 || n % 100 == 0)
                        Msg("* Текстуры ASTC: %u шт. (отказов %u), сбережено %u МБ против RGBA8", n, refused.load(),
                            u32(saved.load() >> 20));
                }
                else
                {
                    astc_levels.clear();
                    const u32 n = ++refused;
                    if (n <= 60)
                        Msg("~ Текстуры ASTC: отказ %s (вид BC %u)", fn, u32(format.bcDecode));
                }
            }
        }
#endif
        const auto extent = texture.extent(skip);
        P->target = target;
        P->format = format;
        P->w = u32(extent.x);
        P->h = u32(extent.y);
        P->d = u32(extent.z);
        P->levels = u32(texture.levels()) - skip;
        P->layers_faces = u32(texture.layers() * texture.faces());

        // Все уровни, все грани куба: байты в том виде, в каком они уйдут в видеопамять.
        for (size_t layer = 0; layer < texture.layers(); ++layer)
        {
            for (size_t face = 0; face < texture.faces(); ++face)
            {
                for (size_t level = skip; level < texture.levels(); ++level)
                {
                    const void* data = texture.data(layer, face, level);
                    size_t size = texture.size(level);
                    xr_vector<u8>& out = P->data.emplace_back();
#if defined(XR_PLATFORM_ANDROID)
                    if (!astc_levels.empty())
                    {
                        out = std::move(astc_levels[(layer * texture.faces() + face) * (texture.levels() - skip) +
                            (level - skip)]);
                    }
                    else
#endif
                    if (format.bcDecode)
                    {
                        const auto le = texture.extent(level);
                        const u32 lw = u32(std::max(le.x, 1)), lh = u32(std::max(le.y, 1));
                        out.resize(size_t(lw) * lh * vk_bc_decoded_bpp(format.bcDecode));
                        vk_bc_decode_level(format.bcDecode, lw, lh, data, size, out.data());
                        if (layer == 0 && face == 0 && level == skip)
#if defined(XR_PLATFORM_ANDROID)
                            ++g_perf_bc_textures;
#else
                            ((void)0);
#endif
#if defined(XR_PLATFORM_ANDROID)
                        g_perf_bc_bytes += out.size();
#endif
                    }
                    else if (format.unpack16)
                    {
                        const size_t pixels = size / 2;
                        out.resize(pixels * 4);
                        vk_unpack16_level(format.unpack16, pixels, data, out.data());
                    }
                    else if (format.expandRGB)
                    {
                        const size_t pixels = size / 3;
                        out.resize(pixels * 4);
                        const u8* source = static_cast<const u8*>(data);
                        for (size_t p = 0; p < pixels; ++p)
                        {
                            out[p * 4] = source[p * 3];
                            out[p * 4 + 1] = source[p * 3 + 1];
                            out[p * 4 + 2] = source[p * 3 + 2];
                            out[p * 4 + 3] = 0xff;
                        }
                    }
                    else
                    {
                        out.assign(static_cast<const u8*>(data), static_cast<const u8*>(data) + size);
                    }
                }
            }
        }
    }
    else
    {
        // Такого формата у чипа нет. Движок не ждёт пустой текстуры (шрифты и
        // интерфейс проверяют её размер), так что -- белый квадрат 1x1 и запись.
        Msg("! Vulkan: texture '%s' has format %d without Vulkan support", fn, int(texture.format()));
        P->white = true;
        P->target = GL_TEXTURE_2D;
    }

    FS.r_close(S);
#if defined(XR_PLATFORM_ANDROID)
    vk_lite_store(fRName, *P);
#endif
    return P;
}

GLuint vk_texture_finalize(vk_tex_prepared& P, u32& ret_msize, GLenum& ret_desc)
{
    ret_msize = 0;
    GLuint pTexture = 0;
    if (P.white)
    {
        pTexture = vk_texture_create(GL_TEXTURE_2D, 1, 1, 1, 1, VK_FORMAT_R8G8B8A8_UNORM);
        const u32 white = 0xffffffff;
        vk_texture_write(pTexture, 0, 0, &white, sizeof(white));
    }
    else
    {
        pTexture = vk_texture_create(P.target, P.w, P.h, P.d, P.levels, P.format.format, vk_texture_sampled,
            P.format.mapping);
        for (u32 lf = 0; lf < P.layers_faces; ++lf)
            for (u32 level = 0; level < P.levels; ++level)
            {
                const xr_vector<u8>& v = P.data[size_t(lf) * P.levels + level];
                vk_texture_write(pTexture, lf, level, v.data(), v.size());
            }
    }
    vk_texture_set_name(pTexture, P.fn);
    vk_texture_seal(pTexture);

    string_path fn;
    xr_strcpy(fn, P.fn);
    xr_strlwr(fn);
    ret_desc = P.target;
    const u32 mip_cnt = u32(-1);
    const int img_loaded_lod = P.cube ? 0 : get_texture_load_lod(fn);
    ret_msize = calc_texture_size(img_loaded_lod, mip_cnt, P.img_size);
    return pTexture;
}

#if defined(XR_PLATFORM_ANDROID)
// Запуск фоновой перепаковки архивов в ASTC (vkAstcRepack.h): один раз за процесс, только на чипе без BC.
static void vk_astc_repack_start()
{
    static std::atomic<bool> started{ false };
    // 9.11: перепаковка отключена совсем. С 6.11 готовые <архив>.astc не подставляются на место оригиналов (белые текстуры
    // у игроков, см. android_apply_astc_pending в LocatorAPI.cpp) и удаляются при следующем запуске, а поток всё равно
    // каждую сессию гонял 6 архивов по ~650 МБ (минуты процессора на большом ядре, ~3 ГБ записи и чтения): память
    // и ввод-вывод на слабых аппаратах (Huawei EVE-LX9N, 3,7 ГБ: игра 1 ГБ, из них 650-800 МБ в подкачке; зависания в ядре
    // на `__lock_page` дольше 500 мс и «устройство потеряно»), нагрев и FPS на остальных. Вернуть -- вместе с k_apply_astc.
    constexpr bool k_repack_enabled = false;
    if (!k_repack_enabled)
        return;
    if (started.load() || !g_pGameLevel) // в меню не начинаем: пусть игра сперва загрузится
        return;
    if (started.exchange(true))
        return;
    char v[PROP_VALUE_MAX]{};
    if (__system_property_get("debug.xray.astc_repack", v) > 0 && atoi(v) == 0)
        return;
    if (HW.hasTextureBC || !g_vk_astc)
        return;
    if (!vk_format_supports(VK_FORMAT_ASTC_4x4_UNORM_BLOCK, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
        return;
    FS_Path* root = FS.get_path("$fs_root$");
    if (!root)
        return;
    std::string path = root->m_Path;
    for (auto& c : path)
        if (c == '\\')
            c = '/';
    if (path.empty() || path.back() != '/')
        path += '/';
    std::thread([path] { astc_repack::run(path); }).detach();
}
#endif

// ---- PLAN 16.2 (22.12): два кубмапа окружения погоды смешиваются заранее в один ----
// combine_1 читал в каждом пикселе четыре выборки: оба кубмапа для рассеянного света и оба для блеска, и смешивал их с
// одним весом на весь кадр. Фильтрация линейна, поэтому смешать сами кубмапы и читать один -- то же самое. Кубмапы
// маленькие (64x64), смешивание на процессоре -- доли миллисекунды и только когда вес сдвинулся на 1/512; 10 бит на
// канал, чтобы не добавить ступенек.
namespace
{
struct env_cube
{
    shared_str name;
    u32 size = 0; // 0 -- разобрать не удалось (или ASTC): работает прежний путь с двумя кубмапами
    xr_vector<u8> rgba; // 6 граней подряд
    u32 used = 0;
};
xr_vector<env_cube> g_env_cubes;
GLuint g_env_blend_id = 0;
shared_str g_env_blend_a, g_env_blend_b;
float g_env_blend_w = -1.f;

bool env_cube_decode(env_cube& C)
{
    string_path fname, fn;
    xr_strcpy(fname, C.name.c_str());
    fix_texture_name(fname);
    bool exist = false;
    for (cpcstr folder : { "$level$", "$game_saves$", "$game_textures$" })
        if ((exist = FS.exist(fn, folder, fname, ".dds")))
            break;
    if (!exist)
        return false;
    IReader* S = FS.r_open(fn);
    if (!S)
        return false;
    const gli::texture texture = vk_load_dds_safe((char*)S->pointer(), S->length());
    FS.r_close(S);
    if (texture.empty() || texture.target() != gli::TARGET_CUBE || texture.faces() != 6)
        return false;
    const u32 w = u32(texture.extent(0).x), h = u32(texture.extent(0).y);
    vk_texture_format format;
    if (w != h || !w || w > 256 || !vk_format_from_gli(int(texture.format()), format, true))
        return false;
    const bool bc = format.bcDecode == 1 || format.bcDecode == 2 || format.bcDecode == 3 || format.bcDecode == 6;
    if (format.unpack16 || format.expandRGB || (bc && format.format != VK_FORMAT_R8G8B8A8_UNORM) ||
        !(bc || format.format == VK_FORMAT_R8G8B8A8_UNORM || format.format == VK_FORMAT_B8G8R8A8_UNORM))
        return false;
    const size_t face = size_t(w) * h * 4;
    C.rgba.resize(face * 6);
    for (u32 f = 0; f < 6; ++f)
    {
        const void* src = texture.data(0, f, 0);
        const size_t size = texture.size(0);
        u8* dst = C.rgba.data() + face * f;
        if (bc)
            vk_bc_decode_level(format.bcDecode, w, h, src, size, dst);
        else
        {
            if (size < face)
                return false;
            std::memcpy(dst, src, face);
            if (format.format == VK_FORMAT_B8G8R8A8_UNORM)
                for (size_t i = 0; i < face; i += 4)
                    std::swap(dst[i], dst[i + 2]);
        }
    }
    C.size = w;
    return true;
}

// Номер в списке, не указатель: список может переехать.
size_t env_cube_get(const shared_str& name)
{
    static u32 stamp = 0;
    ++stamp;
    for (size_t i = 0; i < g_env_cubes.size(); ++i)
        if (g_env_cubes[i].name == name)
        {
            g_env_cubes[i].used = stamp;
            return i;
        }
    size_t at = g_env_cubes.size();
    if (at < 8)
        g_env_cubes.emplace_back();
    else
        at = size_t(std::min_element(g_env_cubes.begin(), g_env_cubes.end(),
            [](const env_cube& l, const env_cube& r) { return l.used < r.used; }) - g_env_cubes.begin());
    env_cube& C = g_env_cubes[at];
    C = {};
    C.name = name;
    C.used = stamp;
    if (!env_cube_decode(C))
    {
        C.size = 0;
        C.rgba.clear();
    }
    Msg("* Окружение: кубмап %s -- %s (%u)", name.c_str(), C.size ? "смешивается заранее" : "прежний путь", C.size);
    return at;
}
} // namespace

GLuint vk_env_blend(const shared_str& a, const shared_str& b, float w)
{
    const size_t ia = env_cube_get(a), ib = env_cube_get(b);
    if (ia == ib)
        return 0;
    const env_cube &A = g_env_cubes[ia], &B = g_env_cubes[ib];
    if (!A.size || A.size != B.size)
        return 0;
    if (g_env_blend_id && g_env_blend_a == a && g_env_blend_b == b && _abs(g_env_blend_w - w) < 1.f / 512.f)
        return g_env_blend_id;
    const size_t pixels = size_t(A.size) * A.size;
    xr_vector<u32> out(pixels);
    const GLuint id = vk_texture_create(GL_TEXTURE_CUBE_MAP, A.size, A.size, 1, 1, VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    if (!id)
        return 0;
    const float k = 1023.f / 255.f, ka = (1.f - w) * k, kb = w * k;
    for (u32 f = 0; f < 6; ++f)
    {
        const u8* pa = A.rgba.data() + pixels * 4 * f;
        const u8* pb = B.rgba.data() + pixels * 4 * f;
        for (size_t i = 0; i < pixels; ++i, pa += 4, pb += 4)
        {
            const u32 r = u32(float(pa[0]) * ka + float(pb[0]) * kb + 0.5f);
            const u32 g = u32(float(pa[1]) * ka + float(pb[1]) * kb + 0.5f);
            const u32 l = u32(float(pa[2]) * ka + float(pb[2]) * kb + 0.5f);
            out[i] = std::min(r, 1023u) | (std::min(g, 1023u) << 10) | (std::min(l, 1023u) << 20) | 0xC0000000u;
        }
        vk_texture_write(id, f, 0, out.data(), pixels * 4);
    }
    vk_texture_set_name(id, "$env_blend");
    vk_texture_seal(id);
    if (g_env_blend_id)
        vk_texture_destroy(g_env_blend_id); // кадры в работе дочитают: удаление отложенное
    g_env_blend_id = id;
    g_env_blend_a = a;
    g_env_blend_b = b;
    g_env_blend_w = w;
    return id;
}

void vk_env_blend_reset()
{
    if (g_env_blend_id)
        vk_texture_destroy(g_env_blend_id);
    g_env_blend_id = 0;
    g_env_blend_w = -1.f;
    g_env_blend_a = g_env_blend_b = nullptr;
    g_env_cubes.clear();
}

GLuint CRender::texture_load(LPCSTR fRName, u32& ret_msize, GLenum& ret_desc)
{
    ret_msize = 0;
#if defined(XR_PLATFORM_ANDROID)
    vk_astc_repack_start();
#endif
    std::shared_ptr<vk_tex_prepared> P;
#if defined(XR_PLATFORM_ANDROID)
    // Готовую на рабочем потоке (vk_texture_prefetch) берём из очереди: остаётся только запись в видеопамять.
    // Предпросмотр из кэша копий (RAM): без чтения файла и без рабочего потока.
    if (g_vk_tex_preview_mode)
        P = vk_texture_lite_get(fRName);
    if (!P)
        P = vk_texture_prefetch_take(fRName, g_vk_tex_preview_mode);
#endif
    if (!P)
#if defined(XR_PLATFORM_ANDROID)
        g_vk_tex_inline_prepared = true;
#endif
    if (!P)
        P = vk_texture_prepare(fRName,
#if defined(XR_PLATFORM_ANDROID)
            g_vk_tex_preview_mode
#else
            false
#endif
        );
    if (!P)
        return 0;
#if defined(XR_PLATFORM_ANDROID)
    if (P->preview_made)
        g_vk_tex_preview_made = true;
#endif
    return vk_texture_finalize(*P, ret_msize, ret_desc);
}

// Текстуры, которые нельзя показывать заглушкой даже на кадр: эффекты (солнце, вспышки, аномалии, частицы, свет, следы),
// оружие в руках, интерфейс, небо, карты и цели ($...). Они малы, и грузятся в потоке кадра, как до предзагрузки: серый
// квадрат вместо аддитивного спрайта выходит белой вспышкой (жалоба 5.11).
bool vk_texture_load_now(LPCSTR name)
{
    if (!name || !name[0])
        return true;
    if (name[0] == '$')
        return true;
    static const char* const parts[] = { "fx", "glow", "light", "pfx", "wm\\", "wm_", "effects", "sky", "cloud", "wpn", "hud", "ui\\",
        "ui_", "fonts", "intro", "map", "lmap", "level_", "internal", "decal", "particles", "ed\\", "water", "anomal", "sun", "flare",
        "lens", "snow", "rain", "smoke", "fire", "spark", "bolt", "electro", "act_hand", "bino" };
    for (const char* part : parts)
        if (strcasestr(name, part))
            return true;
    return false;
}

bool vk_texture_prefetch_early(LPCSTR name)
{
    return name && !strncasecmp(name, "wpn\\", 4);
}

// ---- Предзагрузка текстур на рабочих потоках (5.11) ----
// Поток кадра заказывает текстуру (vk_texture_prefetch), рисует серую заглушку или предпросмотр, а чтение файла, разбор DDS и
// распаковка BC / конвертация в ASTC идут на двух своих потоках. Готовую текстуру texture_load берёт из очереди и только
// записывает в видеопамять. Свои потоки, а не TaskScheduler: поток кадра, ожидая задачу, мог сам взять чужую тяжёлую.
bool g_vk_tex_async = true;
thread_local bool g_vk_tex_prepare_worker = false;

namespace
{
struct pf_entry
{
    std::string name;
    bool preview{};
    vk_prefetch_state state{ vk_prefetch_state::pending };
    std::shared_ptr<vk_tex_prepared> result;
    size_t bytes{};
    u32 stamp{};
    u32 touched{}; // когда кадр последний раз спрашивал эту текстуру (рисуется сейчас -- значит, нужна первой)
    u64 queued{};
    bool warm{}; // заказ копии для кэша (vk_texture_lite_warm): результат не хранится
};
struct pf_state
{
    std::mutex mtx;
    std::condition_variable cv;
    std::condition_variable cv_done; // заказ готов (vk_texture_prefetch_wait)
    std::unordered_map<std::string, std::shared_ptr<pf_entry>> map;
    std::deque<std::shared_ptr<pf_entry>> queue; // полные текстуры
    std::deque<std::shared_ptr<pf_entry>> queue_hi; // предпросмотры: лёгкие, идут вне очереди
    std::deque<std::shared_ptr<pf_entry>> queue_lo; // заказы копий впрок: только когда больше делать нечего
    u32 warm_inflight{};
    size_t ready_bytes{};
    bool started{};
};
// Не разрушается при выходе: потоки живут до конца процесса.
pf_state& pf()
{
    static pf_state* s = new pf_state();
    return *s;
}
std::string pf_key(LPCSTR name, bool preview) { return std::string(name) + (preview ? "|p" : "|f"); }

void pf_worker()
{
    g_vk_tex_prepare_worker = true;
    pthread_setname_np(pthread_self(), "xr_texprep");
    pf_state& st = pf();
    for (;;)
    {
        std::shared_ptr<pf_entry> e;
        {
            std::unique_lock lock(st.mtx);
            st.cv.wait(lock, [&] { return !st.queue.empty() || !st.queue_hi.empty() || !st.queue_lo.empty(); });
            auto& q = !st.queue_hi.empty() ? st.queue_hi : (!st.queue.empty() ? st.queue : st.queue_lo);
            // Первой готовим ту, о которой кадр спрашивал последней: после поворота камеры видимое не ждёт за
            // текстурами, которые уже ушли из поля зрения (очередь шла строго по порядку заказа).
            auto best = q.begin();
            for (auto it = q.begin(); it != q.end(); ++it)
                if (static_cast<s32>((*it)->touched - (*best)->touched) > 0)
                    best = it;
            e = *best;
            q.erase(best);
        }
        const u64 t_start = CPU::QPC();
        std::shared_ptr<vk_tex_prepared> result = vk_texture_prepare(e->name.c_str(), e->preview);
        {
            // Сводка по предзагрузке (в журнал раз в 100 текстур): сколько готовится и сколько ждёт в очереди.
            static std::atomic<u32> jobs{ 0 }, prep_us{ 0 }, wait_us{ 0 }, prep_max{ 0 }, wait_max{ 0 };
            const u32 prep = u32((CPU::QPC() - t_start) * 1000000ull / CPU::qpc_freq);
            const u32 wait = u32((t_start - e->queued) * 1000000ull / CPU::qpc_freq);
            prep_us += prep;
            wait_us += wait;
            for (u32 m = prep_max.load(); prep > m && !prep_max.compare_exchange_weak(m, prep);) {}
            for (u32 m = wait_max.load(); wait > m && !wait_max.compare_exchange_weak(m, wait);) {}
            if (++jobs % 100 == 0)
                Msg("* Предзагрузка текстур: за 100 шт. подготовка %u мс (макс %u), ожидание в очереди %u мс (макс %u)",
                    prep_us.exchange(0) / 100000, prep_max.exchange(0) / 1000, wait_us.exchange(0) / 100000,
                    wait_max.exchange(0) / 1000);
        }
        std::scoped_lock lock(st.mtx);
        if (e->warm)
        {
            // Копия уже лежит в кэше (vk_texture_prepare): сама подготовленная текстура никому не нужна.
            st.map.erase(e->name + "|w");
            if (st.warm_inflight)
                --st.warm_inflight;
            continue;
        }
        e->result = std::move(result);
        e->bytes = e->result ? e->result->bytes() : 0;
        e->state = e->result ? vk_prefetch_state::ready : vk_prefetch_state::failed;
        st.ready_bytes += e->bytes;
        st.cv_done.notify_all();
    }
}
} // namespace

bool vk_texture_prefetch(LPCSTR name, bool preview)
{
#if defined(XR_PLATFORM_ANDROID)
    static const bool allowed = []
    {
        char v[PROP_VALUE_MAX]{};
        return !(__system_property_get("debug.xray.tex_async", v) > 0 && atoi(v) == 0);
    }();
    if (!allowed)
        return false;
#endif
    if (!g_vk_tex_async || !name || !name[0])
        return false;
    pf_state& st = pf();
    std::scoped_lock lock(st.mtx);
    const std::string key = pf_key(name, preview);
    if (st.map.count(key))
        return true;
    // Готовые, но не взятые (текстуру выгрузили или она больше не нужна) -- не копим.
    if (st.map.size() > 96)
    {
        const u32 now = Device.dwTimeContinual;
        for (auto it = st.map.begin(); it != st.map.end();)
        {
            const auto& e = it->second;
            if (e->state != vk_prefetch_state::pending && now - e->stamp > 20000)
            {
                st.ready_bytes -= e->bytes;
                it = st.map.erase(it);
            }
            else
                ++it;
        }
    }
    if (st.ready_bytes > (256u << 20) || st.queue.size() > 640 || st.queue_hi.size() > 640)
        return false;
    if (!st.started)
    {
        st.started = true;
        const u32 cores = std::max(1u, std::thread::hardware_concurrency());
        const u32 workers = cores >= 8 ? 5 : (cores >= 6 ? 4 : 3);
        for (u32 i = 0; i < workers; ++i)
            std::thread(pf_worker).detach();
    }
    auto e = std::make_shared<pf_entry>();
    e->name = name;
    e->preview = preview;
    e->stamp = Device.dwTimeContinual;
    e->touched = Device.dwTimeContinual;
    e->queued = CPU::QPC();
    st.map.emplace(key, e);
    (preview ? st.queue_hi : st.queue).push_back(e);
    st.cv.notify_one();
    return true;
}

#if defined(XR_PLATFORM_ANDROID)
bool vk_texture_lite_warm(LPCSTR name)
{
    if (!g_vk_tex_async || !name || !name[0])
        return false;
    pf_state& st = pf();
    {
        std::scoped_lock lock(st.mtx);
        if (st.warm_inflight >= 2 || st.queue.size() > 8 || st.queue_hi.size() > 8)
            return false;
    }
    {
        lite_state& L = lite();
        std::scoped_lock lock(L.mtx);
        if (L.bytes >= kLiteCap || L.map.count(name) || !L.tried.insert(name).second)
            return true;
    }
    std::scoped_lock lock(st.mtx);
    if (!st.started)
    {
        st.started = true;
        const u32 cores = std::max(1u, std::thread::hardware_concurrency());
        const u32 workers = cores >= 8 ? 5 : (cores >= 6 ? 4 : 3);
        for (u32 i = 0; i < workers; ++i)
            std::thread(pf_worker).detach();
    }
    auto e = std::make_shared<pf_entry>();
    e->name = name;
    e->preview = true;
    e->warm = true;
    e->stamp = Device.dwTimeContinual;
    e->touched = Device.dwTimeContinual;
    e->queued = CPU::QPC();
    st.map.emplace(e->name + "|w", e);
    st.queue_lo.push_back(e);
    ++st.warm_inflight;
    st.cv.notify_one();
    return true;
}
#endif

vk_prefetch_state vk_texture_prefetch_state(LPCSTR name, bool preview)
{
    pf_state& st = pf();
    std::scoped_lock lock(st.mtx);
    const auto it = st.map.find(pf_key(name, preview));
    if (it == st.map.end())
        return vk_prefetch_state::none;
    if (it->second->state == vk_prefetch_state::pending)
        it->second->touched = Device.dwTimeContinual;
    return it->second->state;
}

void vk_texture_prefetch_wait(LPCSTR name)
{
    pf_state& st = pf();
    const std::string key = pf_key(name, false);
    std::unique_lock lock(st.mtx);
    st.cv_done.wait(lock, [&]
    {
        const auto it = st.map.find(key);
        return it == st.map.end() || it->second->state != vk_prefetch_state::pending;
    });
}

std::shared_ptr<vk_tex_prepared> vk_texture_prefetch_take(LPCSTR name, bool preview)
{
    pf_state& st = pf();
    std::scoped_lock lock(st.mtx);
    const auto it = st.map.find(pf_key(name, preview));
    if (it == st.map.end() || it->second->state == vk_prefetch_state::pending)
        return nullptr;
    std::shared_ptr<vk_tex_prepared> r = std::move(it->second->result);
    st.ready_bytes -= it->second->bytes;
    st.map.erase(it);
    return r; // для failed -- nullptr, текстура грузится обычным путём
}
} // namespace xray::render::RENDER_NAMESPACE
