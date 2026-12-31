////////////////////////////////////////////////////////////////////////////
//	Module 		: alife_storage_manager.cpp
//	Created 	: 25.12.2002
//  Modified 	: 12.05.2004
//	Author		: Dmitriy Iassenev
//	Description : ALife Simulator storage manager
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "alife_storage_manager.h"
#include "alife_simulator_header.h"
#include "alife_time_manager.h"
#include "alife_spawn_registry.h"
#include "alife_object_registry.h"
#include "alife_graph_registry.h"
#include "alife_group_registry.h"
#include "alife_registry_container.h"
#include "xrServer.h"
#include "Level.h"
#include "saved_game_wrapper.h"
#include "xrEngine/IGame_Persistent.h"
#include "autosave_manager.h"
#include "xrCore/LocatorAPI.h"

using namespace ALife;

extern string_path g_last_saved_game;

void alife_finish_pending_save();
CALifeStorageManager::~CALifeStorageManager() { alife_finish_pending_save(); }

#if defined(XR_PLATFORM_ANDROID)
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <thread>
#include <atomic>
#include <vector>
#include <memory>

namespace
{
// Сохранение без фриза (решение пользователя 3.10): состояние мира
// сериализуется в основном потоке (быстро), а тяжёлое сжатие идёт в фоновом
// потоке; файл записывается и регистрируется в основном потоке, когда сжатие
// готово. Новая загрузка/сохранение сначала дожидаются фонового потока.
struct PendingSave
{
    std::thread worker;
    ~PendingSave()
    {
        // Выход через exit() с идущим потоком -- std::terminate; поток всё равно умрёт вместе с процессом.
        if (worker.joinable())
            worker.detach();
    }
    std::atomic<bool> done{ false };
    bool active = false;
    std::vector<u8> source;
    void* dest = nullptr;
    u32 dest_count = 0;
    u32 source_count = 0;
    string_path file;
    string_path slash_file; // тот же путь с прямыми косыми -- для открытия и stat
    string_path name;
    bool ok = false;
    int err = 0;
};
PendingSave g_pending;

void finish_pending_save_impl()
{
    if (!g_pending.active)
        return;
    if (g_pending.worker.joinable())
        g_pending.worker.join();
    g_pending.active = false;
    g_pending.done = false;
    // Файл уже записан фоновым потоком; здесь он только попадает в реестр ФС.
    if (g_pending.ok && FS.register_written_file(g_pending.slash_file))
    {
        Msg("* Game %s is successfully saved to file %s", g_pending.name, g_pending.file);
        android_appdata_sync(false);
    }
    else
        Msg("! Cannot write saved game %s (errno %d)", g_pending.file, g_pending.err);
    xr_free(g_pending.dest);
    g_pending.dest = nullptr;
    g_pending.source.clear();
    g_pending.source.shrink_to_fit();
}
} // namespace

void alife_finish_pending_save()
{
    finish_pending_save_impl();
}

// true, если фоновая запись закончилась и можно её завершить без ожидания
void alife_poll_pending_save()
{
    if (g_pending.active && g_pending.done)
        finish_pending_save_impl();
}
#else
void alife_finish_pending_save() {}
void alife_poll_pending_save() {}
#endif

#if defined(XR_PLATFORM_ANDROID)
// Погода сохранения (24.10): скрипты уровня при загрузке выбирают погоду заново по своим условиям (bind_stalker ->
// WeatherManager:reset), и дождь из сохранения сменялся ясной. Погода пишется рядом с сохранением
// («<имя>.weather», формат сохранения не меняется) и возвращается после загрузки (CLevel::OnFrame).
shared_str g_android_pending_weather;

static void android_save_weather_write(pcstr save_file)
{
    if (!g_pGamePersistent)
        return;
    const shared_str weather = g_pGamePersistent->Environment().GetWeather();
    if (!weather.size())
        return;
    string_path path;
    strconcat(sizeof(path), path, save_file, ".weather");
    if (IWriter* w = FS.w_open(path))
    {
        w->w_stringZ(weather);
        FS.w_close(w);
    }
}

