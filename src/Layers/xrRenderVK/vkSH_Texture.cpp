#include "stdafx.h"
#if defined(XR_PLATFORM_ANDROID)
#include <android/api-level.h>
#endif
#pragma hdrstop

#include "../xrRender/ResourceManager.h"

#include "xrEngine/xrTheora_Surface.h"

#if defined(XR_PLATFORM_ANDROID)
#include <sys/system_properties.h>
#include <mutex>
#include <thread>
#include <deque>
#include <string>
#include <chrono>
#include "vkTexturePrep.h"
#include "xrEngine/IGame_Persistent.h"
#include <atomic>
#include <algorithm>
#endif

// Вернуть системе освобождённые страницы кучи (xr_ioc_cmd.cpp); объявлено вне пространства имён рендера.
extern ENGINE_API void android_purge_heap(bool log);

namespace xray::render::RENDER_NAMESPACE
{
void resptrcode_texture::create(LPCSTR _name)
{
    _set(RImplementation.Resources->_CreateTexture(_name));
}

CTexture::CTexture()
{
    pSurface = 0;
    pBuffer = 0;
    pAVI = nullptr;
    pTheora = nullptr;
    desc = GL_TEXTURE_2D;
    desc_cache = 0;
    m_width = 0;
    m_height = 0;
    seqMSPF = 0;
    flags.MemoryUsage = 0;
    flags.bLoaded = false;
    flags.bUser = false;
    flags.seqCycles = FALSE;
    m_material = 1.0f;
    bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_load);
}

#if defined(XR_PLATFORM_ANDROID)
namespace
{
// Предпросмотры, которые рисовались и хотят полную текстуру. Разбирается в начале кадра (vk_upgrade_previews): замена
// изображения под уже записанными командами кадра теряла устройство (VK_ERROR_DEVICE_LOST, Infinix Hot 50).
std::mutex g_vk_upgrade_lock;
xr_vector<CTexture*> g_vk_upgrade_queue;
// Нейтральная серая точка вместо белой: текстура, до которой дело не дошло (даже до предпросмотра), не слепит белым.
GLuint g_vk_pending_surface = 0;

GLuint vk_pending_placeholder()
{
    vk_texture_brief brief;
    if (g_vk_pending_surface && vk_texture_brief_info(g_vk_pending_surface, brief) && brief.image)
        return g_vk_pending_surface;
    g_vk_pending_surface = vk_texture_create(GL_TEXTURE_2D, 1, 1, 1, 1, VK_FORMAT_R8G8B8A8_UNORM);
    if (g_vk_pending_surface)
    {
        vk_texture_set_name(g_vk_pending_surface, "$vk$pending_texture");
        const u32 grey = 0xFF808080;
        vk_texture_write(g_vk_pending_surface, 0, 0, &grey, sizeof(grey));
        vk_texture_seal(g_vk_pending_surface);
    }
    return g_vk_pending_surface;
}
} // namespace
#endif

CTexture::~CTexture()
{
#if defined(XR_PLATFORM_ANDROID)
    if (vk_upgrade_queued)
    {
        std::scoped_lock lock(g_vk_upgrade_lock);
        g_vk_upgrade_queue.erase(std::remove(g_vk_upgrade_queue.begin(), g_vk_upgrade_queue.end(), this), g_vk_upgrade_queue.end());
        vk_upgrade_queued = false;
    }
#endif
    Unload();
    RImplementation.Resources->_DeleteTexture(this);
}

void CTexture::surface_set(GLenum target, GLuint surf)
{
    desc = target;
    pSurface = surf;
}

GLuint CTexture::surface_get() const
{
    return pSurface;
}

void CTexture::PostLoad()
{
    if (pTheora)
        bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_theora);
    else if (pAVI)
        bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_avi);
    else if (!seqDATA.empty())
        bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_seq);
    else
        bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_normal);
}

#if defined(XR_PLATFORM_ANDROID)
extern bool g_vk_tex_preview_mode;
extern bool g_vk_tex_inline_prepared;
extern bool g_vk_tex_preview_made;
#endif

#if defined(XR_PLATFORM_ANDROID)
// Бюджет видеопамяти с поправкой на оболочку: HyperOS/MIUI (Xiaomi, Redmi, POCO) закрывает игру при 1,5 ГБ видеопамяти
// у системы, а система насчитывает на ~300 МБ больше, чем занято у нас (Poco X4 GT, ЗП: 2131 МБ у нас -- 2,55 ГБ у системы,
// игра закрыта, 25.10). Для них потолок -- 1000 МБ (у системы ~1,3 ГБ). Выгруженное загружается снова, в полном качестве.
static bool g_vk_xiaomi_cap = false;
static u64 vk_effective_budget_bytes();
// Жёсткий потолок для HyperOS (Android 14+): система закрывает игру, когда у неё видеопамяти больше 1,5 ГБ
// (RemoteServiceException GpuMemory, Poco X4 GT, ЗП, 5.11: 2,1 ГБ при бюджете 1000 -- выгрузка 12 текстур в секунду не
// успевала за загрузкой при обзоре камерой). Выше бюджета +20% (около 1,2 ГБ: у системы на ~300 МБ больше -- порог 1,5 ГБ) новые текстуры не грузятся в полном размере (до выгрузки
// старых -- заглушка/копия), а выгрузка идёт втрое быстрее. 0 -- потолка нет (остальные системы).
static u64 vk_hard_cap_bytes()
{
    const u64 budget = vk_effective_budget_bytes();
    return (g_vk_xiaomi_cap && budget) ? budget + budget / 5 : 0;
}

// Выше потолка ли видеопамять (проверка раз в кадр: берёт замок распределителя). Зовётся с потока кадра и с потоков
// загрузки, поэтому кэш -- атомарный.
static bool vk_over_hard_cap()
{
    static std::atomic<u32> frame{ u32(-1) };
    static std::atomic<bool> over{ false };
    const u32 now_frame = Device.dwFrame;
    if (frame.load(std::memory_order_acquire) != now_frame)
    {
        const u64 cap = vk_hard_cap_bytes();
        u64 reserved = 0, used = 0;
        if (cap)
            vk_memory_stats(reserved, used);
        const bool now_over = cap && reserved > cap;
        if (now_over && !over.load(std::memory_order_relaxed))
            Msg("! Видеопамять %u МБ выше потолка %u МБ (HyperOS закрывает игру при ~1,5 ГБ): новые текстуры пока грузятся "
                "уменьшенными, полные придут после выгрузки старых", u32(reserved >> 20), u32(cap >> 20));
        over.store(now_over, std::memory_order_relaxed);
        frame.store(now_frame, std::memory_order_release);
    }
    return over.load(std::memory_order_relaxed);
}

