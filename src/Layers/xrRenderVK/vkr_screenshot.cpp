#include "stdafx.h"

#include "xrEngine/xrImage_Resampler.h"
#include "xrEngine/AndroidOverride.h"
#include "xrEngine/IGame_Level.h"
#include "xrEngine/CameraManager.h"
#if defined(XR_PLATFORM_ANDROID)
ENGINE_API void android_restart_process_public();
#endif
#include "Layers/xrRenderGL/glr_screenshot.h"

#include <gli/gli.hpp>

#include <atomic>
#include <thread>
#include <memory>

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
constexpr u32 GAMESAVE_SIZE = 128;

// Имя файла и признак заказа: снимок для сохранения делается в конце кадра, а
// заказывают его посреди, как и у GL-рендера.
string_path s_gamesave_name{};
bool s_gamesave_pending = false;
// Обычный снимок тоже ждёт конца кадра: итоговый проход мог рисоваться прямо
// в экран, мимо цели вывода, и кадра в ней нет (vk_direct).
bool s_normal_pending = false;
// Сколько кадров ещё ждать после заказа, прежде чем читать цель (см. ScreenshotCaptureGameSave).
int s_capture_delay = 0;

// Кадр целиком, как он лежит в цели: RGBA8, строка 0 -- нижняя.
bool read_frame(xr_vector<u8>& rgba, u32& width, u32& height)
{
    return vk_backend_read_target(RCache.get_present_FB(), width, height, rgba);
}

// Снимок пишется в TGA, а не в JPEG.
//
// libjpeg под Android в этой сборке не собирается (JPEG_FOUND FALSE в
// XRay.Android.cmake), поэтому Image::SaveJPEG возвращает отказ -- и у
// GL-рендера тоже. TGA не требует ничего: восемнадцать байт заголовка и строки
// как есть. Начало у него в левом нижнем углу -- ровно так цель и лежит.
bool save_tga(IWriter& writer, const xr_vector<u8>& rgba, u32 width, u32 height)
{
    if (!width || !height || rgba.size() < size_t(width) * height * 4)
        return false;

    u8 header[18]{};
    header[2] = 2; // без сжатия, полный цвет
    header[12] = u8(width & 0xFF);
    header[13] = u8((width >> 8) & 0xFF);
    header[14] = u8(height & 0xFF);
    header[15] = u8((height >> 8) & 0xFF);
    header[16] = 24;
    writer.w(header, sizeof(header));

    xr_vector<u8> row(size_t(width) * 3);
    for (u32 y = 0; y < height; ++y)
    {
        const u8* src = &rgba[size_t(y) * width * 4];
        for (u32 x = 0; x < width; ++x)
        {
            row[size_t(x) * 3 + 0] = src[size_t(x) * 4 + 2]; // TGA хранит BGR
            row[size_t(x) * 3 + 1] = src[size_t(x) * 4 + 1];
            row[size_t(x) * 3 + 2] = src[size_t(x) * 4 + 0];
        }
        writer.w(row.data(), u32(row.size()));
    }
    return true;
}

struct ShotJob
{
    std::thread worker;
    ~ShotJob()
    {
        if (worker.joinable())
            worker.detach();
    }
    std::atomic<bool> done{ false };
    string_path name{};
    xr_vector<u8> rgba;
    u32 w = 0, h = 0;
    vk_readback frame; // кадр ещё едет с видеочипа
    std::vector<char> mem;
};
std::unique_ptr<ShotJob> s_job;

// Дописывает снимок: ждёт фоновую работу (wait) или берёт, только если она закончена.
void shot_finish(bool wait)
{
    if (!s_job)
        return;
    if (!wait && !s_job->done)
        return;
    if (s_job->worker.joinable())
        s_job->worker.join();
    vk_backend_readback_free(s_job->frame);
    if (s_job->mem.empty())
        Log("! Vulkan: не удалось собрать снимок для сохранения");
    else if (IWriter* fs = FS.w_open(s_job->name))
    {
        fs->w(s_job->mem.data(), u32(s_job->mem.size()));
        FS.w_close(fs);
    }
    else
        Msg("! Vulkan: не удалось записать снимок сохранения: %s", s_job->name);
    s_job.reset();
}