static void android_save_weather_read(pcstr save_file)
{
    g_android_pending_weather = nullptr;
    string_path path;
    strconcat(sizeof(path), path, save_file, ".weather");
    // Имя сохранения с русскими буквами лежит на диске в UTF-8, а в движке -- в cp1251: FS.exist его находит, а
    // FS.r_open открывал по cp1251-пути и падал («can't open file», 25.10, Poco X4 GT, «прибытие на «Янов»»).
    // Читаем тем же путём, что и сам файл сохранения (FS.open_path), и без вылета, если файла нет.
    string_path real;
    if (!FS.open_path(path, real))
        return;
    const int fd = ::open(real, O_RDONLY);
    if (fd < 0)
        return;
    char buf[256];
    const ssize_t got = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    if (got <= 0)
        return;
    buf[got] = 0;
    shared_str weather = buf;
    g_android_pending_weather = weather;
    Msg("* Погода сохранения: %s", weather.c_str());
}
#endif

void CALifeStorageManager::save(LPCSTR save_name_no_check, bool update_name)
{
    CTimer save_timer;
    save_timer.Start();
#if defined(XR_PLATFORM_ANDROID)
    xr_mark_event("сохранение %s", save_name_no_check ? save_name_no_check : "?");
    xr_mark_cur(4, "сохранение", 0);
#endif
    pcstr gameSaveExtension = SAVE_EXTENSION;
    if (ShadowOfChernobylMode || ClearSkyMode)
        gameSaveExtension = SAVE_EXTENSION_LEGACY;

    alife_finish_pending_save();
    LPCSTR game_saves_path = FS.get_path("$game_saves$")->m_Path;

    string_path save_name;
    strncpy_s(save_name, sizeof(save_name), save_name_no_check,
        sizeof(save_name) - 5 - xr_strlen(gameSaveExtension) - xr_strlen(game_saves_path));

    xr_strcpy(g_last_saved_game, save_name);

    string_path saveBackup;
    xr_strcpy(saveBackup, m_save_name);
    if (save_name[0])
    {
        strconcat(sizeof(m_save_name), m_save_name, save_name, gameSaveExtension);
    }
    else
    {
        if (!xr_strlen(m_save_name))
        {
            Log("There is no file name specified!");
            return;
        }
    }

	//Alundaio: To get the savegame fname to make our own custom save states
    luabind::functor<void> funct1;
    if (GEnv.ScriptEngine->functor("alife_storage_manager.CALifeStorageManager_before_save", funct1))
        funct1((pcstr)m_save_name);
	//-Alundaio

    u32 source_count;
    u32 dest_count;
    void* dest_data;
    {
        CMemoryWriter stream;
        header().save(stream);
        time_manager().save(stream);
        spawns().save(stream);
        objects().save(stream);
        registry().save(stream);

        source_count = stream.tell();
        void* source_data = stream.pointer();
#if defined(XR_PLATFORM_ANDROID)
        g_pending.source.assign((u8*)source_data, (u8*)source_data + source_count);
        dest_data = nullptr;
        dest_count = 0;
#else
        dest_count = rtc_csize(source_count);
        dest_data = xr_malloc(dest_count);
        dest_count = rtc_compress(dest_data, dest_count, source_data, source_count);
#endif
    }

    string_path temp;
    FS.update_path(temp, "$game_saves$", m_save_name);
#if defined(XR_PLATFORM_ANDROID)
    // Прежние сохранения лежат в нижнем регистре; новое с тем же именем не
    // должно стоять в списке рядом с ним вторым экземпляром -- старое убираем.
    {
        // Пишем под точным именем (update_path вернул бы путь старого,
        // нижнерегистрового файла).
        strconcat(sizeof(temp), temp, game_saves_path, m_save_name);
        string_path lowered;
        xr_strcpy(lowered, temp);
        if (pstr name = strrchr(lowered, 92))
            xr_strlwr(name + 1);
        else
            xr_strlwr(lowered);
        // Путь с обратными косыми -- stat по нему не найдёт файл, ищем в реестре ФС.
        if (xr_strcmp(lowered, temp) != 0 && FS.exist(lowered))
            FS.file_delete(lowered);
    }
#endif
#if defined(XR_PLATFORM_ANDROID)
    android_save_weather_write(temp);
    static bool flush_registered = false;
    if (!flush_registered)
    {
        flush_registered = true;
        android_add_flush_hook(&alife_finish_pending_save);
    }
    g_pending.source_count = source_count;
    xr_strcpy(g_pending.file, temp);
    xr_strcpy(g_pending.name, m_save_name);
    g_pending.active = true;
    g_pending.done = false;
    xr_strcpy(g_pending.slash_file, temp);
    for (char* c = g_pending.slash_file; *c; ++c)
        if (*c == 92)
            *c = 47;
    g_pending.ok = false;
    g_pending.err = 0;
    g_pending.worker = std::thread([] {
        // Сжатие и запись -- в фоне: основной поток не ждёт ни процессор, ни память.
        const u32 src = g_pending.source_count;
        u32 cap = rtc_csize(src);
        void* d = xr_malloc(cap);
        g_pending.dest_count = rtc_compress(d, cap, g_pending.source.data(), src);
        g_pending.dest = d;
        std::string tmp = std::string(g_pending.slash_file) + ".tmp~";
        if (FILE* f = fopen(tmp.c_str(), "wb"))
        {
            const u32 head[3] = { u32(-1), u32(ALIFE_VERSION), src };
            bool ok = fwrite(head, sizeof head, 1, f) == 1 &&
                fwrite(d, 1, g_pending.dest_count, f) == g_pending.dest_count;
            ok = (fclose(f) == 0) && ok;
            if (ok && rename(tmp.c_str(), g_pending.slash_file) == 0)
            {
                // Общая память Android при замене файла оставляет ему старое время
                // изменения -- «Последнее сохранение» брало бы не это; ставим текущее.
                utimensat(AT_FDCWD, g_pending.slash_file, nullptr, 0);
                g_pending.ok = true;
            }
            else
            {
                g_pending.err = errno;
                remove(tmp.c_str());
            }
        }
        else
            g_pending.err = errno;
        g_pending.done = true;
    });
#else
    IWriter* writer = FS.w_open(temp);
    if (!writer || !writer->valid())
    {
        Msg("! Cannot open savegame file '%s'", temp);
        if (writer)
            FS.w_close(writer);
        xr_free(dest_data);
        if (!update_name)
            xr_strcpy(m_save_name, saveBackup);
        return;
    }
    writer->w_u32(u32(-1));
    writer->w_u32(ALIFE_VERSION);

    writer->w_u32(source_count);
    writer->w(dest_data, dest_count);
    xr_free(dest_data);
    FS.w_close(writer);
#endif
#ifdef DEBUG
    Msg("* Game %s is successfully saved to file '%s' (%d bytes compressed to %d)", m_save_name, temp, source_count,
        dest_count + 4);
#else // DEBUG
    Msg("* Game %s is successfully saved to file '%s'", m_save_name, temp);
#endif // DEBUG

	//Alundaio: To get the savegame fname to make our own custom save states
    luabind::functor<void> funct2;
    if (GEnv.ScriptEngine->functor("alife_storage_manager.CALifeStorageManager_save", funct2))
        funct2((pcstr)m_save_name);
    //-Alundaio

    if (!update_name)
        xr_strcpy(m_save_name, saveBackup);
#if defined(XR_PLATFORM_ANDROID)
    Msg("* Сохранение: основной поток занят %.0f мс", save_timer.GetElapsed_sec() * 1000.f);
#endif
}