static u64 vk_effective_budget_bytes()
{
    static int cached = -1;
    static int cached_for = -1;
    if (cached < 0 || cached_for != g_vk_tex_budget_mb)
    {
        int mb = std::max(g_vk_tex_budget_mb, 0);
        // Бюджет по объёму ОЗУ (решение пользователя 28.10: «чем больше оперативы, тем больше памяти»): пока игрок не задал
        // vk_tex_budget_mb сам (значение по умолчанию 1200 = авто), берётся доля от MemTotal.
        int total_mb = 0;
        if (FILE* mf = fopen("/proc/meminfo", "rb"))
        {
            char ml[128];
            while (fgets(ml, sizeof ml, mf))
            {
                long kb = 0;
                if (sscanf(ml, "MemTotal: %ld kB", &kb) == 1)
                {
                    total_mb = int(kb / 1024);
                    break;
                }
            }
            fclose(mf);
        }
        const bool auto_budget = g_vk_tex_budget_mb == 1200 && total_mb > 0;
        char m[PROP_VALUE_MAX] = {};
        __system_property_get("ro.product.manufacturer", m);
        char mi[PROP_VALUE_MAX] = {};
        __system_property_get("ro.miui.ui.version.name", mi);
        char hy[PROP_VALUE_MAX] = {};
        __system_property_get("ro.mi.os.version.name", hy);
        for (char* c = m; *c; ++c)
            *c = char(tolower(*c));
        const bool xiaomi_brand = strstr(m, "xiaomi") || strstr(m, "redmi") || strstr(m, "poco") || mi[0] || hy[0];
        // Потолок -- против закрытия игры системой по видеопамяти на HyperOS (Android 14+). На MIUI с Android 11-13 его
        // нет: POCO F3 (Android 11, 8 ГБ, ЧН на полном динамическом освещении, 28.10) при видеопамяти 1385 МБ и бюджете
        // 1000 выгружал текстуры, и через 1,5-2,5 с видеочип терялся (vkQueueSubmit -4) -- три раза подряд.
        // android_get_device_api_level() -- символ API 29: на Android 9 и ниже libmain.so не загружается; читаем свойство.
        char sdk[PROP_VALUE_MAX] = {};
        __system_property_get("ro.build.version.sdk", sdk);
        const int api_level = atoi(sdk);
        const bool xiaomi = hy[0] || (xiaomi_brand && api_level >= 34);
        g_vk_xiaomi_cap = xiaomi;
        if (auto_budget)
        {
            // Xiaomi/HyperOS закрывает игру раньше (у системы видеопамять насчитана больше, чем у нас): доля меньше и потолок ниже.
            mb = xiaomi ? std::clamp(int(total_mb * 0.12f), 1000, 1800) : std::clamp(int(total_mb * 0.22f), 1000, 3000);
        }
        else if (xiaomi && (mb == 0 || mb > 1000))
            mb = 1000;
        cached = mb;
        cached_for = g_vk_tex_budget_mb;
    }
    return u64(cached) << 20;
}
#endif

namespace
{
// Учёт загрузок текстур по кадрам (журнал: кадр, где загрузки заняли больше 20 мс).
u32 g_ld_frame = u32(-1), g_ld_n = 0;
u64 g_ld_us = 0, g_ld_max_us = 0;
char g_ld_max_name[96] = {};
struct LoadTimer
{
    bool on;
    u64 t0;
    pcstr name;
    pcstr path = "?";
    explicit LoadTimer(bool enable, pcstr n) : on(enable), t0(enable ? CPU::QPC() : 0), name(n)
    {
#if defined(XR_PLATFORM_ANDROID)
        g_vk_tex_inline_prepared = false;
#endif
    }
    ~LoadTimer()
    {
        if (!on)
            return;
        if (g_ld_frame != Device.dwFrame)
        {
            g_ld_frame = Device.dwFrame;
            g_ld_n = 0;
            g_ld_us = g_ld_max_us = 0;
        }
        const u64 us = (CPU::QPC() - t0) * 1000000ull / CPU::qpc_freq;
        if (us > 8000)
        {
            static u32 slow_reported = 0;
            if (slow_reported++ < 300)
            {
#if defined(XR_PLATFORM_ANDROID)
                pcstr how = g_vk_tex_inline_prepared ? "готовилась в потоке кадра" : "готова с рабочего потока";
#else
                pcstr how = "синхронно";
#endif
                Msg("* Долгая загрузка текстуры %s: %u мс (путь %s, %s)", name ? name : "?", u32(us / 1000), path, how);
            }
        }
    }
};
} // namespace