void shot_poll() { shot_finish(false); }
void shot_flush() { shot_finish(true); }
} // namespace

void CRender::Screenshot(ScreenshotMode mode /*= SM_NORMAL*/, pcstr name /*= nullptr*/)
{
    switch (mode)
    {
    case SM_NORMAL:
        s_normal_pending = true;
        g_vk_capture_pending = true;
        s_capture_delay = 1;
        break;

    case SM_FOR_GAMESAVE:
        xr_strcpy(s_gamesave_name, name ? name : "");
        s_gamesave_pending = s_gamesave_name[0] != 0;
        g_vk_capture_pending = g_vk_capture_pending || s_gamesave_pending;
        if (s_gamesave_pending)
            s_capture_delay = 1;
        break;

    default:
        VERIFY(!"CRender::Screenshot: такой снимок Vulkan-рендер не делает.");
    }
}

// Обычный снимок -- в файл рядом с игровыми данными.
static void screenshot_normal()
{
    {
        xr_vector<u8> rgba;
        u32 w = 0, h = 0;
        if (!read_frame(rgba, w, h))
        {
            Log("! Vulkan: не удалось прочитать кадр для снимка");
            return;
        }

        string64 time;
        string_path buf;
        xr_sprintf(buf, sizeof(buf), "ss_%s_%s_(%s).tga", Core.UserName, timestamp(time),
            g_pGameLevel ? g_pGameLevel->name().c_str() : "mainmenu");

        // На Android $screenshots$ лежит в папке данных игрока (при включённых модах --
        // STALKER/<игра> в общей памяти) и синхронизируется со второй папкой
        // (решение пользователя 3.10).
        IWriter* fs = FS.w_open("$screenshots$", buf);
        if (!fs)
        {
            Log("! Vulkan: не удалось создать файл снимка");
            return;
        }

        if (save_tga(*fs, rgba, w, h))
            Msg("* Vulkan: снимок записан -- %s (%ux%u)", buf, w, h);
        else
            Log("! Vulkan: не удалось записать снимок");
        FS.w_close(fs);
#if defined(XR_PLATFORM_ANDROID)
        android_appdata_sync(false);
#endif
    }
}

// Диагностика чёрного экрана в меню (Android 16, 6.11): игрок без консоли, журнал -- единственный путь. Несколько раз в
// первые минуты работы читаем готовый кадр цели вывода и пишем, пуст ли он, рядом -- состояние поверхности и показа.
// Кадр чёрный -- ошибка рисования; кадр есть, а на экране чёрный -- ошибка вывода (поворот, размер, показ).
// vk_output_diag 0 -- выключить.
int g_vk_output_diag = 1;

#if defined(XR_PLATFORM_ANDROID)
// Сторож чёрного кадра: меню не бывает целиком чёрным. Два чёрных снимка подряд -- пробуем запасные пути Vulkan, по
// одному на перезапуск: 1) классические проходы (vk_force_legacy.txt), 2) Vulkan 1.0 (vk_force_api10.txt). Стадия --
// в vk_black_stage.txt; после двух попыток оставляем как есть (чтобы не перезапускать вечно).
static void vk_black_frame_escalate()
{
    string_path stage_file, marker;
    android_files_path(stage_file, sizeof stage_file, "vk_black_stage.txt");
    if (!stage_file[0])
        return;
    int stage = 0;
    if (FILE* f = fopen(stage_file, "rb"))
    {
        if (fscanf(f, "%d", &stage) != 1)
            stage = 0;
        fclose(f);
    }
    if (stage >= 2 || (stage == 0 && HW.legacyRendering))
    {
        // Запасной путь уже идёт (или обе попытки сделаны): следующий шаг -- сразу Vulkan 1.0, если он ещё не был.
        if (stage >= 2)
        {
            Msg("! Сторож чёрного кадра: кадр чёрный, запасные пути исчерпаны (стадия %d) -- оставляем как есть", stage);
            return;
        }
        stage = 1;
    }
    android_files_path(marker, sizeof marker, stage == 0 ? "vk_force_legacy.txt" : "vk_force_api10.txt");
    if (!marker[0])
        return;
    if (FILE* f = fopen(marker, "wb"))
    {
        fputs("blackframe_watchdog\n", f);
        fclose(f);
    }
    if (FILE* f = fopen(stage_file, "wb"))
    {
        fprintf(f, "%d\n", stage + 1);
        fclose(f);
    }
    Msg("! Сторож чёрного кадра: два чёрных снимка меню подряд -- %s на следующем запуске, перезапуск процесса (стадия %d из 2)",
        stage == 0 ? "запасной путь Vulkan" : "путь Vulkan 1.0", stage + 1);
    FlushLog();
    android_restart_process_public();
}
#endif