void CALifeStorageManager::load(void* buffer, const u32& buffer_size, LPCSTR file_name)
{
	//Alundaio: So we can get the fname to make our own custom save states
    luabind::functor<void> funct;
    if (GEnv.ScriptEngine->functor("alife_storage_manager.CALifeStorageManager_load", funct))
        funct(file_name);
	//-Alundaio

    IReader source(buffer, buffer_size);
    header().load(source);
    time_manager().load(source);
    spawns().load(source, file_name);
    graph().on_load();
    objects().load(source);

    VERIFY(can_register_objects());
    can_register_objects(false);

    for (auto& object : objects().objects())
    {
        ALife::_OBJECT_ID id = object.second->ID;
        object.second->ID = server().PerformIDgen(id);
        VERIFY(id == object.second->ID);
        register_object(object.second, false);
    }

    registry().load(source);

    can_register_objects(true);

    for (auto& object : objects().objects())
        object.second->on_register();

    if (!g_pGameLevel)
        return;

    Level().autosave_manager().on_game_loaded();

	//Neloreck: For consistency with before/after save callbacks.
    luabind::functor<void> funct2;
    if (GEnv.ScriptEngine->functor("alife_storage_manager.CALifeStorageManager_after_load", funct2))
        funct2(file_name);
	//-Neloreck
}