void CTexture::apply_load(CBackend& cmd_list, u32 dwStage)
{
    LoadTimer load_timer(!flags.bLoaded, cName.c_str());
    // Тени источников пишутся на нескольких потоках разом (r2_mt_lights): одну и ту же текстуру могут попросить два
    // потока, а загрузка меняет её поверхность, флаги и привязку (bind) и считает бюджет кадра в общих переменных.
    // Загрузки идут по одной; загруженная текстура сюда больше не попадает (bind -- apply_normal), так что замок
    // берётся только на первых показах.
    static std::recursive_mutex load_lock;
    std::scoped_lock load_guard(load_lock);
#if defined(XR_PLATFORM_ANDROID)
    // Серая заглушка в pSurface -- не наша текстура: перед настоящей загрузкой её убираем.
    if (!flags.bLoaded && pSurface && pSurface == g_vk_pending_surface)
        pSurface = 0;
    // Ленивые текстуры (Mali): во время прогрева уровня (камера делает круг, на экране заставка) текстуры не
    // грузятся -- прогрев подтягивал все текстуры вокруг разом, видеопамять доходила до 3 ГБ, и система закрывала
    // игру (Poco X4 GT, «Улучшенное полное», 24.10). Нужные загрузятся в первом настоящем кадре, в полном качестве.
    // 25.10: теперь во время прогрева грузятся текстуры ближней зоны (дальняя плоскость на время прогрева -- vk_precache_far,
    // см. Environment_misc.cpp): игрок после загрузки уже видит всё ближнее готовым, а не «рисующимся на глазах».
    // Без бюджета: на экране заставка.
    if (!flags.bLoaded && Device.dwPrecacheFrame && RImplementation.Resources->lazy_textures())
    {
        // Прогрев тоже в пределах бюджета (с запасом 10%): без него ближняя зона набирала 1,85 ГБ текстур за заставку, и
        // HyperOS закрывала игру до первого кадра (Poco X4 GT, ЗП, 25.10). Не поместившееся загрузится в первых кадрах.
        // Интерфейс, шрифты и карты освещения не откладываем никогда (как в обычном пути ниже): они малы, а серая
        // заглушка вместо рамки миникарты и панели худа оставалась на весь уровень (Poco X4 GT, ЗП, 27.10).
        const pcstr nm = cName.c_str();
        const bool never_defer = nm && (!strncasecmp(nm, "ui", 2) || !strncasecmp(nm, "intro", 5) || strstr(nm, "fonts") ||
            strstr(nm, "lmap") || strstr(nm, "level_") || !strncasecmp(nm, "map", 3) || nm[0] == 0x24);
        const u64 cap = never_defer ? 0 : vk_effective_budget_bytes();
        if (cap)
        {
            u64 reserved = 0, used = 0;
            vk_memory_stats(reserved, used);
            if (reserved > cap - cap / 10)
            {
                vk_defer_load();
                apply_normal(cmd_list, dwStage);
                return;
            }
        }
        load_timer.path = "прогрев";
        Load();
        bind(cmd_list, dwStage);
        return;
    }
    // Бюджет загрузки за кадр (vk_tex_load_ms): на Mali текстура распаковывается процессором при первом показе, и
    // выход из бункера на Кордоне подгружал сотню текстур в одном кадре -- фриз 0,7 с (Poco X4 GT, 25.10). Сверх
    // бюджета текстура грузится в следующих кадрах (до тех пор -- заглушка), итог тот же, в полном качестве.
    // Интерфейс не откладывается.
    static u32 budget_frame = 0;
    static u64 budget_spent = 0;
    // Карты освещения (lmap) не откладываются никогда: без них поверхность рисовалась с чужой картой света --
    // «ломалось освещение» (25.10).
    const bool budgeted = g_vk_tex_defer && !flags.bLoaded && g_vk_tex_load_ms > 0 && RImplementation.Resources->lazy_textures() &&
        g_pGameLevel && !vk_texture_load_now(cName.c_str()) && !(cName.size() && (!strncmp(cName.c_str(), "ui", 2) || !strncmp(cName.c_str(), "intro", 5) || strstr(cName.c_str(), "fonts") ||
        strstr(cName.c_str(), "lmap") || strstr(cName.c_str(), "level_") || !strncmp(cName.c_str(), "map", 3) || cName.c_str()[0] == 0x24));
    // Страховка (7.11): текстура, которую рисуют на заглушке дольше 0,7 с, грузится сразу, в обход бюджета кадра, очереди
    // подготовки и потолка (не больше 3 за кадр, чтобы не было рывка). Скалы и руки оставались серыми на минуты.
    if (budgeted && vk_defer_since && Device.dwTimeContinual - vk_defer_since > 700)
    {
        static u32 forced_frame = u32(-1), forced_n = 0;
        if (forced_frame != Device.dwFrame)
        {
            forced_frame = Device.dwFrame;
            forced_n = 0;
        }
        if (forced_n < 3)
        {
            ++forced_n;
            static u32 forced_reported = 0;
            if (forced_reported++ < 40)
                Msg("* Текстура %s ждала загрузки дольше 0,7 с -- грузится сразу", cName.c_str());
            vk_defer_since = 0;
            vk_preview = false;
            vk_load_pending = false;
            load_timer.path = "принудительно";
            Load();
            bind(cmd_list, dwStage);
            return;
        }
    }
    if (budgeted && vk_over_hard_cap())
    {
        vk_defer_load();
        apply_normal(cmd_list, dwStage);
        return;
    }
    if (budgeted)
    {
        vk_preview = false;
        if (budget_frame != Device.dwFrame)
        {
            budget_frame = Device.dwFrame;
            budget_spent = 0;
        }
        if (budget_spent >= u64(g_vk_tex_load_ms) * CPU::qpc_freq / 1000)
        {
            // Сверх бюджета кадра: уменьшенная копия вместо белой заглушки (патч 1, 27.10). Полная придёт позже,
            // в начале одного из следующих кадров (vk_upgrade_previews).
            vk_defer_load();
            apply_normal(cmd_list, dwStage);
            return;
        }
        // Текстуру ещё не подготовили на рабочем потоке -- заказываем и пока рисуем заглушку/предпросмотр: чтение файла и
        // распаковка шли здесь, в потоке кадра, и давали рывки по 100-470 мс (Poco, Скадовск, 5.11).
        if (g_vk_tex_async && !flags.bLoaded && !vk_texture_load_now(cName.c_str()))
        {
            vk_prefetch_state st = vk_texture_prefetch_state(cName.c_str(), false);
            if (st == vk_prefetch_state::none && vk_texture_prefetch(cName.c_str(), false))
                st = vk_prefetch_state::pending;
            if (st == vk_prefetch_state::pending)
            {
                vk_defer_load();
                apply_normal(cmd_list, dwStage);
                return;
            }
        }
        vk_load_pending = false;
        const u64 started = CPU::QPC();
        load_timer.path = "бюджет";
        Load();
        budget_spent += CPU::QPC() - started;
        bind(cmd_list, dwStage);
        return;
    }
    // Предпросмотр рисуется, полную текстуру подгрузят в начале следующего кадра (vk_upgrade_previews): сюда, в
    // середину записи кадра, замену изображения не пускаем.
    // Замена на полную текстуру не зависит от vk_tex_load_ms: при 0 (настройка некоторых игроков) предпросмотры, созданные
    // во время прогрева уровня, не заменялись никогда -- мыло на земле и траве (ЧН, Poco X4 GT, 28.10).
    if (vk_preview && flags.bLoaded && RImplementation.Resources->lazy_textures() && g_pGameLevel)
    {
        if (!vk_upgrade_queued && Device.dwTimeContinual >= vk_upgrade_after)
        {
            std::scoped_lock lock(g_vk_upgrade_lock);
            vk_upgrade_queued = true;
            g_vk_upgrade_queue.push_back(this);
        }
        vk_last_used = Device.dwTimeContinual;
        vk_load_pending = true;
        apply_normal(cmd_list, dwStage);
        return;
    }
#endif
#if defined(XR_PLATFORM_ANDROID)
    // Заглушек нет: текстуру, которую рисуют сейчас, грузим сразу. Если её готовит рабочий поток -- ждём его недолго
    // (обычно 2-4 мс), чтобы в потоке кадра осталась только запись в видеопамять; не успел -- грузим здесь же.
    if (!flags.bLoaded && g_vk_tex_async && g_pGameLevel && cName.size() && cName.c_str()[0] != 0x24 &&
        !vk_texture_load_now(cName.c_str()))
    {
        vk_prefetch_state st = vk_texture_prefetch_state(cName.c_str(), false);
        if (st == vk_prefetch_state::none && vk_texture_prefetch(cName.c_str(), false))
            st = vk_prefetch_state::pending;
        const u64 wait_from = CPU::QPC();
        while (st == vk_prefetch_state::pending && (CPU::QPC() - wait_from) < 8 * CPU::qpc_freq / 1000)
        {
            std::this_thread::sleep_for(std::chrono::microseconds(150));
            st = vk_texture_prefetch_state(cName.c_str(), false);
        }
    }
#endif
#if defined(XR_PLATFORM_ANDROID)
    // Оружие: заказ на рабочий поток сделан при появлении модели (CTexture::Preload) -- если он ещё идёт, ждём его недолго,
    // а не распаковываем ту же текстуру второй раз в потоке кадра. Не заказывали -- грузим сразу, как раньше.
    if (!flags.bLoaded && g_vk_tex_async && g_pGameLevel && vk_texture_prefetch_early(cName.c_str()))
    {
        vk_prefetch_state st = vk_texture_prefetch_state(cName.c_str(), false);
        const u64 wait_from = CPU::QPC();
        while (st == vk_prefetch_state::pending && (CPU::QPC() - wait_from) < 8 * CPU::qpc_freq / 1000)
        {
            std::this_thread::sleep_for(std::chrono::microseconds(150));
            st = vk_texture_prefetch_state(cName.c_str(), false);
        }
    }
#endif
    load_timer.path = "сразу";
    if (!flags.bLoaded)
        Load();
    else
        PostLoad();
    bind(cmd_list, dwStage);
}