static void vk_output_diag_tick()
{
    static u32 calls = 0;
    static u32 next = 150; // ~ через 2-3 с после показа первого кадра
    static int stage = 0, count = 0;
    // Первые 10 снимков -- подробные; дальше раз в ~минуту, пока идёт игра: чёрный кадр посреди игры (финал ЗП)
    // иначе остался бы без следа в журнале.
    if (!g_vk_output_diag || count >= 200)
        return;
    ++calls;
    if (stage == 0)
    {
        if (calls < next || s_gamesave_pending || s_normal_pending || s_capture_delay > 0)
            return;
        // Просим кадр не в экран, а в цель вывода (как при снимке): в следующем кадре она будет заполнена.
        g_vk_capture_pending = true;
        stage = 1;
        return;
    }
    if (stage == 1)
    {
        stage = 2; // этот кадр рисуется в цель (флаг сбросит ScreenshotCaptureGameSave)
        return;
    }
    // Кадр, нарисованный в цель, был прошлым (с флагом съёмки); этот кадр может снова идти прямо в экран -- цель при этом
    // хранит прежний кадр, и читать её можно: именно его мы и просили.
    stage = 0;
    next = calls + (count < 4 ? 300 : count < 10 ? 1200 : 3600);
    ++count;
    xr_vector<u8> rgba;
    u32 w = 0, h = 0;
    char state[420];
    vk_backend_output_diag(state, sizeof state);
    if (!read_frame(rgba, w, h) || !w || !h)
    {
        Msg("* Диагностика вывода #%d: цель кадра не прочитана | %s", count, state);
        return;
    }
    u64 sum = 0, n = 0, lit = 0;
    u32 vmax = 0;
    for (u32 y = 0; y < h; y += 16)
        for (u32 x = 0; x < w; x += 16)
        {
            const u8* p = &rgba[(size_t(y) * w + x) * 4];
            const u32 m = std::max(p[0], std::max(p[1], p[2]));
            sum += (p[0] + p[1] + p[2]) / 3;
            lit += m > 8;
            vmax = std::max(vmax, m);
            ++n;
        }
    const u8* c = &rgba[(size_t(h / 2) * w + w / 2) * 4];
    Msg("* Диагностика вывода #%d: кадр %ux%u, средняя яркость %.1f, непустых отсчётов %.1f%%, максимум %u, центр %u,%u,%u | %s",
        count, w, h, n ? double(sum) / double(n) : 0.0, n ? 100.0 * double(lit) / double(n) : 0.0, vmax, c[0], c[1], c[2], state);
    if (vmax <= 8 && lit == 0 && g_pGameLevel)
    {
        Msg("! Чёрный кадр посреди игры -- действующие эффекторы:");
        g_pGameLevel->Cameras().LogActive();
    }
#if defined(XR_PLATFORM_ANDROID)
    // Меню (уровня нет) полностью чёрное два снимка подряд -- ошибка рисования на этом драйвере.
    static int black_run = 0;
    if (vmax == 0 && lit == 0 && !g_pGameLevel)
    {
        if (++black_run >= 2)
            vk_black_frame_escalate();
    }
    else
        black_run = 0;
#endif
}