bool CALifeStorageManager::load(LPCSTR save_name_no_check)
{
    alife_finish_pending_save();
#if defined(XR_PLATFORM_ANDROID)
    xr_mark_event("загрузка сохранения %s", save_name_no_check ? save_name_no_check : "?");
    xr_mark_cur(4, "загрузка сохранения", 0);
#endif
    pcstr gameSaveExtension = SAVE_EXTENSION;
    if (ShadowOfChernobylMode || ClearSkyMode)
        gameSaveExtension = SAVE_EXTENSION_LEGACY;

    LPCSTR game_saves_path = FS.get_path("$game_saves$")->m_Path;

    string_path save_name;
    strncpy_s(save_name, sizeof(save_name), save_name_no_check,
        sizeof(save_name) - 5 - xr_strlen(gameSaveExtension) - xr_strlen(game_saves_path));

    CTimer timer;
    timer.Start();

    string_path saveBackup;
    xr_strcpy(saveBackup, m_save_name);
    if (!save_name[0])
    {
        if (!xr_strlen(m_save_name))
        {
            Log("There is no file name specified!");
            return false;
        }
    }
    else
    {
        strconcat(sizeof(m_save_name), m_save_name, save_name, gameSaveExtension);
    }
    string_path file_name;
    FS.update_path(file_name, "$game_saves$", m_save_name);

    xr_strcpy(g_last_saved_game, save_name);
    xrDebug::SetBugReportFile(file_name);

#if defined(XR_PLATFORM_ANDROID)
    // Сохранение читаем обычным read(), а не отображением в память (FS.r_open отображает файлы больше 16 КБ):
    // в общей папке (/storage/emulated/0, FUSE) сохранение, только что записанное при переходе на другой уровень,
    // через отображение читалось испорченным -- «version mismatch or corrupted», затем попытка создать новую игру
    // с именем сохранения и вылет «Can't find spawn file» (19.10, Xiaomi 14, Свалка -> Кордон). Заголовок
    // проверяем сразу и при неудаче читаем ещё раз, с паузой: в журнал -- сколько байт пришло.
    xr_vector<u8> save_bytes;
    {
        // Путь -- тот же, что открыл бы FS.r_open (имена сохранений в cp1251, регистр, подмена модов): свой путь
        // из file_name с русским именем не открывался, и загрузка «тест» падала (19.10, патч _m).
        string_path path{};
        const bool have_path = FS.open_path(file_name, path);
        for (int attempt = 1; attempt <= 3; ++attempt)
        {
            save_bytes.clear();
            const int fd = have_path ? ::open(path, O_RDONLY) : -1;
            if (fd >= 0)
            {
                struct stat st{};
                if (fstat(fd, &st) == 0 && st.st_size > 0)
                {
                    save_bytes.resize(size_t(st.st_size));
                    size_t got = 0;
                    while (got < save_bytes.size())
                    {
                        const ssize_t r = ::read(fd, save_bytes.data() + got, save_bytes.size() - got);
                        if (r <= 0)
                            break;
                        got += size_t(r);
                    }
                    save_bytes.resize(got);
                }
                ::close(fd);
            }
            else if (IReader* r = FS.r_open(file_name))
            {
                // Не открылось напрямую -- как прежде, через файловую систему движка.
                save_bytes.assign((const u8*)r->pointer(), (const u8*)r->pointer() + r->length());
                FS.r_close(r);
            }
            if (!save_bytes.empty())
            {
                IReader probe(save_bytes.data(), save_bytes.size());
                if (CSavedGameWrapper::valid_saved_game(probe))
                    break;
            }
            Msg("! Сохранение прочитано не так (попытка %d, %u байт, путь %s): [%s]", attempt, u32(save_bytes.size()),
                have_path ? "есть" : "нет", file_name);
            if (attempt < 3)
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
    }
    IReader* stream = save_bytes.empty() ? nullptr : xr_new<IReader>(save_bytes.data(), save_bytes.size());
#else
    IReader* stream = FS.r_open(file_name);
#endif
    if (!stream)
    {
        Msg("* Cannot open saved game %s", file_name);
        xr_strcpy(m_save_name, saveBackup);
        return false;
    }

    constexpr pcstr mismatch = "Saved game version mismatch or saved game is corrupted";
    const bool gameSaveIsValid = CSavedGameWrapper::valid_saved_game(*stream);
    VERIFY3(gameSaveIsValid, mismatch, file_name);

    if (!gameSaveIsValid)
    {
        Msg("! %s [%s]", mismatch, file_name);

        xr_strcpy(m_save_name, saveBackup);
        return false;
    }

    string512 temp;
    strconcat(temp, StringTable().translate("st_loading_saved_game").c_str(),
        " \"", save_name, gameSaveExtension, "\"");

    g_pGamePersistent->LoadTitle(temp);
#if defined(XR_PLATFORM_ANDROID)
    android_save_weather_read(file_name);
#endif

#if defined(XR_PLATFORM_ANDROID)
    // Сохранение распаковывается ДО выгрузки текущей игры: испорченный или оборванный файл (карта памяти, пустое
    // место, выключение во время записи) раньше доходил до выгрузки, чтения мусора и падения, а теперь --
    // сообщение и возврат в то, что было. Заголовок проверяет только первые восемь байт.
    const u32 source_count = stream->r_u32();
    void* source_data = nullptr;
    constexpr u32 MAX_SAVE_BYTES = 512u * 1024u * 1024u;
    bool payload_ok = stream->length() > 3 * sizeof(u32) && source_count >= 64 && source_count <= MAX_SAVE_BYTES;
    if (payload_ok)
    {
        source_data = xr_malloc(source_count);
        payload_ok = rtc_decompress(source_data, source_count, stream->pointer(), stream->length() - 3 * sizeof(u32)) ==
            source_count;
    }
    FS.r_close(stream);
    if (!payload_ok)
    {
        Msg("! Сохранение повреждено (содержимое не распаковывается): [%s]", file_name);
        if (source_data)
            xr_free(source_data);
        xr_strcpy(m_save_name, saveBackup);
        return false;
    }
    unload();
    reload(m_section);
    load(source_data, source_count, file_name);
    xr_free(source_data);
#else
    unload();
    reload(m_section);

    const u32 source_count = stream->r_u32();
    void* source_data = xr_malloc(source_count);
    rtc_decompress(source_data, source_count, stream->pointer(), stream->length() - 3 * sizeof(u32));
    FS.r_close(stream);
    load(source_data, source_count, file_name);
    xr_free(source_data);
#endif

    groups().on_after_game_load();

    VERIFY(graph().actor());

    Msg("* Game %s is successfully loaded from file '%s' (%.3fs)", save_name, file_name, timer.GetElapsed_sec());

    return (true);
}

void CALifeStorageManager::save(NET_Packet& net_packet)
{
    prepare_objects_for_save();

    shared_str game_name;
    net_packet.r_stringZ(game_name);
    save(game_name.c_str(), !!net_packet.r_u8());
}

void CALifeStorageManager::prepare_objects_for_save()
{
    Level().ClientSend();
    Level().ClientSave();
}