#if defined(XR_PLATFORM_ANDROID)
bool CTexture::vk_load_preview()
{
    if (flags.bLoaded && pSurface)
        return true;
    g_vk_tex_preview_mode = true;
    g_vk_tex_preview_made = false;
    Load();
    g_vk_tex_preview_mode = false;
    if (!pSurface)
        return false;
    vk_last_used = Device.dwTimeContinual;
    if (g_vk_tex_preview_made)
    {
        vk_preview = true;
        vk_load_pending = true; // set_Textures зовёт bind, пока не придёт полная
        bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_load);
    }
    else
    {
        vk_load_pending = false; // текстура и так мала: предпросмотр совпал с полной
    }
    return true;
}

static u32 g_vk_lite_shown = 0, g_vk_gray_shown = 0;
static u32 g_vk_lite_up_n = 0, g_vk_lite_up_sum = 0, g_vk_lite_up_max = 0; // замены копии полной текстурой за 10 с

void CTexture::vk_defer_load()
{
    // $-текстуры (цели рендера: $user$projector, $user$rendertarget, $null) -- не файлы: у них поверхность уже есть, а серая
    // заглушка затирала её. Проектор теней R1 заменялся серым, и персонажи и предметы светились белым (ЧН, Tecno Pova 6/7, 28.10).
    if (pSurface || (cName.size() && cName.c_str()[0] == 0x24))
        return;
    // Маленькая копия из кэша (RAM) вместо серой заглушки (11.11): текстура, которую видели раньше (игрок развернулся к
    // выгруженному) или которую успели подготовить впрок, показывается сразу размытой, без чтения файла; полная придёт через
    // vk_upgrade_previews, подготовленная на рабочем потоке. Не больше 48 копий за кадр -- на Mali сотни изображений за раз
    // роняли видеочип (27.10), поэтому остальные на этот кадр получают серую заглушку.
    if (g_vk_tex_lite)
    {
        static u32 lite_frame = u32(-1), lite_in_frame = 0;
        if (lite_frame != Device.dwFrame)
        {
            lite_frame = Device.dwFrame;
            lite_in_frame = 0;
        }
        if (lite_in_frame < 48 && vk_texture_lite_has(cName.c_str()))
        {
            ++lite_in_frame;
            if (vk_load_preview())
            {
                vk_lite_since = std::max<u32>(Device.dwTimeContinual, 1);
                ++g_vk_lite_shown;
                return;
            }
        }
    }
    // Не успела загрузиться в этом кадре: вместо белой заглушки -- нейтральная серая, настоящая текстура придёт в одном из
    // следующих кадров (vk_load_pending заставляет set_Textures звать bind снова). Уменьшенные копии (предпросмотры, 27.10)
    // убраны: на Mali-G57/G615/G710 (Infinix Hot 50, Redmi Note 15 Pro, Pixel 7) сотни предпросмотров, созданных при
    // загрузке уровня, роняли видеочип в первом кадре ("устройство потеряно"), а непросмотренные оставались мыльными.
    if (!vk_defer_since)
        vk_defer_since = std::max<u32>(Device.dwTimeContinual, 1);
    static u32 reported = 0;
    if (reported < 60)
    {
        ++reported;
        Msg("* Текстура '%s' не загружена в этом кадре -- серая заглушка", cName.c_str());
    }
    // Уменьшенная копия вместо серой заглушки (возврат по просьбе пользователя, 28.10): создаётся только для того, что рисуется
    // прямо сейчас, и не больше kPreviewsPerFrame за кадр -- массовое создание сотен копий разом роняло Mali (27.10); остальным
    // на этот кадр достаётся серая заглушка, копия сделается в следующем. Полная текстура придёт в vk_upgrade_previews.
    // Заглушки за 10 с (журнал): сколько раз текстуре не хватило бюджета кадра или подготовки на рабочем потоке.
    {
        static u32 window_start = 0, window_count = 0;
        ++window_count;
        const u32 now_ms = Device.dwTimeContinual;
        if (now_ms - window_start >= 10000)
        {
            if (window_count > 1)
                Msg("* Текстуры-заглушки за 10 с: %u показов (отложенная загрузка)", window_count);
            window_start = now_ms;
            window_count = 0;
        }
    }
    constexpr u32 kPreviewsPerFrame = 24;
    static u32 preview_frame = u32(-1), previews_in_frame = 0;
    if (preview_frame != Device.dwFrame)
    {
        preview_frame = Device.dwFrame;
        previews_in_frame = 0;
    }
    if (g_vk_tex_preview && previews_in_frame < kPreviewsPerFrame)
    {
        ++previews_in_frame;
        if (g_vk_tex_async && !vk_texture_load_now(cName.c_str()))
        {
            // Копия готовится на рабочем потоке вместе с полной текстурой; пока не готова -- серая заглушка.
            vk_prefetch_state st = vk_texture_prefetch_state(cName.c_str(), true);
            if (st == vk_prefetch_state::none)
            {
                vk_texture_prefetch(cName.c_str(), true);
                vk_texture_prefetch(cName.c_str(), false);
            }
            else if (st != vk_prefetch_state::pending && vk_load_preview())
                return;
        }
        else if (vk_load_preview())
            return; // копия (или сама текстура, если мала) загружена
    }
    vk_load_pending = true;
    ++g_vk_gray_shown;
    pSurface = vk_pending_placeholder();
}