void ScreenshotCaptureGameSave()
{
    struct diag_guard
    {
        ~diag_guard() { vk_output_diag_tick(); }
    } diag_guard_obj;
    // Заказ пришёл, когда итоговый проход уже рисовался прямо в экран, --
    // снимаем в следующем кадре: в нём цель вывода будет заполнена.
    if (vk_backend_direct_active())
        return;
    // Цель вывода читается отдельной командой, а команды этого кадра ещё не
    // ушли на видеочип: в ней лежит кадр, готовый до него, а при прямом выводе
    // в экран -- кадр давности последней съёмки (на сохранении через меню --
    // давний кадр). Поэтому читаем в кадре после заказанного: к его началу
    // нужный кадр уже отправлен, а флаг съёмки всё ещё не даёт рисовать
    // мимо цели.
    if (s_capture_delay > 0)
    {
        --s_capture_delay;
        return;
    }
    if (s_normal_pending)
    {
        s_normal_pending = false;
        screenshot_normal();
    }
    g_vk_capture_pending = false;
    if (!s_gamesave_pending)
        return;
    s_gamesave_pending = false;

    // Дальше -- в фоне (решение пользователя 3.10: сохранение без фриза): сжатие
    // кадра, сборка DDS. Файл пишется из основного потока, когда всё готово
    // (s_shot_poll, его зовёт GamePersistent каждый кадр).
    shot_finish(true); // прежний снимок, если ещё идёт
    s_job = std::make_unique<ShotJob>();
    xr_strcpy(s_job->name, s_gamesave_name);
    // Ждёт видеочип фоновый поток: ожидание здесь останавливало игру на 100-150 мс при каждом сохранении.
    if (!vk_backend_readback_start(RCache.get_present_FB(), s_job->w, s_job->h, s_job->frame) || !s_job->w || !s_job->h)
    {
        vk_backend_readback_free(s_job->frame);
        s_job.reset();
        return;
    }
    ShotJob* job = s_job.get();
    job->worker = std::thread([job] {
        if (!vk_backend_readback_wait(job->frame, job->rgba))
        {
            job->done = true;
            return;
        }
        // Уменьшаем качественным фильтром: двадцатикратное сжатие одним билинейным
        // проходом даёт кашу, а снимок делается раз в сохранение.
        xr_vector<u32> small(size_t(GAMESAVE_SIZE) * GAMESAVE_SIZE);
        imf_Process(small.data(), GAMESAVE_SIZE, GAMESAVE_SIZE, reinterpret_cast<u32*>(job->rgba.data()), job->w,
            job->h, imf_lanczos3);

        gli::texture2d texture(gli::FORMAT_RGBA8_UNORM_PACK8,
            gli::texture2d::extent_type(GAMESAVE_SIZE, GAMESAVE_SIZE), 1);
        u32* dst = static_cast<u32*>(texture.data());
        for (u32 y = 0; y < GAMESAVE_SIZE; ++y)
        {
            // Строки цели идут снизу вверх, DDS хранит сверху вниз; альфа в цели
            // произвольная, а картинку предпросмотра рисуют непрозрачной.
            const u32* src = &small[size_t(GAMESAVE_SIZE - 1 - y) * GAMESAVE_SIZE];
            u32* row = dst + size_t(y) * GAMESAVE_SIZE;
            for (u32 x = 0; x < GAMESAVE_SIZE; ++x)
                row[x] = src[x] | 0xff000000;
        }
        if (!gli::save_dds(texture, job->mem))
            job->mem.clear();
        job->rgba.clear();
        job->rgba.shrink_to_fit();
        job->done = true;
    });
#if defined(XR_PLATFORM_ANDROID)
    g_android_shot_poll = &shot_poll;
    android_add_flush_hook(&shot_flush);
#endif
}
} // namespace xray::render::RENDER_NAMESPACE