void CTexture::vk_upgrade_previews()
{
    xr_vector<CTexture*> work;
    {
        std::scoped_lock lock(g_vk_upgrade_lock);
        if (g_vk_upgrade_queue.empty())
            return;
        work.swap(g_vk_upgrade_queue);
    }
    const u64 limit = u64(g_vk_tex_load_ms > 0 ? g_vk_tex_load_ms : 30) * CPU::qpc_freq / 1000; // бюджет кадра: у предпросмотра внешний вид уже есть, но мыло должно уходить быстро
    u64 spent = 0;
    bool changed = false;
    xr_vector<CTexture*> later;
    size_t i = 0;
    for (; i < work.size() && spent < limit; ++i)
    {
        if (vk_over_hard_cap())
            break; // выше потолка копии не заменяем полными: останутся в очереди до выгрузки старых
        CTexture* t = work[i];
        if (!t->vk_preview || !t->flags.bLoaded)
        {
            t->vk_upgrade_queued = false;
            continue;
        }
        if (g_vk_tex_async && !vk_texture_load_now(t->cName.c_str()))
        {
            // Полная текстура готовится на рабочем потоке: пока не готова, копия остаётся, в очередь вернётся.
            vk_prefetch_state st = vk_texture_prefetch_state(t->cName.c_str(), false);
            if (st == vk_prefetch_state::none && vk_texture_prefetch(t->cName.c_str(), false))
                st = vk_prefetch_state::pending;
            if (st == vk_prefetch_state::pending)
            {
                later.push_back(t);
                continue;
            }
        }
        t->vk_upgrade_queued = false;
        if (t->vk_lite_since)
        {
            const u32 d = Device.dwTimeContinual - t->vk_lite_since;
            ++g_vk_lite_up_n;
            g_vk_lite_up_sum += d;
            g_vk_lite_up_max = std::max(g_vk_lite_up_max, d);
            t->vk_lite_since = 0;
        }
        // Бюджет видеопамяти здесь не проверяем: текстура рисуется прямо сейчас, значит нужна полной, как и до
        // предпросмотров (там нужное грузилось без оглядки на бюджет, лишнее выгружал vk_evict_unused). С проверкой
        // предпросмотры не заменялись вовсе -- мыло на земле и траве (Tecno Pova 6, 27.10).
        const u64 started = CPU::QPC();
        t->vk_preview = false;
        t->vk_load_pending = false;
        t->Unload();
        t->Load();
        spent += CPU::QPC() - started;
        changed = true;
    }
    if (i < work.size() || !later.empty())
    {
        std::scoped_lock lock(g_vk_upgrade_lock);
        g_vk_upgrade_queue.insert(g_vk_upgrade_queue.end(), work.begin() + i, work.end());
        g_vk_upgrade_queue.insert(g_vk_upgrade_queue.end(), later.begin(), later.end());
    }
    if (changed)
        for (u32 id = 0; id < R__NUM_CONTEXTS; ++id)
            RImplementation.get_context(id).cmd_list.Invalidate();
}
#endif

#if defined(XR_PLATFORM_ANDROID)
namespace
{
// Слотов больше, чем кадров в полёте: декодеру всегда есть куда писать.
constexpr u32 VIDEO_SLOTS = 6;

xr_unordered_map<const CTexture*, vk_stream_source>& video_sources()
{
    static xr_unordered_map<const CTexture*, vk_stream_source> sources;
    return sources;
}

void release_video_source(const CTexture* texture)
{
    auto& sources = video_sources();
    if (auto it = sources.find(texture); it != sources.end())
    {
        vk_stream_source_destroy(it->second);
        sources.erase(it);
    }
}
} // namespace
#endif

void CTexture::apply_theora(CBackend& /*cmd_list*/, u32 /*dwStage*/)
{
    if (!pTheora->Update(m_play_time != 0xFFFFFFFF ? m_play_time : Device.dwTimeContinual))
        return;

#if defined(XR_PLATFORM_ANDROID)
    // Ролик mp4: декодер пишет точки прямо в отображённый буфер видеочипа, здесь
    // -- только команда копирования. Копия кадра 2560x1440 (14,7 МБ) в потоке
    // кадра стоила 10-20 мс и давала рывки.
    if (pTheora->IsHardware())
    {
        const u32 w = pTheora->Width(true), h = pTheora->Height(true);
        const size_t frame_bytes = (size_t(w) * h * sizeof(u32) + 255) & ~size_t(255);
        vk_stream_source& source = video_sources()[this];
        if (!source.buffer && vk_stream_source_create(frame_bytes * VIDEO_SLOTS, source))
        {
            void* slots[VIDEO_SLOTS];
            for (u32 i = 0; i < VIDEO_SLOTS; ++i)
                slots[i] = static_cast<u8*>(source.memory.mapped) + frame_bytes * i;
            pTheora->SetFrameMemory(slots, VIDEO_SLOTS);
        }
        if (source.buffer)
        {
            const int slot = pTheora->TakeFreshSlot();
            if (slot >= 0)
            {
                vk_texture_copy_from(pSurface, source, frame_bytes * slot, w, h);
                vk_texture_seal(pSurface);
            }
            return;
        }
    }
    const auto upload = [](void* surface, const void* pixels, u32 width, u32 height)
    {
        const GLuint id = *static_cast<GLuint*>(surface);
        vk_texture_write(id, 0, 0, pixels, size_t(width) * height * sizeof(u32), width, height);
        vk_texture_seal(id);
    };
    if (pTheora->HardwareFrame(upload, &pSurface))
        return;
#endif

    // Кадр ролика -- в левый верхний угол текстуры: хранилище, как у GL-рендера,
    // размером со степень двойки, сам кадр меньше.
    const u32 _w = pTheora->Width(true);
    const u32 _h = pTheora->Height(true);
    static xr_vector<u32> frame;
    frame.resize(size_t(_w) * _h);
    int _pos = 0;
    pTheora->DecompressFrame(frame.data(), 0, _pos);
    vk_texture_write(pSurface, 0, 0, frame.data(), frame.size() * sizeof(u32), _w, _h);
    vk_texture_seal(pSurface);
}

void CTexture::apply_avi(CBackend& /*cmd_list*/, u32 /*dwStage*/) const
{
}

void CTexture::apply_seq(CBackend& /*cmd_list*/, u32 /*dwStage*/)
{
#if defined(XR_PLATFORM_ANDROID)
    // Покадровые текстуры мира (вода) -- по игровому времени: в паузе (меню,
    // редактор раскладки) стоит всё, и вода тоже. Интерфейс (ui\...) -- по
    // непрерывному, как было: его анимации в меню паузы идут.
    const pcstr seq_name = cName.c_str();
    const bool seq_ui = seq_name && 0 == strncasecmp(seq_name, "ui", 2) && (seq_name[2] == '\\' || seq_name[2] == '/');
    u32 frame = (seq_ui ? Device.dwTimeContinual : Device.dwTimeGlobal) / seqMSPF;
#else
    u32 frame = Device.dwTimeContinual / seqMSPF;
#endif
    u32 frame_data = seqDATA.size();
    if (flags.seqCycles)
    {
        u32 frame_id = frame % (frame_data * 2);
        if (frame_id >= frame_data)
            frame_id = frame_data - 1 - frame_id % frame_data;
        pSurface = seqDATA[frame_id];
    }
    else
    {
        u32 frame_id = frame % frame_data;
        pSurface = seqDATA[frame_id];
    }
}

void CTexture::apply_normal(CBackend& /*cmd_list*/, u32 /*dwStage*/) const
{
    // Текстура попадает в набор дескрипторов при отрисовке (этап 4).
#if defined(XR_PLATFORM_ANDROID)
    vk_last_used = Device.dwTimeContinual;
#endif
}

#if defined(XR_PLATFORM_ANDROID)
int vk_mem_available_mb();

// Моды с HD-текстурами на Mali (BC распаковываются в RGBA8): у Скадовска 3,3 ГБ текстур, у системы 0 МБ, игра в
// подкачке, 3-5 FPS -- и не возвращается, потому что загруженное не выгружалось (infinix hot 50 (24), 22.10).
// При нехватке памяти крупные текстуры, которых давно не было в кадре, выгружаются; понадобятся -- загрузятся снова
// (apply_load), в полном качестве. Вызывается в начале кадра (CRender::OnFrame), до записи отрисовок.
namespace
{
// Недавно выгруженные текстуры (имена, самые свежие в конце). Игрок развернулся -- они понадобятся первыми: рабочие потоки
// готовят их заранее (чтение и распаковка), так что в кадре остаётся только запись в видеопамять.
std::deque<std::string> g_vk_recent_evicted;
}

// Фоновый заказ уменьшенных копий для текстур уровня, которых ещё не видели: первый показ такой текстуры тоже не серый.
// Идёт только когда игра загружена и памяти хватает; рабочий поток берёт эти задания в последнюю очередь, не больше двух сразу.
void CTexture::vk_lite_warm_step()
{
    if (g_ld_frame != u32(-1) && g_ld_frame + 1 >= Device.dwFrame && g_ld_us > 20000)
    {
        static u32 reported = 0;
        if (reported++ < 400)
            Msg("* Загрузки текстур в кадре %u: %u шт. за %u мс, самая долгая %u мс (%s)", g_ld_frame, g_ld_n,
                u32(g_ld_us / 1000), u32(g_ld_max_us / 1000), g_ld_max_name);
        g_ld_us = 0;
    }
    static void* level = nullptr;
    static std::string cursor;
    static u32 next_at = 0;
    if (static_cast<void*>(g_pGameLevel) != level)
    {
        level = static_cast<void*>(g_pGameLevel);
        cursor.clear();
        vk_texture_lite_reset();
    }
    {
        static u32 report_at = 0;
        if (g_pGameLevel && Device.dwTimeContinual - report_at >= 10000)
        {
            report_at = Device.dwTimeContinual;
            if (g_vk_lite_shown || g_vk_gray_shown)
                Msg("* Копии текстур: в кэше %u шт. (%u КБ); за 10 с показано копий %u, серых заглушек %u; заменено полными %u (в среднем %u мс, дольше всех %u мс)", vk_texture_lite_count(), vk_texture_lite_kb(), g_vk_lite_shown, g_vk_gray_shown, g_vk_lite_up_n, g_vk_lite_up_n ? g_vk_lite_up_sum / g_vk_lite_up_n : 0, g_vk_lite_up_max);
            g_vk_lite_shown = g_vk_gray_shown = 0;
            g_vk_lite_up_n = g_vk_lite_up_sum = g_vk_lite_up_max = 0;
        }
    }
    if (!g_vk_tex_lite || !g_vk_tex_async || !g_pGameLevel || !g_pGameLevel->bReady || Device.dwPrecacheFrame ||
        !RImplementation.Resources->lazy_textures())
        return;
    const u32 now = Device.dwTimeContinual;
    if (now < next_at)
        return;
    next_at = now + 40;
    // Памяти мало -- ничего не читаем впрок: чтение архивов забивает кэш страниц, а игре нужна каждая.
    const int avail = vk_mem_available_mb();
    if (avail >= 0 && avail < std::max(g_vk_evict_mb * 2, 1200))
        return;
    auto& textures = RImplementation.Resources->m_textures;
    auto it = cursor.empty() ? textures.begin() : textures.upper_bound(cursor.c_str());
    for (int n = 0; it != textures.end() && n < 8; ++it)
    {
        CTexture* t = it->second;
        cursor = it->first;
        const pcstr name = t->cName.c_str();
        if (!name || !name[0] || name[0] == '$' || t->flags.bLoaded || t->pSurface || vk_texture_load_now(name))
            continue;
        ++n;
        if (!vk_texture_lite_warm(name))
        {
            // занято: повторим это имя позже
            if (it == textures.begin())
                cursor.clear();
            else
                cursor = std::prev(it)->first;
            break;
        }
    }
}

void CTexture::vk_evict_unused()
{
    // Меню/загрузка (мир не рисуется): текстуры «простаивают» не потому, что не нужны, а потому, что игрок в меню. Раньше
    // за время меню выгружалось всё сверх бюджета, и после возврата в игру перед игроком грузились белые текстуры (7.11).
    // В меню не выгружаем ничего, а при выходе сдвигаем время последнего показа на время, проведённое в меню.
    {
        static bool was_menu = false;
        static u32 menu_since = 0;
        const bool menu = g_pGamePersistent && g_pGamePersistent->MainMenuActiveOrLevelNotExist();
        const u32 now_ms = Device.dwTimeContinual;
        if (menu)
        {
            if (!was_menu)
            {
                was_menu = true;
                menu_since = now_ms;
            }
            return;
        }
        if (was_menu)
        {
            was_menu = false;
            const u32 spent = now_ms - menu_since;
            for (auto& it : RImplementation.Resources->m_textures)
                if (it.second->vk_last_used)
                    it.second->vk_last_used = std::min(now_ms, it.second->vk_last_used + spent);
        }
    }
    vk_upgrade_previews();
    vk_lite_warm_step();
    {
        static u32 trim_at = 0;
        if (Device.dwTimeContinual - trim_at > 500)
        {
            trim_at = Device.dwTimeContinual;
            const int avail_now = vk_mem_available_mb();
            vk_memory_trim(Device.dwTimeContinual, avail_now >= 0 && avail_now < g_vk_evict_mb);
        }
    }
    // Упреждающая подготовка выгруженного: до 6 имён за кадр, пока очередь рабочих потоков невелика.
    if (g_vk_tex_async && !g_vk_recent_evicted.empty())
    {
        auto& textures_map = RImplementation.Resources->m_textures;
        for (int n = 0; n < 6 && !g_vk_recent_evicted.empty(); ++n)
        {
            std::string name = std::move(g_vk_recent_evicted.back());
            g_vk_recent_evicted.pop_back();
            const auto it = textures_map.find(name.c_str());
            if (it != textures_map.end() && it->second->flags.bLoaded && it->second->pSurface)
                continue;
            if (!vk_texture_prefetch(name.c_str(), false))
                break; // очередь полна или потолок готовых -- остальное позже
        }
    }
    static u32 next_check = 0;
    const u32 now = Device.dwTimeContinual;
    if (now < next_check)
        return;
    next_check = now + (vk_over_hard_cap() ? 100 : 1000); // выше потолка -- проверка часто, чтобы заглушек не требовалось
    const int avail = vk_mem_available_mb();
    u64 reserved = 0, used = 0;
    vk_memory_stats(reserved, used);
    const u64 budget = vk_effective_budget_bytes();
    const bool over_budget = budget && reserved > budget;
    const bool low_ram = avail >= 0 && avail < g_vk_evict_mb;
    if (low_ram)
    {
        // Нехватка ОЗУ: заодно вернуть системе освобождённые страницы кучи (не чаще раза в 5 с).
        static u32 last_purge = 0;
        if (now - last_purge > 5000)
        {
            last_purge = now;
            android_purge_heap(false);
        }
    }
    if (!low_ram && !over_budget)
        return;
    // Выше бюджета -- всё, чего не было в кадре 3 с, от самого старого, пока не станет на 15% ниже бюджета.
    const u32 idle_ms = low_ram ? (avail < g_vk_evict_mb / 2 ? 5000 : 15000) : (vk_over_hard_cap() ? 500 : 3000);
    const u64 target = over_budget ? budget - budget * 15 / 100 : 0;

    auto& textures = RImplementation.Resources->m_textures;
    // На имена чужих текстур ссылаются служебные «$user$» (небо окружения и т.п.) -- такие не трогаем.
    xr_set<GLuint> aliased;
    for (auto& it : textures)
    {
        const CTexture* t = it.second;
        if (t->pSurface && (t->flags.bUser || !strncmp(t->cName.c_str(), "$user$", 6)))
            aliased.insert(t->pSurface);
    }
    struct candidate
    {
        CTexture* t;
        u64 size;
    };
    xr_vector<candidate> candidates;
    for (auto& it : textures)
    {
        CTexture* t = it.second;
        if (!t->flags.bLoaded || !t->pSurface || t->flags.bUser || t->pTheora || t->pAVI || !t->seqDATA.empty())
            continue;
        if (!t->vk_last_used || now - t->vk_last_used < idle_ms)
            continue;
        if (!strncmp(t->cName.c_str(), "$user$", 6) || aliased.count(t->pSurface))
            continue;
        // Интерфейс (шрифты, значки, окна) не выгружаем никогда: Tecno LJ7 (ЗП, R2, 26.10) выгружал по 12 текстур в секунду
        // при бюджете ниже занятого, и шрифты с цифрами пропадали -- в инвентаре цифры, в настройках текст, патроны в худе.
        // Размер интерфейса мал по сравнению с миром, выигрыш от его выгрузки ничтожен.
        {
            const pcstr n = t->cName.c_str();
            if (n && (!strncasecmp(n, "ui", 2) || strstr(n, "fonts")))
                continue;
        }
        vk_texture info;
        const u32 min_size = over_budget ? (256u << 10) : (2u << 20);
        if (!vk_texture_info(t->pSurface, info) || info.kind != vk_texture_sampled || info.memory.size < min_size)
            continue;
        candidates.push_back({ t, info.memory.size });
    }
    std::sort(candidates.begin(), candidates.end(),
        [](const candidate& a, const candidate& b) { return a.t->vk_last_used < b.t->vk_last_used; });
    u32 count = 0;
    u64 bytes = 0;
    // Выгрузка за раз -- не больше 12 текстур и 48 МБ, кроме настоящей нехватки ОЗУ: 218 текстур (725 МБ) сразу
    // роняли Mali-G610 («устройство потеряно», Poco X4 GT, 25.10) через ~0,1 с, а по чуть-чуть, раз в секунду, всё
    // проходило.
    const bool critical = avail >= 0 && avail < 200;
    // Памяти мало, но ещё не критично (25.10, Infinix Hot 50: игра занимала 3 ГБ при бюджете 1,2 ГБ, свободно 450 МБ --
    // система закрыла её): выгружаем втрое быстрее. Раньше 12 текстур / 48 МБ в секунду не успевали за загрузкой.
    const bool tight = (avail >= 0 && avail < 600) || vk_over_hard_cap();
    const u32 max_count = tight ? 36u : 12u;
    const u64 max_bytes = tight ? (144ull << 20) : (48ull << 20);
    for (const candidate& c : candidates)
    {
        // Только бюджет (оперативной памяти хватает) -- выгружаем, пока занято больше цели; при нехватке ОЗУ -- всё.
        if (!low_ram && used - std::min(used, bytes) <= target)
            break;
        if (!critical && (count >= max_count || bytes >= max_bytes))
            break;
        bytes += c.size;
        ++count;
        g_vk_recent_evicted.emplace_back(c.t->cName.c_str());
        if (g_vk_recent_evicted.size() > 700)
            g_vk_recent_evicted.pop_front();
        c.t->Unload();
        c.t->vk_last_used = 0;
    }
    if (!count)
        return;
    for (u32 id = 0; id < R__NUM_CONTEXTS; ++id)
        RImplementation.get_context(id).cmd_list.Invalidate();
    Msg("* Память: свободно %d МБ, видеопамять %u МБ (бюджет %d) -- выгружено %u давно не нужных текстур (%u МБ), "
        "понадобятся -- загрузятся снова", avail, u32(reserved >> 20), int(vk_effective_budget_bytes() >> 20), count, u32(bytes >> 20));
}
#endif

#if defined(XR_PLATFORM_ANDROID)
void CTexture::vk_prepare_ahead()
{
    if (!flags.bLoaded && g_vk_tex_async && cName.size() && cName.c_str()[0] != '$' && !vk_texture_load_now(cName.c_str()))
        vk_texture_prefetch(cName.c_str(), false);
}
#endif

void CTexture::Preload()
{
    m_bumpmap = RImplementation.Resources->m_textures_description.GetBumpName(cName);
    m_material = RImplementation.Resources->m_textures_description.GetMaterial(cName);
#if defined(XR_PLATFORM_ANDROID)
    // Объект появился посреди игры (сталкер, мутант, предмет): текстуры его модели заказываем на рабочих потоках сразу, а не
    // при первой отрисовке -- иначе NPC какое-то время рисовался белым (серая заглушка, Poco X4 GT, 5.11). Загрузка уровня и
    // прогрев (Device.dwPrecacheFrame, bReady) в предзагрузку не идут: там тысячи текстур.
    if (g_vk_tex_async && g_pGameLevel && g_pGameLevel->bReady && !Device.dwPrecacheFrame && cName.size() &&
        cName.c_str()[0] != '$' && RImplementation.Resources->lazy_textures() &&
        (!vk_texture_load_now(cName.c_str()) || vk_texture_prefetch_early(cName.c_str())))
        vk_texture_prefetch(cName.c_str(), false);
#endif
}

void CTexture::Load()
{
    flags.bLoaded = true;
    desc_cache = 0;
    if (pSurface)
        return;

    flags.bUser = false;
    flags.MemoryUsage = 0;
    if (nullptr == cName.c_str())
        return;
    if (0 == xr_stricmp(cName.c_str(), "$null"))
        return;
    if (0 == strncmp(cName.c_str(), "$user$", sizeof("$user$") - 1))
    {
        flags.bUser = true;
        return;
    }

    ZoneScoped;

    Preload();

    string_path fn;
    // На Android ролик mp4, если он есть, -- раньше ogm: его разбирает видеоблок.
    const bool video =
#if defined(XR_PLATFORM_ANDROID)
        FS.exist(fn, "$game_textures$", cName.c_str(), ".mp4") ||
#endif
        FS.exist(fn, "$game_textures$", cName.c_str(), ".ogm");
    if (video)
    {
        pTheora = xr_new<CTheoraSurface>();
        m_play_time = 0xFFFFFFFF;

        bool loaded = pTheora->Load(fn);
#if defined(XR_PLATFORM_ANDROID)
        // mp4 не открылся (например, лежит в архиве, а не файлом) -- берём ogm.
        if (!loaded && FS.exist(fn, "$game_textures$", cName.c_str(), ".ogm"))
        {
            xr_delete(pTheora);
            pTheora = xr_new<CTheoraSurface>();
            loaded = pTheora->Load(fn);
        }
#endif
        if (!loaded)
        {
            xr_delete(pTheora);
            FATAL("Can't open video stream");
        }
        else
        {
            flags.MemoryUsage = pTheora->Width(true) * pTheora->Height(true) * 4;
            pTheora->Play(TRUE, Device.dwTimeContinual);

            const u32 _w = pTheora->Width(false);
            const u32 _h = pTheora->Height(false);

            // Декодер пишет байты в порядке D3D -- B, G, R, A: ровно формат
            // B8G8R8A8, переставлять каналы не нужно. Один уровень: сэмплер у
            // Vulkan-рендера не выберет уровень, которого нет, а обновлять цепочку
            // мипов на каждом кадре ролика незачем.
            pSurface = vk_texture_create(GL_TEXTURE_2D, _w, _h, 1, 1, VK_FORMAT_B8G8R8A8_UNORM);
            vk_texture_set_name(pSurface, fn);
            desc = GL_TEXTURE_2D;

            // До первого кадра ролика текстура -- чёрная. Содержимое нового
            // изображения не определено, а шейдер yuv2rgb переводит нули
            // (Y = U = V = 0) в ярко-зелёный: ролик начинался зелёной вспышкой.
            // Чёрный в YUV телевизионного диапазона -- Y 16, U и V 128.
            {
                const u32 black = GEnv.Render->HWSupportsShaderYUV2RGB() ? 0xFF108080u : 0xFF000000u;
                xr_vector<u32> fill(size_t(_w) * _h, black);
                vk_texture_write(pSurface, 0, 0, fill.data(), fill.size() * sizeof(u32));
                vk_texture_seal(pSurface);
            }
        }
    }
    else if (FS.exist(fn, "$game_textures$", cName.c_str(), ".seq"))
    {
        string256 buffer;
        IReader* _fs = FS.r_open(fn);

        flags.seqCycles = FALSE;
        _fs->r_string(buffer, sizeof buffer);
        if (0 == xr_stricmp(buffer, "cycled"))
        {
            flags.seqCycles = TRUE;
            _fs->r_string(buffer, sizeof buffer);
        }
        u32 fps = atoi(buffer);
        seqMSPF = 1000 / fps;

        while (!_fs->eof())
        {
            _fs->r_string(buffer, sizeof buffer);
            _Trim(buffer);
            if (buffer[0])
            {
                u32 mem = 0;
                pSurface = RImplementation.texture_load(buffer, mem, desc);
                if (pSurface)
                {
                    seqDATA.push_back(pSurface);
                    flags.MemoryUsage += mem;
                }
            }
        }
        pSurface = 0;
        FS.r_close(_fs);
    }
    else
    {
        u32 mem = 0;
        pSurface = RImplementation.texture_load(cName.c_str(), mem, desc);
        if (pSurface)
            flags.MemoryUsage = mem;
    }

    PostLoad();
}

void CTexture::Unload()
{
    ZoneScoped;

    flags.bLoaded = FALSE;
    if (!seqDATA.empty())
    {
        for (GLuint surface : seqDATA)
            vk_texture_destroy(surface);
        seqDATA.clear();
        pSurface = 0;
    }

    // Текстуры «$user$» принадлежат целям (CRT): цель сама их и удалит. GL-рендер
    // удалял имя в любом случае; для таблицы, где имя значит конкретный ресурс,
    // это было бы удалением чужого.
    const bool owned = !cName.size() || 0 != strncmp(cName.c_str(), "$user$", sizeof("$user$") - 1);
#if defined(XR_PLATFORM_ANDROID)
    if (pSurface == g_vk_pending_surface)
        pSurface = 0; // общая серая заглушка не принадлежит текстуре
    vk_preview = false;
    vk_load_pending = false;
    vk_defer_since = 0;
#endif
    if (owned)
        vk_texture_destroy(pSurface);
    pSurface = 0;
    pBuffer = 0;

    // Сначала останавливается декодер (он пишет в буфер), потом уходит буфер.
    xr_delete(pTheora);
#if defined(XR_PLATFORM_ANDROID)
    release_video_source(this);
#endif

    bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_load);
}

void CTexture::desc_update()
{
    desc_cache = pSurface;
    vk_texture info;
    if (pSurface && vk_texture_info(pSurface, info))
    {
        m_width = GLint(info.width);
        m_height = GLint(info.height);
    }
}

void CTexture::video_Play(BOOL looped, u32 _time)
{
    if (pTheora)
        pTheora->Play(looped, _time != 0xFFFFFFFF ? (m_play_time = _time) : Device.dwTimeContinual);
}

void CTexture::video_Pause(BOOL state) const
{
    if (pTheora)
        pTheora->Pause(state);
}

void CTexture::video_Stop() const
{
    if (pTheora)
        pTheora->Stop();
}

BOOL CTexture::video_IsPlaying() const
{
    return pTheora ? pTheora->IsPlaying() : FALSE;
}
} // namespace xray::render::RENDER_NAMESPACE
