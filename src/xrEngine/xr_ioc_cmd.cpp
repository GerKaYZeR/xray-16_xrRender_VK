#include <csignal>
#include "xrCore/Text/StringConversion.hpp"
#include "stdafx.h"
#include "IGame_Level.h"

#include "XR_IOConsole.h"
#include "xr_ioc_cmd.h"

#include "CameraManager.h"
#include "Environment.h"
#include "xr_input.h"
#include "CustomHUD.h"

#include "xr_object.h"
#include "xr_object_list.h"

#include <SDL.h>
#if defined(XR_PLATFORM_ANDROID)
#include <unistd.h> // _exit
#endif

#if defined(XR_PLATFORM_ANDROID)
#include <jni.h>
#include <sys/stat.h>
#include <fcntl.h>
#if defined(XR_PLATFORM_ANDROID)
extern "C" int lj_xr_gc_fastfree;
#endif

// Вызов метода MainActivity без аргументов (для переключателя «Моды»).
static jobject android_activity(JNIEnv*& env)
{
    env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    return env ? static_cast<jobject>(SDL_AndroidGetActivity()) : nullptr;
}

ENGINE_API bool android_activity_call_bool(pcstr method)
{
    JNIEnv* env;
    jobject activity = android_activity(env);
    if (!activity)
        return false;
    bool result = false;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID id = env->GetMethodID(cls, method, "()Z"))
        result = env->CallBooleanMethod(activity, id) == JNI_TRUE;
    if (env->ExceptionCheck())
        env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return result;
}

static void android_activity_call_void(pcstr method)
{
    JNIEnv* env;
    jobject activity = android_activity(env);
    if (!activity)
        return;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID id = env->GetMethodID(cls, method, "()V"))
        env->CallVoidMethod(activity, id);
    if (env->ExceptionCheck())
        env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}

// Вызов метода MainActivity со строкой-аргументом (окна установки модов).
static void android_activity_call_str(pcstr method, pcstr arg)
{
    JNIEnv* env;
    jobject activity = android_activity(env);
    if (!activity)
        return;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID id = env->GetMethodID(cls, method, "(Ljava/lang/String;)V"))
    {
        jstring s = env->NewStringUTF(arg ? arg : "");
        env->CallVoidMethod(activity, id, s);
        env->DeleteLocalRef(s);
    }
    if (env->ExceptionCheck())
        env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}

// Метод MainActivity без аргументов, возвращающий строку (состояние установки мода).
static bool android_activity_get_str(pcstr method, pstr out, size_t size)
{
    JNIEnv* env;
    jobject activity = android_activity(env);
    if (!activity)
        return false;
    bool ok = false;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID id = env->GetMethodID(cls, method, "()Ljava/lang/String;"))
    {
        if (jstring s = static_cast<jstring>(env->CallObjectMethod(activity, id)))
        {
            if (pcstr chars = env->GetStringUTFChars(s, nullptr))
            {
                xr_strcpy(out, size, chars);
                env->ReleaseStringUTFChars(s, chars);
                ok = true;
            }
            env->DeleteLocalRef(s);
        }
    }
    if (env->ExceptionCheck())
        env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return ok;
}
#endif

xr_vector<xr_token> VidQualityToken;

extern xr_vector<xr_token> vid_monitor_token;
extern xr_map<u32, xr_vector<xr_token>> vid_mode_token;

const xr_token vid_bpp_token[] = {{"16", 16}, {"32", 32}, {0, 0}};

void IConsole_Command::InvalidSyntax()
{
    TInfo I;
    Info(I);
    Msg("~ Invalid syntax in call to '%s'", cName);
    Msg("~ Valid arguments: %s", I);
}

//-----------------------------------------------------------------------

void IConsole_Command::add_to_LRU(shared_str const& arg)
{
    if (arg.size() == 0 || bEmptyArgsHandled)
    {
        return;
    }

    bool dup = (std::find(m_LRU.begin(), m_LRU.end(), arg) != m_LRU.end());
    if (!dup)
    {
        m_LRU.push_back(arg);
        if (m_LRU.size() > LRU_MAX_COUNT)
        {
            m_LRU.erase(m_LRU.begin());
        }
    }
}

void IConsole_Command::add_LRU_to_tips(vecTips& tips)
{
    vecLRU::reverse_iterator it_rb = m_LRU.rbegin();
    vecLRU::reverse_iterator it_re = m_LRU.rend();
    for (; it_rb != it_re; ++it_rb)
    {
        tips.push_back((*it_rb));
    }
}

// =======================================================

class CCC_Quit : public IConsole_Command
{
public:
    CCC_Quit(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
    virtual void Execute(pcstr args)
    {
        // TerminateProcess(GetCurrentProcess(),0);
        Console->Hide();
#if defined(XR_PLATFORM_ANDROID)
        // Выход -- сразу (решение пользователя). Обычный путь разбирает уровень
        // и освобождает всё по одному -- несколько секунд, которые система всё
        // равно сделала бы за нас. Всё, что должно остаться, -- настройки и
        // журнал -- пишется здесь; сохранения и раскладка кнопок записаны раньше.
        //
        // Процесс завершает MainActivity.exitAnimated -- после системной
        // анимации сворачивания (окно уходит в ярлык, как на жест «домой»).
        // Поток движка тем временем стоит, ничего не рисуя; если Java-сторона
        // по какой-то причине не сработала, выходим сами.
        Console->Execute("cfg_save");
        // Фоновое сохранение и снимок дописываем до синхронизации и до смерти процесса.
        android_flush_pending();
        android_appdata_sync(true);
        Msg("* Выход из игры");
        FlushLog();
        android_activity_call_void("exitAnimated");
        for (int i = 0; i < 30; ++i)
            Sleep(100);
        _exit(0);
#endif
        Engine.Event.Defer("KERNEL:disconnect");
        Engine.Event.Defer("KERNEL:quit");
    }
};
//-----------------------------------------------------------------------
class CCC_DbgStrCheck : public IConsole_Command
{
public:
    CCC_DbgStrCheck(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
    virtual void Execute(pcstr args) { g_pStringContainer->verify(); }
};

class CCC_DbgStrDump : public IConsole_Command
{
public:
    CCC_DbgStrDump(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
    virtual void Execute(pcstr args) { g_pStringContainer->dump(); }
};
//-----------------------------------------------------------------------
class CCC_E_Dump : public IConsole_Command
{
public:
    CCC_E_Dump(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
    virtual void Execute(pcstr args) { Engine.Event.Dump(); }
};
class CCC_E_Signal : public IConsole_Command
{
public:
    CCC_E_Signal(pcstr N) : IConsole_Command(N){};
    virtual void Execute(pcstr args)
    {
        char Event[128], Param[128];
        Event[0] = 0;
        Param[0] = 0;
        sscanf(args, "%[^,],%s", Event, Param);
        Engine.Event.Signal(Event, (u64)Param);
    }
};

//-----------------------------------------------------------------------
class CCC_Help : public IConsole_Command
{
public:
    CCC_Help(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
    virtual void Execute(pcstr args)
    {
        Log("- --- Command listing: start ---");
        for (const auto [name, command] : Console->Commands)
        {
            IConsole_Command& C = *command;
            TStatus status;
            C.GetStatus(status);
            TInfo info;
            C.Info(info);

            Msg("%-20s (%-10s) --- %s", C.Name(), status, info);
        }
        Log("Key: Ctrl + A         === Select all ");
        Log("Key: Ctrl + C         === Copy to clipboard ");
        Log("Key: Ctrl + V         === Paste from clipboard ");
        Log("Key: Ctrl + X         === Cut to clipboard ");
        Log("Key: Ctrl + Z         === Undo ");
        Log("Key: Ctrl + Insert    === Copy to clipboard ");
        Log("Key: Shift + Insert   === Paste from clipboard ");
        Log("Key: Shift + Delete   === Cut to clipboard ");
        Log("Key: Insert           === Toggle mode <Insert> ");
        Log("Key: Back / Delete          === Delete symbol left / right ");

        Log("Key: Up   / Down            === Prev / Next command in tips list ");
        Log("Key: Ctrl + Up / Ctrl + Down === Prev / Next executing command ");
        Log("Key: Left, Right, Home, End {+Shift/+Ctrl}       === Navigation in text ");
        Log("Key: PageUp / PageDown      === Scrolling history ");
        Log("Key: Tab  / Shift + Tab     === Next / Prev possible command from list");
        Log("Key: Enter  / NumEnter      === Execute current command ");

        Log("- --- Command listing: end ----");
    }
};

XRCORE_API void _dump_open_files(int mode);
class CCC_DumpOpenFiles : public IConsole_Command
{
public:
    CCC_DumpOpenFiles(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = false; };
    virtual void Execute(pcstr args)
    {
        int _mode = atoi(args);
        _dump_open_files(_mode);
    }
};

#if defined(XR_PLATFORM_ANDROID)
ENGINE_API int g_profile_auto_login = 1;
#endif

//-----------------------------------------------------------------------
// Extension of the file name itself. strext() takes the last dot of the whole
// path, so "tmp" under a folder with a dot in its name (Android:
// .../app.stalker.callofpripyat/files/_appdata_/tmp, or ~/.local on Linux)
// lost the folder tail and became ".../app.stalker.ltx".
static pstr cfg_name_ext(pstr path)
{
    pstr name = path;
    for (pstr p = path; *p; ++p)
        if (*p == '/' || *p == '\\')
            name = p + 1;
    return strrchr(name, '.');
}

class CCC_SaveCFG : public IConsole_Command
{
public:
    CCC_SaveCFG(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
    virtual void Execute(pcstr args)
    {
        string_path cfg_full_name;
        xr_strcpy(cfg_full_name, (xr_strlen(args) > 0) ? args : Console->ConfigFile);

        bool b_abs_name = xr_strlen(cfg_full_name) > 2 && cfg_full_name[1] == ':';

        if (!b_abs_name)
            FS.update_path(cfg_full_name, "$app_data_root$", cfg_full_name);

        if (pstr ext = cfg_name_ext(cfg_full_name))
            *ext = 0;
        xr_strcat(cfg_full_name, ".ltx");

#if defined(XR_PLATFORM_ANDROID)
        // Не на месте и не зря. Настройки пишутся при каждом уходе в фон, а систему
        // ничто не останавливает убить процесс посреди записи: файл, открытый на месте,
        // остаётся обрезанным, и пропадают рендер, разрешение, управление. Поэтому --
        // во временный файл и переименованием; и если содержимое то же, что на диске,
        // не пишем вовсе.
        {
            CMemoryWriter content;
            for (const auto [name, command] : Console->Commands)
                command->Save(&content);

            string_path path;
            xr_strcpy(path, cfg_full_name);
            for (char* c = path; *c; ++c)
                if (*c == 0x5c)
                    *c = '/';

            bool same = false;
            bool existed = false;
            if (FILE* old = fopen(path, "rb"))
            {
                existed = true;
                xr_vector<u8> bytes(content.size());
                same = fseek(old, 0, SEEK_END) == 0 && size_t(ftell(old)) == bytes.size() && fseek(old, 0, SEEK_SET) == 0 &&
                    fread(bytes.data(), 1, bytes.size(), old) == bytes.size() &&
                    std::memcmp(bytes.data(), content.pointer(), bytes.size()) == 0;
                fclose(old);
            }
            if (same)
                return;

            string_path tmp;
            strconcat(sizeof(tmp), tmp, path, ".tmp~");
            bool ok = false;
            if (FILE* f = fopen(tmp, "wb"))
            {
                ok = fwrite(content.pointer(), 1, content.size(), f) == content.size();
                ok = (fclose(f) == 0) && ok;
            }
            if (ok && rename(tmp, path) == 0)
            {
                // Общая память при замене файла оставляет прежнее время изменения -- синхронизация
                // папок сочла бы новый файл старым.
                utimensat(AT_FDCWD, path, nullptr, 0);
                if (!existed)
                    FS.register_written_file(path);
                Msg("Config-file [%s] saved successfully", cfg_full_name);
            }
            else
            {
                remove(tmp);
                Msg("! Cannot store config file [%s]", cfg_full_name);
            }
            return;
        }
#endif
        bool b_allow = true;
#if defined(XR_PLATFORM_WINDOWS)
        if (FS.exist(cfg_full_name))
            b_allow = SetFileAttributes(cfg_full_name, FILE_ATTRIBUTE_NORMAL);
#endif
        if (b_allow)
        {
            IWriter* F = FS.w_open(cfg_full_name);
            if (!F || !F->valid())
            {
                if (F)
                    FS.w_close(F);
                Msg("! Cannot store config file [%s]", cfg_full_name);
                return;
            }
            for (const auto [name, command] : Console->Commands)
                command->Save(F);
            FS.w_close(F);
            Msg("Config-file [%s] saved successfully", cfg_full_name);
        }
        else
            Msg("! Cannot store config file [%s]", cfg_full_name);
    }
};
CCC_LoadCFG::CCC_LoadCFG(pcstr N) : IConsole_Command(N){};

// Идёт загрузка конфига (user.ltx): команды, которым важно, сам ли игрок их выполнил (r__fog, r2_sun_details).
ENGINE_API int g_console_cfg_loading = 0;

void CCC_LoadCFG::Execute(pcstr args)
{
    Msg("Executing config-script \"%s\"...", args);
    string_path cfg_name;

    xr_strcpy(cfg_name, args);
    if (pstr ext = cfg_name_ext(cfg_name))
        *ext = 0;
    xr_strcat(cfg_name, ".ltx");

    string_path cfg_full_name;

    FS.update_path(cfg_full_name, "$app_data_root$", cfg_name);

    if (!FS.exist(cfg_full_name))
        FS.update_path(cfg_full_name, "$fs_root$", cfg_name);

    if (!FS.exist(cfg_full_name))
        xr_strcpy(cfg_full_name, cfg_name);

    IReader* F = FS.r_open(cfg_full_name);

    string1024 str;
    if (F != nullptr)
    {
        ++g_console_cfg_loading;
#if defined(XR_PLATFORM_ANDROID)
        bool ssao_reset_seen = false;
        bool hands_seen = false;
#endif
        while (!F->eof())
        {
#if defined(XR_PLATFORM_ANDROID)
            // строка длиннее буфера (повреждённый user.ltx) -- пропускаем, а не роняем запуск
            if (!F->try_r_string(str, sizeof(str)))
            {
                Msg("! Конфиг: строка длиннее %d знаков пропущена", (int)sizeof(str));
                continue;
            }
#else
            F->r_string(str, sizeof(str));
#endif
#if defined(XR_PLATFORM_ANDROID)
            if (!strncmp(str, "android_ssao_reset", 18) && strchr(str, '1'))
                ssao_reset_seen = true;
            if (!strncmp(str, "android_hands_shown", 19) && strchr(str, '1'))
                hands_seen = true;
#endif
            if (allow(str))
                Console->Execute(str);
        }
#if defined(XR_PLATFORM_ANDROID)
        // SSAO один раз принудительно выключается у всех (решение 25.10) -- здесь, при чтении пользовательского конфига,
        // до создания рендера: параметры проходов SSAO (opt_data, blur...) считаются при запуске, и выключение из меню
        // действовало только после перезапуска (бетатестеры: «по-прежнему не выключается»).
        if (!ssao_reset_seen && strstr(cfg_name, "user.ltx"))
        {
            Console->Execute("r2_ssao st_opt_off");
            Console->Execute("android_ssao_reset 1");
        }
#endif
#if defined(XR_PLATFORM_ANDROID)
        // Показ рук/оружия (hud_weapon): один раз включается у всех после обновления (решение 18.11: у части игроков он
        // оказался выключен и руки пропали). Дальше выбор игрока сохраняется как есть, в том числе при следующих обновлениях.
        if (!hands_seen && strstr(cfg_name, "user.ltx"))
        {
            Console->Execute("hud_weapon on");
            Console->Execute("android_hands_shown 1");
        }
#endif
        --g_console_cfg_loading;
        FS.r_close(F);
        Msg("[%s] successfully loaded.", cfg_full_name);
    }
    else
    {
        Msg("! Cannot open script file [%s]", cfg_full_name);
    }
}

CCC_LoadCFG_custom::CCC_LoadCFG_custom(pcstr cmd) : CCC_LoadCFG(cmd) { xr_strcpy(m_cmd, cmd); };
bool CCC_LoadCFG_custom::allow(pcstr cmd) { return (cmd == strstr(cmd, m_cmd)); };
//-----------------------------------------------------------------------
class CCC_Start : public IConsole_Command
{
    void parse(pstr dest, pcstr args, pcstr name)
    {
        dest[0] = 0;
        if (strstr(args, name))
            sscanf(strstr(args, name) + xr_strlen(name), "(%[^)])", dest);
    }

    void protect_Name_strlwr(pstr str)
    {
        string4096 out;
        xr_strcpy(out, sizeof(out), str);
        xr_strlwr(str);

        pcstr name_str = "name=";
        pcstr name1 = strstr(str, name_str);
        if (!name1 || !xr_strlen(name1))
        {
            return;
        }
        int begin_p = xr_strlen(str) - xr_strlen(name1) + xr_strlen(name_str);
        if (begin_p < 1)
        {
            return;
        }

        pcstr name2 = strchr(name1, '/');
        int end_p = xr_strlen(str) - ((name2) ? xr_strlen(name2) : 0);
        if (begin_p >= end_p)
        {
            return;
        }
        for (int i = begin_p; i < end_p; ++i)
        {
            str[i] = out[i];
        }
    }

public:
    CCC_Start(pcstr N) : IConsole_Command(N) { bLowerCaseArgs = false; };
    virtual void Execute(pcstr args)
    {
        /* if (g_pGameLevel) {
         Log ("! Please disconnect/unload first");
         return;
         }
         */
        string4096 op_server, op_client, op_demo;
        op_server[0] = 0;
        op_client[0] = 0;

        parse(op_server, args, "server"); // 1. server
        parse(op_client, args, "client"); // 2. client
        parse(op_demo, args, "demo"); // 3. demo

        xr_strlwr(op_server);
        protect_Name_strlwr(op_client);

        if (!op_client[0] && strstr(op_server, "single"))
            xr_strcpy(op_client, "localhost");

        if ((0 == xr_strlen(op_client)) && (0 == xr_strlen(op_demo)))
        {
            Log("! Can't start game without client. Arguments: '%s'.", args);
            return;
        }
        if (g_pGameLevel)
            Engine.Event.Defer("KERNEL:disconnect");

        if (xr_strlen(op_demo))
        {
            Engine.Event.Defer("KERNEL:start_mp_demo", u64(xr_strdup(op_demo)), 0);
        }
        else
        {
#if defined(XR_PLATFORM_ANDROID)
            extern ENGINE_API u32 g_level_start_pending;
            g_level_start_pending = Device.dwTimeContinual | 1;
#endif
            Engine.Event.Defer(
                "KERNEL:start", u64(xr_strlen(op_server) ? xr_strdup(op_server) : 0), u64(xr_strdup(op_client)));
        }
    }
};

class CCC_Disconnect : public IConsole_Command
{
public:
    CCC_Disconnect(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
    virtual void Execute(pcstr args) { Engine.Event.Defer("KERNEL:disconnect"); }
};
//-----------------------------------------------------------------------
class CCC_VID_Reset : public IConsole_Command
{
public:
    CCC_VID_Reset(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
    virtual void Execute(pcstr args)
    {
        if (Device.b_is_Ready)
        {
            Device.Reset();
        }
    }
};
//-----------------------------------------------------------------------
class CCC_VidMonitor : public CCC_Token
{
public:
    CCC_VidMonitor(pcstr name) : CCC_Token(name, &psDeviceMode.Monitor, nullptr) {}

    const xr_token* GetToken() noexcept override
    {
        return vid_monitor_token.data();
    }
};
//-----------------------------------------------------------------------
#if defined(XR_PLATFORM_ANDROID)
// Скрипт динамической музыки Чистого Неба (xrs_dyn_music) приглушает фоновую музыку, переписывая саму
// настройку snd_volume_music, -- и приглушённое значение (часто 0) уходило в user.ltx: настройки на Android
// сохраняются при уходе игры в фон, посреди затухания. Музыка пропадала насовсем или играла урывками
// (13.10, на планшете и S26 в user.ltx стоял 0). Теперь вызов из скрипта (CConsole::execute из Lua)
// меняет только текущую громкость, а сохраняется значение, выбранное игроком или прочитанное из user.ltx.
ENGINE_API bool g_console_script_call = false;

class CCC_MusicVolume final : public CCC_Float
{
    float m_saved;

public:
    CCC_MusicVolume(pcstr N) : CCC_Float(N, &psSoundVMusic), m_saved(psSoundVMusic) {}

    void Execute(pcstr args) override
    {
        CCC_Float::Execute(args);
        if (!g_console_script_call)
            m_saved = *value;
    }

    void Save(IWriter* F) override
    {
        TStatus S;
        xr_sprintf(S, sizeof(S), "%3.5f", m_saved);
        while (xr_strlen(S) && ('0' == S[xr_strlen(S) - 1]))
            S[xr_strlen(S) - 1] = 0;
        F->w_printf("%s %s\r\n", cName, S);
    }
};
#endif

#if defined(XR_PLATFORM_ANDROID)
#include <malloc.h>
#ifndef M_PURGE
#define M_PURGE (-101)
#endif
// Вернуть системе освобождённые, но не отданные ею страницы кучи (mallopt M_PURGE). На телефоне с 3-4 ГБ куча игры
// доходила до 1,8 ГБ, из них 1,5 ГБ уходило в подкачку (журнал Huawei EVE-LX9N, 9.11): часть -- освобождённые блоки,
// которые аллокатор держит. Вызывается из бюджета текстур при нехватке ОЗУ и командой mem_purge.
ENGINE_API void android_purge_heap(bool log)
{
    const auto rss_anon_mb = []() -> long
    {
        long kb = 0;
        if (FILE* f = fopen("/proc/self/status", "r"))
        {
            char line[128];
            while (fgets(line, sizeof line, f))
                if (sscanf(line, "RssAnon: %ld kB", &kb) == 1)
                    break;
            fclose(f);
        }
        return kb >> 10;
    };
    const long before = log ? rss_anon_mb() : 0;
    mallopt(M_PURGE, 0);
    if (log)
        Msg("* Куча: неиспользуемые страницы возвращены системе, RssAnon %ld -> %ld МБ", before, rss_anon_mb());
}

class CCC_MemPurge final : public IConsole_Command
{
public:
    CCC_MemPurge(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; }
    void Execute(pcstr) override { android_purge_heap(true); }
};
#endif

#if defined(XR_PLATFORM_ANDROID)
// «Своё разрешение» (9.11): пункт списка vid_mode с ключом строки ui_mm_vid_custom и номером 1000. Ширину и высоту
// игрок вводит в два поля под списком (vid_custom_w, vid_custom_h); значения кратны четырём (половинные цели
// рендера делятся на два дважды) и не меньше 200. Значение 0 -- взять текущий размер кадра.
ENGINE_API int g_vid_custom_w = 0;
ENGINE_API int g_vid_custom_h = 0;
// Окно настроек: выбран ли пункт «Своё разрешение» (для показа полей) и менялись ли ширина/высота после открытия
// (тогда выбор считается изменением даже без смены пункта, и видео перезапускается).
ENGINE_API int g_vid_custom_ui = 0;
ENGINE_API int g_vid_custom_dirty = 0;

class CCC_VidCustom final : public CCC_Integer
{
public:
    CCC_VidCustom(pcstr N, int* V) : CCC_Integer(N, V, 0, 16384) {}

    void Execute(pcstr args) override
    {
        const int before = *value;
        CCC_Integer::Execute(args);
        if (*value != before)
            g_vid_custom_dirty = 1;
    }
};

// Состояние окна настроек в user.ltx не хранится.
class CCC_UiFlag final : public CCC_Integer
{
public:
    CCC_UiFlag(pcstr N, int* V) : CCC_Integer(N, V, 0, 1) {}
    void Save(IWriter*) override {}
};

static void vid_custom_clamp(u32& w, u32& h)
{
    w = g_vid_custom_w > 0 ? u32(g_vid_custom_w) : psDeviceMode.Width;
    h = g_vid_custom_h > 0 ? u32(g_vid_custom_h) : psDeviceMode.Height;
    w = std::clamp<u32>(w, 200, 16384);
    h = std::clamp<u32>(h, 200, 16384);
    w = (w + 3) & ~3u;
    h = (h + 3) & ~3u;
}
#endif

class CCC_VidMode : public CCC_Token
{
    u32 _dummy = 0;

public:
    CCC_VidMode(pcstr name) : CCC_Token(name, &_dummy, nullptr) {}

    void Execute(pcstr args) override
    {
#if defined(XR_PLATFORM_ANDROID)
        if (!xr_strcmp(args, "ui_mm_vid_custom"))
        {
            u32 cw, ch;
            vid_custom_clamp(cw, ch);
            psDeviceMode.Width = cw;
            psDeviceMode.Height = ch;
            g_vid_custom_w = int(cw);
            g_vid_custom_h = int(ch);
            g_vid_custom_dirty = 0;
            return;
        }
#endif
        u32 w, h, r = 0;
        const int cnt = sscanf(args, "%ux%u (%uHz)", &w, &h, &r);
        if (cnt >= 2)
        {
            psDeviceMode.Width = w;
            psDeviceMode.Height = h;

            if (cnt == 3)
            {
                psDeviceMode.RefreshRate = r;
                m_Refresh60hz.set(fl_Refresh60hz, psDeviceMode.RefreshRate == 60);
            }
        }
        else
        {
            Msg("! Wrong video mode [%s]", args);
        }
    }

    const xr_token* GetToken() noexcept override
    {
        return vid_mode_token[psDeviceMode.Monitor].data();
    }

    void GetStatus(TStatus& S) override
    {
        xr_sprintf(S, "%ux%u (%uHz)", psDeviceMode.Width, psDeviceMode.Height, psDeviceMode.RefreshRate);
    }

    void Info(TInfo& I) override
    {
        xr_strcpy(I, sizeof(I), "change screen resolution WxH (RHz)");
    }

    void fill_tips(vecTips& tips, u32 /*mode*/) override
    {
        TStatus buf;
        xr_sprintf(buf, "%ux%u (%dHz) (current)", psDeviceMode.Width, psDeviceMode.Height, psDeviceMode.RefreshRate);
        tips.push_back(buf);

        const xr_token* tok = GetToken();
        while (tok->name)
        {
            tips.push_back(tok->name);
            tok++;
        }
    }

private:
    enum { fl_Refresh60hz = 1u << 0u };
    inline static Flags32 m_Refresh60hz; // for rs_refresh_60hz backwards compatibility

public:
    class CCC_Refresh60hz final : public CCC_Mask
    {
    public:
        CCC_Refresh60hz(pcstr name) : CCC_Mask(name, &m_Refresh60hz, fl_Refresh60hz)
        {
            m_Refresh60hz.set(fl_Refresh60hz, psDeviceMode.RefreshRate == 60);
        }

        void Execute(pcstr args) override
        {
            CCC_Mask::Execute(args);
            if (GetValue())
                psDeviceMode.RefreshRate = 60;
            else
                psDeviceMode.RefreshRate = 0; // Device will adjust
        }
    };
};
using CCC_Refresh60hz = CCC_VidMode::CCC_Refresh60hz;
//-----------------------------------------------------------------------
class CCC_VidWindowMode final : public CCC_Token
{
    inline static xr_token vid_window_mode_token[] =
    {
        { "st_opt_windowed",                rsWindowed             },
        { "st_opt_windowed_borderless",     rsWindowedBorderless   },
        { "st_opt_fullscreen",              rsFullscreen           },
        { "st_opt_fullscreen_borderless",   rsFullscreenBorderless },
        { nullptr,                          -1                     },
    };

public:
    CCC_VidWindowMode(pcstr name) : CCC_Token(name, &psDeviceMode.WindowStyle, vid_window_mode_token) {}

    void Execute(pcstr args) override
    {
        CCC_Token::Execute(args);
        m_fullscreen.set(fl_fullscreen, psDeviceMode.WindowStyle == rsFullscreen);
    }

private:
    enum { fl_fullscreen = 1u << 0u };
    inline static Flags32 m_fullscreen; // for rs_fullscreen backwards compatibility

public:
    class CCC_Fullscreen final : public CCC_Mask
    {
    public:
        CCC_Fullscreen(pcstr name) : CCC_Mask(name, &m_fullscreen, fl_fullscreen)
        {
            m_fullscreen.set(fl_fullscreen, psDeviceMode.WindowStyle == rsFullscreen);
        }

        void Execute(pcstr args) override
        {
            CCC_Mask::Execute(args);
            if (GetValue())
                psDeviceMode.WindowStyle = rsFullscreen;
            else
                psDeviceMode.WindowStyle = rsWindowedBorderless;
        }
    };
};
using CCC_Fullscreen = CCC_VidWindowMode::CCC_Fullscreen;
//-----------------------------------------------------------------------
class CCC_SND_Restart : public IConsole_Command
{
public:
    CCC_SND_Restart(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
    virtual void Execute(pcstr args)
    {
        GEnv.Sound->_restart();
    }
};

//-----------------------------------------------------------------------
#if defined(XR_PLATFORM_ANDROID)
// rs_c_gamma, rs_c_brightness and rs_c_contrast all end up in
// SDL_SetWindowGammaRamp, and Android has no display gamma ramp to set -- the
// call does nothing, so the game is left with whatever the tone mapper hands
// it and looks far darker than it does on a desktop. The compensation has to
// move somewhere that still works, which is the tone mapping itself; see
// ps_r2_tonemap_middlegray. These stay at their neutral values so that the
// controls do not lie about having an effect.
#endif
float ps_gamma = 1.f, ps_brightness = 1.f, ps_contrast = 1.f;
class CCC_Gamma : public CCC_Float
{
public:
    CCC_Gamma(pcstr N, float* V) : CCC_Float(N, V, 0.5f, 1.5f) {}
    virtual void Execute(pcstr args)
    {
        CCC_Float::Execute(args);
        GEnv.Render->setGamma(ps_gamma);
        GEnv.Render->setBrightness(ps_brightness);
        GEnv.Render->setContrast(ps_contrast);
        GEnv.Render->updateGamma();
    }
};

//-----------------------------------------------------------------------
/*
#ifdef DEBUG
extern int g_bDR_LM_UsePointsBBox;
extern int g_bDR_LM_4Steps;
extern int g_iDR_LM_Step;
extern Fvector g_DR_LM_Min, g_DR_LM_Max;

class CCC_DR_ClearPoint : public IConsole_Command
{
public:
CCC_DR_ClearPoint(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
virtual void Execute(pcstr args) {
g_DR_LM_Min.x = 1000000.0f;
g_DR_LM_Min.z = 1000000.0f;

g_DR_LM_Max.x = -1000000.0f;
g_DR_LM_Max.z = -1000000.0f;

Msg("Local BBox (%f, %f) - (%f, %f)", g_DR_LM_Min.x, g_DR_LM_Min.z, g_DR_LM_Max.x, g_DR_LM_Max.z);
}
};

class CCC_DR_TakePoint : public IConsole_Command
{
public:
CCC_DR_TakePoint(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
virtual void Execute(pcstr args) {
Fvector CamPos = Device.vCameraPosition;

if (g_DR_LM_Min.x > CamPos.x) g_DR_LM_Min.x = CamPos.x;
if (g_DR_LM_Min.z > CamPos.z) g_DR_LM_Min.z = CamPos.z;

if (g_DR_LM_Max.x < CamPos.x) g_DR_LM_Max.x = CamPos.x;
if (g_DR_LM_Max.z < CamPos.z) g_DR_LM_Max.z = CamPos.z;

Msg("Local BBox (%f, %f) - (%f, %f)", g_DR_LM_Min.x, g_DR_LM_Min.z, g_DR_LM_Max.x, g_DR_LM_Max.z);
}
};

class CCC_DR_UsePoints : public CCC_Integer
{
public:
CCC_DR_UsePoints(pcstr N, int* V, int _min=0, int _max=999) : CCC_Integer(N, V, _min, _max) {};
virtual void Save (IWriter *F) {};
};
#endif
*/

ENGINE_API bool renderer_allow_override = false;

class CCC_renderer : public CCC_Token
{
    typedef CCC_Token inherited;

    u32 renderer_value = 0;
    // Имя выбранного режима храним отдельно: у GL и Vulkan общие номера ступеней
    // (renderer_r2/vk -- 2, renderer_r3/vk_r3 -- 4), поэтому поиск по одному id
    // в GetStatus возвращал первый попавшийся GL-режим и подменял Vulkan.
    string64 renderer_name{};
    static bool cmd_lock;

public:
    CCC_renderer(pcstr N) : inherited(N, &renderer_value, NULL) {};
    ~CCC_renderer() override {}
    void Execute(pcstr args) override
    {
        if ((renderer_allow_override == false) && (cmd_lock == true))
        {
            /*
             * It is a case when the renderer type was specified as
             * an application command line argument. This setting should
             * have the highest priority over other command invocations
             * (e.g. user config loading).
             * Since the Engine doesn't support switches between renderers
             * in runtime, it's safe to disable this command until restart.
             */
            Msg("Renderer is overrided by command line argument");
            return;
        }

        const xr_token* tok = GetToken();
        if (!tok)
        {
            Msg("! token [%s] is null", cName);
            cmd_lock = true;
            return;
        }
        while (tok->name)
        {
            if (xr_stricmp(tok->name, args) == 0)
            {
                renderer_value = tok->id;
                xr_strcpy(renderer_name, tok->name);
                break;
            }
            ++tok;
        }
        if (!tok->name)
            InvalidSyntax();

        cmd_lock = true;
    }

    void GetStatus(TStatus& S) override
    {
        if (renderer_name[0])
        {
            xr_strcpy(S, renderer_name);
            return;
        }
        inherited::GetStatus(S);
    }

    void Save(IWriter* F) override
    {
        if (renderer_allow_override == false)
        {   // Do not save forced value
            return;
        }

        tokens = VidQualityToken.data();
        inherited::Save(F);
    }

    const xr_token* GetToken() noexcept override
    {
        tokens = VidQualityToken.data();
        return inherited::GetToken();
    }
};
bool CCC_renderer::cmd_lock = false;

class CCC_soundDevice : public CCC_Token
{
    typedef CCC_Token inherited;

public:
    CCC_soundDevice(pcstr N) : inherited(N, &snd_device_id, NULL){};
    virtual ~CCC_soundDevice() {}
    virtual void Execute(pcstr args)
    {
        GetToken();
        if (!tokens)
            return;
        inherited::Execute(args);
    }

    void GetStatus(TStatus& S) override
    {
        GetToken();
        if (!tokens)
            return;
        inherited::GetStatus(S);
    }

    const xr_token* GetToken() noexcept override
    {
        tokens = Engine.Sound.GetDevicesList().data();
        return tokens;
    }

    virtual void Save(IWriter* F)
    {
        GetToken();
        if (!tokens)
            return;
        inherited::Save(F);
    }
};

//-----------------------------------------------------------------------

class CCC_ExclusiveMode : public IConsole_Command
{
private:
    typedef IConsole_Command inherited;

public:
    CCC_ExclusiveMode(pcstr N) : inherited(N) {}
    virtual void Execute(pcstr args)
    {
        bool value = false;
        if (!xr_strcmp(args, "on"))
            value = true;
        else if (!xr_strcmp(args, "off"))
            value = false;
        else if (!xr_strcmp(args, "true"))
            value = true;
        else if (!xr_strcmp(args, "false"))
            value = false;
        else if (!xr_strcmp(args, "1"))
            value = true;
        else if (!xr_strcmp(args, "0"))
            value = false;
        else
            InvalidSyntax();

        pInput->ExclusiveMode(value);
    }

    virtual void Save(IWriter* F) {}
};

class ENGINE_API CCC_HideConsole : public IConsole_Command
{
public:
    CCC_HideConsole(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; }
    virtual void Execute(pcstr args) { Console->Hide(); }
    void GetStatus(TStatus& S) override { S[0] = 0; }
    virtual void Info(TInfo& I) { xr_sprintf(I, sizeof(I), "hide console"); }
};

class CCC_Editor : public IConsole_Command
{
public:
    CCC_Editor(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
    void Execute(pcstr args) override
    {
        Device.editor().SetState(xray::editor::ide::visible_state::full);
    }
};

ENGINE_API float g_fov = 67.5f;
ENGINE_API float psHUD_FOV = 0.45f;
ENGINE_API float g_hud_near_aim = 0.f;
ENGINE_API float g_hud_zoom_k = 0.f;
ENGINE_API float g_hud_zoom_near = 0.f;
ENGINE_API u32 g_hud_zoom_frame = 0;

// extern int psSkeletonUpdate;
extern int rsDVB_Size;
extern int rsDIB_Size;

extern int psNET_DedicatedSleep;

extern Flags32 psEnvFlags;
// extern float r__dtex_range;

extern int g_ErrorLineCount;

ENGINE_API int ps_r__Supersample = 1;
ENGINE_API int ps_r__Supersample_applied = -1;
ENGINE_API int ps_r__WallmarksOnSkeleton = 0;
ENGINE_API shared_str current_player_hud_sect{};

extern int ps_fps_limit;
extern int ps_fps_limit_in_menu;

#if defined(XR_PLATFORM_ANDROID)
// Скрипты и разметка меню Clear Sky лежат в resources.db, а правятся поверх
// них файлами в gamedata. Достать оригинал -- из той же файловой системы игры.
class CCC_FsDump : public IConsole_Command
{
public:
    CCC_FsDump(pcstr N) : IConsole_Command(N) {}
    void Execute(pcstr args) override
    {
        string256 alias{}, name{};
        if (sscanf(args, "%255s %255s", alias, name) != 2)
        {
            Msg("! fs_dump <$alias$> <file>");
            return;
        }
        IReader* reader = FS.r_open(alias, name);
        if (!reader)
        {
            Msg("! fs_dump: not found %s %s", alias, name);
            return;
        }
        pcstr base = name;
        for (pcstr c = name; *c; ++c)
            if (*c == '\\' || *c == '/')
                base = c + 1;
        string_path out_name, out;
        xr_sprintf(out_name, "dump_%s", base);
        FS.update_path(out, "$fs_root$", out_name);
        if (IWriter* writer = FS.w_open(out))
        {
            writer->w(reader->pointer(), reader->length());
            FS.w_close(writer);
            Msg("* fs_dump: %s -> %s (%d)", name, out, reader->length());
        }
        FS.r_close(reader);
    }
};

// Целая папка из файловой системы игры (архивы плюс gamedata) -- в
// $fs_root$ плоскими файлами dd_<папка>~<файл>: например, все HLSL-шейдеры r3 из
// resources.db для сверки мобильных рендеров с ПК.
class CCC_FsDumpDir : public IConsole_Command
{
public:
    CCC_FsDumpDir(pcstr N) : IConsole_Command(N) {}
    void Execute(pcstr args) override
    {
        string256 alias{}, folder{};
        if (sscanf(args, "%255s %255s", alias, folder) != 2)
        {
            Msg("! fs_dump_dir <$alias$> <folder>");
            return;
        }
        auto* list = FS.file_list_open(alias, folder, FS_ListFiles);
        if (!list)
        {
            Msg("! fs_dump_dir: not found %s %s", alias, folder);
            return;
        }
        u32 count = 0;
        for (pstr name : *list)
        {
            string_path in_name, out_name, out;
            strconcat(in_name, folder, name);
            IReader* reader = FS.r_open(alias, in_name);
            if (!reader)
                continue;
            // Плоско, в корень: папки, созданные приложением, adb не читает.
            string_path flat;
            xr_strcpy(flat, in_name);
            for (char* c = flat; *c; ++c)
                if (*c == 0x5c || *c == 0x2f)
                    *c = 0x7e; // ~
            strconcat(out_name, "dd_", flat);
            FS.update_path(out, "$fs_root$", out_name);
            if (IWriter* writer = FS.w_open(out))
            {
                writer->w(reader->pointer(), reader->length());
                FS.w_close(writer);
                ++count;
            }
            FS.r_close(reader);
        }
        FS.file_list_close(list);
        Msg("* fs_dump_dir: %s%s -- %u files", alias, folder, count);
    }
};
#endif

void CCC_Register()
{
    // General
#if defined(XR_PLATFORM_ANDROID)
    {
        // Отладка -- в user.ltx не пишется.
        class CCC_DebugInteger final : public CCC_Integer
        {
        public:
            using CCC_Integer::CCC_Integer;
            void Save(IWriter*) override {}
        };
        extern ENGINE_API int g_touch_log;
        CMD4(CCC_DebugInteger, "touch_log", &g_touch_log, 0, 2);
        extern ENGINE_API int g_cform_debug;
        CMD4(CCC_DebugInteger, "cform_debug", &g_cform_debug, 0, 1);
        extern ENGINE_API int g_pp_debug;
        CMD4(CCC_DebugInteger, "pp_debug", &g_pp_debug, 0, 1);
        CMD1(CCC_FsDump, "fs_dump");
        CMD1(CCC_FsDumpDir, "fs_dump_dir");
        extern ENGINE_API int g_frame_profile;
        CMD4(CCC_DebugInteger, "frame_profile", &g_frame_profile, 0, 1);
        extern ENGINE_API int g_perf_log;
        CMD4(CCC_DebugInteger, "perf_log", &g_perf_log, 0, 1);
        extern ENGINE_API int g_sheduler_mt;
        CMD4(CCC_DebugInteger, "ai_mt", &g_sheduler_mt, 0, 1);
        extern ENGINE_API int g_sheduler_cap;
        CMD4(CCC_DebugInteger, "ai_cap", &g_sheduler_cap, 0, 1);
    }
#endif

    CMD1(CCC_Help, "help");
    CMD1(CCC_Quit, "quit");
    CMD1(CCC_Start, "start");
    CMD1(CCC_Disconnect, "disconnect");
    CMD1(CCC_SaveCFG, "cfg_save");
    CMD1(CCC_LoadCFG, "cfg_load");

#ifdef DEBUG
    CMD3(CCC_Mask, "mt_particles", &psDeviceFlags, mtParticles);
    extern ENGINE_API int ps_particles_mt;
    CMD4(CCC_Integer, "particles_mt", &ps_particles_mt, 0, 1);

    CMD1(CCC_DbgStrCheck, "dbg_str_check");
    CMD1(CCC_DbgStrDump, "dbg_str_dump");

    CMD3(CCC_Mask, "mt_sound", &psDeviceFlags, mtSound);
    CMD3(CCC_Mask, "mt_physics", &psDeviceFlags, mtPhysics);
    CMD3(CCC_Mask, "mt_network", &psDeviceFlags, mtNetwork);

    // Events
    CMD1(CCC_E_Dump, "e_list");
    CMD1(CCC_E_Signal, "e_signal");

    CMD3(CCC_Mask, "rs_clear_bb", &psDeviceFlags, rsClearBB);

    // CMD4(CCC_Float, "r__dtex_range", &r__dtex_range, 5, 175 );
    // CMD3(CCC_Mask, "rs_constant_fps", &psDeviceFlags, rsConstantFPS );
#endif // DEBUG

#ifndef MASTER_GOLD
    CMD3(CCC_Mask, "rs_detail", &psDeviceFlags, rsDrawDetails);
    CMD3(CCC_Mask, "rs_render_statics", &psDeviceFlags, rsDrawStatic);
    CMD3(CCC_Mask, "rs_render_dynamics", &psDeviceFlags, rsDrawDynamic);
    CMD3(CCC_Mask, "rs_render_particles", &psDeviceFlags, rsDrawParticles);
    CMD3(CCC_Mask, "rs_wireframe", &psDeviceFlags, rsWireframe);
#endif

    // Render device states
    CMD4(CCC_Integer, "r__supersample", &ps_r__Supersample, 1, 4);
    CMD4(CCC_Integer, "r__wallmarks_on_skeleton", &ps_r__WallmarksOnSkeleton, 0, 1);

    CMD1(CCC_Editor, "rs_editor");

    CMD4(CCC_Integer, "rs_fps_limit", &ps_fps_limit, 30, 501);
    CMD4(CCC_Integer, "rs_fps_limit_in_menu", &ps_fps_limit_in_menu, 30, 501);
#if defined(XR_PLATFORM_ANDROID)
    CMD4(CCC_Integer, "rs_fps_cap", &ps_fps_cap, 0, 1);
    CMD4(CCC_Integer, "rs_fps_cap_value", &ps_fps_cap_value, 5, 500);
    CMD4(CCC_Integer, "vid_render_scale", &ps_vid_render_scale, 1, 100);
#endif
    CMD3(CCC_Mask, "rs_always_active", &psDeviceFlags, rsAlwaysActive);
    CMD3(CCC_Mask, "rs_v_sync", &psDeviceFlags, rsVSync);
    {
        extern ENGINE_API int g_android_idle_cap;
        CMD4(CCC_Integer, "idle_cap", &g_android_idle_cap, 0, 1);
        extern ENGINE_API int g_cpu_spin_ms;
        CMD4(CCC_Integer, "cpu_spin", &g_cpu_spin_ms, 0, 50);
    }
#if defined(XR_PLATFORM_ANDROID)
    {
        // Подсказки ADPF о работе потока кадра (см. AndroidOverride.h).
        extern ENGINE_API int g_android_adpf;
        CMD4(CCC_Integer, "android_adpf", &g_android_adpf, 0, 2);
        extern XRCORE_API int g_task_pin_big;
        CMD4(CCC_Integer, "task_pin_big", &g_task_pin_big, -1, 1);
        extern XRCORE_API int g_task_wait_idle_us;
        CMD4(CCC_Integer, "task_wait_idle_us", &g_task_wait_idle_us, 0, 5000);
        CMD4(CCC_Integer, "lua_gc_fastfree", &lj_xr_gc_fastfree, 0, 1);
    }
    {
        // Редактор раскладки экранных кнопок. Не сохраняются в user.ltx:
        // раскладка -- в touch_layout.ltx, а открытый редактор после
        // перезапуска открытым оставаться не должен.
        class CCC_TouchInt final : public CCC_Integer
        {
        public:
            using CCC_Integer::CCC_Integer;
            void Save(IWriter*) override {}
        };
        class CCC_TouchFloat final : public CCC_Float
        {
        public:
            using CCC_Float::CCC_Float;
            void Save(IWriter*) override {}
        };
        class CCC_TouchReset final : public IConsole_Command
        {
        public:
            CCC_TouchReset(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override { g_touch_reset = 1; }
            void Save(IWriter*) override {}
        };
        // Просьба к сенсорному слою: исполняется в его кадре, как и сброс.
        class CCC_TouchRequest final : public IConsole_Command
        {
            int& m_flag;
        public:
            CCC_TouchRequest(pcstr name, int& flag) : IConsole_Command(name), m_flag(flag) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override { m_flag = 1; }
            void Save(IWriter*) override {}
        };
        // Отладка: вводит строку (UTF-8) в поле ввода так, как это делает
        // экранная клавиатура, -- событием SDL_TEXTINPUT.
        class CCC_InjectText final : public IConsole_Command
        {
        public:
            CCC_InjectText(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = false; }
            void Execute(pcstr args) override
            {
                const size_t len = xr_strlen(args);
                for (size_t i = 0; i < len;)
                {
                    size_t n = std::min<size_t>(len - i, 28);
                    while (n > 0 && i + n < len && (u8(args[i + n]) & 0xC0) == 0x80)
                        --n; // не резать символ посередине
                    SDL_Event e{};
                    e.type = SDL_TEXTINPUT;
                    memcpy(e.text.text, args + i, n);
                    e.text.text[n] = 0;
                    SDL_PushEvent(&e);
                    i += n;
                }
            }
            void Save(IWriter*) override {}
        };
        CMD1(CCC_InjectText, "android_text");
        CMD4(CCC_TouchInt, "touch_edit", &g_touch_edit, 0, 1);
        CMD4(CCC_TouchInt, "touch_sel_index", &g_touch_sel_index, -1, 64);
        CMD4(CCC_TouchFloat, "touch_sel_size", &g_touch_sel_size, TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
        CMD4(CCC_TouchFloat, "touch_sel_alpha", &g_touch_sel_alpha, 0.f, 1.f);
        CMD4(CCC_TouchFloat, "touch_alpha", &g_touch_alpha, 0.f, 1.f);
        // Фиксация прицела и замаха броска -- обычные настройки (user.ltx).
        CMD4(CCC_Integer, "touch_aim_latch", &g_touch_aim_latch, 0, 1);
        CMD4(CCC_Integer, "touch_throw_latch", &g_touch_throw_latch, 0, 1);
        CMD4(CCC_Integer, "touch_msg_at_map", &g_touch_msg_at_map, 0, 1);
        // Худ справа -- вверху (по умолчанию) или внизу, как в ЧН.
        extern ENGINE_API int g_touch_hud_up;
        CMD4(CCC_Integer, "touch_hud_up", &g_touch_hud_up, 0, 1);
        extern ENGINE_API int g_touch_hide_quickbar;
        CMD4(CCC_Integer, "touch_hide_quickbar", &g_touch_hide_quickbar, 0, 1);
        // Сводка производительности в журнал раз в N секунд (PerfReport.h), 0 -- выключена.
        extern ENGINE_API int g_perf_report;
        CMD4(CCC_Integer, "perf_report", &g_perf_report, 0, 60);
        CMD4(CCC_Integer, "touch_show_cursor", &g_touch_show_cursor, 0, 1);
        CMD4(CCC_Integer, "touch_cursor_mode", &g_touch_cursor_mode, 0, 1);
        // Стиль сенсорных кнопок (HUDManager.cpp берёт текстуры из ui\touch_styles\<стиль>).
        CMD3(CCC_String, "touch_button_style", g_touch_button_style, sizeof(g_touch_button_style));
        CMD4(CCC_Integer, "touch_button_color_on", &g_touch_button_color_on, 0, 1);
        CMD4(CCC_Integer, "touch_button_nobg", &g_touch_button_nobg, 0, 1);
        CMD4(CCC_Float, "touch_button_hue", &g_touch_button_hue, 0.f, 1.f);
        CMD4(CCC_Float, "touch_button_sat", &g_touch_button_sat, 0.f, 1.f);
        CMD4(CCC_Float, "touch_button_val", &g_touch_button_val, 0.f, 1.f);
        CMD4(CCC_Float, "touch_sens", &g_touch_sens, 0.001f, 0.6f);
        CMD4(CCC_Integer, "touch_gyro", &g_touch_gyro, 0, 1);
        CMD4(CCC_Float, "touch_gyro_sens", &g_touch_gyro_sens, 0.1f, 5.f);
        CMD4(CCC_Integer, "touch_gyro_inv_x", &g_touch_gyro_inv_x, 0, 1);
        CMD4(CCC_Integer, "touch_gyro_inv_y", &g_touch_gyro_inv_y, 0, 1);
        CMD4(CCC_Integer, "touch_grid_snap", &g_touch_grid_snap, 0, 1);
        CMD4(CCC_Integer, "touch_hide_cutout", &g_touch_hide_cutout, 0, 1);
        extern ENGINE_API int g_ui_text_big;
        // Шрифты интерфейса пересоздаются сразу при смене значения.
        class CCC_UiTextBig final : public CCC_Integer
        {
        public:
            CCC_UiTextBig(pcstr name, int* value) : CCC_Integer(name, value, 0, 1) {}
            void Execute(pcstr args) override
            {
                const int before = *value;
                CCC_Integer::Execute(args);
                extern ENGINE_API void (*g_ui_fonts_reload)();
                if (*value != before && g_ui_fonts_reload)
                    g_ui_fonts_reload();
            }
        };
        CMD2(CCC_UiTextBig, "ui_text_big", &g_ui_text_big);
        extern ENGINE_API int g_ui_dialog_text_big;
        CMD4(CCC_Integer, "ui_dialog_text_big", &g_ui_dialog_text_big, 0, 1);
        // «Туман» в расширенных настройках (Environment.h): выбор игрока помнится отдельно (r__fog_set), из user.ltx
        // при загрузке выбором не считается.
        class CCC_FogDense final : public CCC_Integer
        {
        public:
            CCC_FogDense(pcstr name, int* value) : CCC_Integer(name, value, 0, 1) {}
            void Execute(pcstr args) override
            {
                CCC_Integer::Execute(args);
                if (!g_console_cfg_loading)
                    g_fog_dense_set = 1;
            }
        };
        CMD2(CCC_FogDense, "r__fog", &g_fog_dense);
        CMD4(CCC_Integer, "r__fog_set", &g_fog_dense_set, 0, 1);
        CMD1(CCC_TouchReset, "touch_reset");
        CMD2(CCC_TouchRequest, "touch_save", g_touch_save);
        extern ENGINE_API int g_touch_export, g_touch_import;
        CMD2(CCC_TouchRequest, "touch_layout_export", g_touch_export);
        CMD2(CCC_TouchRequest, "touch_layout_import", g_touch_import);
        CMD2(CCC_TouchRequest, "touch_revert", g_touch_revert);
        CMD4(CCC_TouchInt, "touch_dirty", &g_touch_dirty, 0, 1);
        CMD4(CCC_TouchFloat, "touch_stick_size", &g_touch_stick_size, TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
        CMD4(CCC_TouchFloat, "touch_stick_alpha", &g_touch_stick_alpha, 0.1f, 1.f);
        CMD4(CCC_TouchInt, "touch_stick_on_touch", &g_touch_stick_on_touch, 0, 1);
        CMD4(CCC_TouchInt, "touch_add_menu", &g_touch_add_menu, 0, 1);
        CMD2(CCC_TouchRequest, "touch_delete", g_touch_delete);
        CMD4(CCC_TouchInt, "touch_sel_added", &g_touch_sel_added, 0, 1);
        CMD4(CCC_TouchInt, "touch_sel_custom", &g_touch_sel_custom, 0, 1);
        CMD4(CCC_TouchInt, "touch_sel_kind", &g_touch_sel_kind, 0, 5);
        CMD4(CCC_TouchInt, "touch_sel_ui_btn", &g_touch_sel_ui_btn, 0, 1);
        CMD4(CCC_TouchInt, "touch_sel_ui", &g_touch_sel_ui, 0, 1);
        CMD4(CCC_TouchInt, "touch_sel_menu", &g_touch_sel_menu, 0, 1);
        CMD4(CCC_Integer, "touch_fire_auto", &g_touch_fire_auto, 0, 1);
        extern ENGINE_API int g_touch_stick_autorun;
        extern ENGINE_API int g_touch_use_always;
        extern ENGINE_API int g_touch_lean_latch;
        extern ENGINE_API int g_touch_crouch_hold;
        extern ENGINE_API int g_touch_low_latch;
        extern ENGINE_API int g_touch_fire_nolook;
        extern ENGINE_API int g_touch_aim_nolook;
        CMD4(CCC_TouchInt, "touch_stick_autorun", &g_touch_stick_autorun, 0, 1);
        CMD4(CCC_TouchInt, "touch_use_always", &g_touch_use_always, 0, 1);
        CMD4(CCC_TouchInt, "touch_lean_latch", &g_touch_lean_latch, 0, 1);
        CMD4(CCC_TouchInt, "touch_crouch_hold", &g_touch_crouch_hold, 0, 1);
        CMD4(CCC_TouchInt, "touch_low_latch", &g_touch_low_latch, 0, 1);
        CMD4(CCC_TouchInt, "touch_fire_nolook", &g_touch_fire_nolook, 0, 1);
        CMD4(CCC_TouchInt, "touch_aim_nolook", &g_touch_aim_nolook, 0, 1);
        // Проверка окна вылета (CrashReport.kt): настоящее падение по сигналу.
        class CCC_TestCrash final : public IConsole_Command
        {
        public:
            CCC_TestCrash() : IConsole_Command("android_test_crash") { bEmptyArgsHandled = true; }
            void Execute(pcstr) override { raise(SIGSEGV); }
        };
        Console->AddCommand(new CCC_TestCrash());
        // Выгрузка файла игры из архивов в папку приложения (разбор конфигов и скриптов на устройстве):
        // android_fs_dump <путь в $game_data$, например config\misc\artefacts.ltx>; файл -- files/dump/<имя>.
        class CCC_FsDump final : public IConsole_Command
        {
        public:
            CCC_FsDump() : IConsole_Command("android_fs_dump") { bEmptyArgsHandled = false; }
            void Execute(pcstr args) override
            {
                string_path rel{}, full{}, out{};
                xr_strcpy(rel, args);
                for (char* c = rel; *c; ++c)
                    if (*c == '/')
                        *c = '\\';
                pcstr alias = "$game_data$";
                pcstr sub = rel;
                if (!strncmp(rel, "config\\", 7))
                {
                    alias = "$game_config$";
                    sub = rel + 7;
                }
                else if (!strncmp(rel, "scripts\\", 8))
                {
                    alias = "$game_scripts$";
                    sub = rel + 8;
                }
                if (!FS.exist(full, alias, sub))
                {
                    Msg("! android_fs_dump: файла нет: %s", rel);
                    return;
                }
                IReader* r = FS.r_open(full);
                if (!r)
                    return;
                string_path name;
                xr_strcpy(name, rel);
                for (char* c = name; *c; ++c)
                    if (*c == '\\')
                        *c = '_';
                FS.update_path(out, "$app_data_root$", "dump\\");
                std::string dir(out);
                for (char& c : dir)
                    if (c == '\\')
                        c = '/';
                mkdir(dir.c_str(), 0770);
                dir += name;
                if (FILE* f = fopen(dir.c_str(), "wb"))
                {
                    fwrite(r->pointer(), 1, size_t(r->length()), f);
                    fclose(f);
                    Msg("* android_fs_dump: %s -> %s (%u байт)", rel, dir.c_str(), u32(r->length()));
                }
                FS.r_close(r);
            }
        };
        Console->AddCommand(new CCC_FsDump());
        class CCC_CpuSample final : public IConsole_Command
        {
        public:
            CCC_CpuSample() : IConsole_Command("cpu_sample") { bEmptyArgsHandled = false; }
            void Execute(pcstr args) override { android_cpu_sample(atoi(args) ? 1 : 0); }
            void Save(IWriter*) override {}
        };
        class CCC_TouchAutoRun final : public IConsole_Command
        {
        public:
            CCC_TouchAutoRun() : IConsole_Command("touch_autorun") { bEmptyArgsHandled = false; }
            void Execute(pcstr args) override
            {
                if (pInput)
                    pInput->TouchDebugAutoRun(atoi(args) != 0);
            }
            void Save(IWriter*) override {}
        };
        static CCC_TouchAutoRun touch_autorun_cmd;
        Console->AddCommand(&touch_autorun_cmd);
        static CCC_CpuSample cpu_sample_cmd;
        // Сторож зависаний кадра: порог в мс, 0 -- выключен (стек застрявшего кадра -- в xr_events.log).
        CMD4(CCC_Integer, "stall_watch_ms", &g_stall_watch_ms, 0, 60000);
        Console->AddCommand(&cpu_sample_cmd);
        extern ENGINE_API int g_new_game_fade;
        CMD4(CCC_Integer, "touch_new_fade", &g_new_game_fade, 0, 1);
        extern ENGINE_API int g_autosave_timer;
        CMD4(CCC_Integer, "autosave_timer", &g_autosave_timer, 0, 1);
        extern ENGINE_API int g_autosave_minutes;
        CMD4(CCC_Integer, "autosave_minutes", &g_autosave_minutes, 1, 1440);
        // Local profile at start (CMainMenu): on until the player logs out
        // (login_manager::logout), on again with the next login. Kept in user.ltx.
        extern ENGINE_API int g_profile_auto_login;
        CMD4(CCC_Integer, "profile_auto_login", &g_profile_auto_login, 0, 1);
        CMD4(CCC_TouchInt, "touch_sel_key", &g_touch_sel_key, -1, 1023);
        // Панель редактора в единицах интерфейса 1024x768: «x y ширина высота».
        class CCC_TouchPanel final : public IConsole_Command
        {
        public:
            CCC_TouchPanel(pcstr name) : IConsole_Command(name) {}
            void Execute(pcstr args) override
            {
                float x, y, w, h;
                if (sscanf(args, "%f %f %f %f", &x, &y, &w, &h) == 4)
                    g_touch_edit_panel.set(x / 1024.f, y / 768.f, (x + w) / 1024.f, (y + h) / 768.f);
            }
            void Save(IWriter*) override {}
        };
        CMD1(CCC_TouchPanel, "touch_edit_panel");
        // Языки текста и озвучки: список найденных -- только чтение, выбор
        // пишется в language.ltx и действует после перезапуска.
        class CCC_LangList final : public IConsole_Command
        {
        public:
            CCC_LangList(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override { Msg("- %s", g_android_languages); }
            void GetStatus(TStatus& S) override { xr_strcpy(S, g_android_languages); }
            void Save(IWriter*) override {}
        };
        // Список для «Опции > Игра»: варианты -- ui_lang_<код> (это и id
        // строки с названием языка), команда принимает и сам код: «eng».
        class CCC_LangPick final : public CCC_Token
        {
            pstr lang;
            u32 lang_size;
            u32 index = 0;
            xr_vector<xr_string> names;
            xr_vector<xr_token> list;

            // Набор языков известен с запуска и не меняется: список строится
            // один раз, и указатели на имена, взятые списком опций, живут.
            void Build()
            {
                if (!list.empty())
                    return;
                string64 all;
                xr_strcpy(all, g_android_languages);
                for (pstr code = strtok(all, " "); code; code = strtok(nullptr, " "))
                    names.push_back(xr_string("ui_lang_") + code);
                for (size_t i = 0; i < names.size(); ++i)
                    list.emplace_back(names[i].c_str(), int(i));
                list.emplace_back(nullptr, -1);
            }

        public:
            CCC_LangPick(pcstr name, pstr value, u32 size)
                : CCC_Token(name, &index, nullptr), lang(value), lang_size(size) {}

            const xr_token* GetToken() noexcept override
            {
                Build();
                return list.data();
            }
            void Execute(pcstr args) override
            {
                if (!args || !args[0])
                    return;
                pcstr code = 0 == strncmp(args, "ui_lang_", 8) ? args + 8 : args;
                Build();
                for (size_t i = 0; i < names.size(); ++i)
                {
                    if (0 != xr_strcmp(names[i].c_str() + 8, code))
                        continue;
                    index = u32(i);
                    if (0 != xr_strcmp(lang, code))
                    {
                        xr_strcpy(lang, lang_size, code);
                        android_save_language();
                    }
                    return;
                }
                InvalidSyntax();
            }
            void GetStatus(TStatus& S) override { xr_sprintf(S, "ui_lang_%s", lang); }
            void Save(IWriter*) override {}
        };
        CMD1(CCC_LangList, "android_langs");
        CMD3(CCC_LangPick, "android_text_lang", g_android_text_lang, sizeof(g_android_text_lang));
        CMD3(CCC_LangPick, "android_voice_lang", g_android_voice_lang, sizeof(g_android_voice_lang));
        // Открыть ссылку в браузере или приложении (кнопка «Обновления» ведёт в
        // Telegram-канал порта). Только https, чтобы скрипт не открыл что попало.
        class CCC_OpenURL final : public IConsole_Command
        {
        public:
            CCC_OpenURL(pcstr name) : IConsole_Command(name) {}
            void Execute(pcstr args) override
            {
                if (strncmp(args, "https://", 8) != 0)
                {
                    Log("! open_url: only https links");
                    return;
                }
                if (SDL_OpenURL(args) != 0)
                    Msg("! open_url: %s", SDL_GetError());
            }
            void Save(IWriter*) override {}
        };
        CMD1(CCC_OpenURL, "open_url");

        // Моды (переключатель в настройках, вкладка «Игра»).
        //
        // mods_enabled -- включены ли: хранится файлом mods_on в папке игры,
        //   а не в user.ltx, потому что файлы модов подключаются раньше, чем
        //   читается user.ltx. Действует со следующего запуска.
        // mods_access -- есть ли у приложения доступ к общей памяти (папка
        //   «STALKER Call of Pripyat»); mods_access_update его перепроверяет.
        // mods_request_access -- открыть запрос доступа (Android сам решает,
        //   окно это или экран настроек).
        class CCC_ModsEnabled final : public CCC_Integer
        {
            static void flag_path(string_path& path)
            {
                FS.update_path(path, "$fs_root$", "mods_on");
                convert_path_separators(path);
            }

        public:
            CCC_ModsEnabled(pcstr name, int* value) : CCC_Integer(name, value, 0, 1)
            {
                string_path path;
                flag_path(path);
                struct stat st;
                *value = stat(path, &st) == 0 ? 1 : 0;
            }
            void Execute(pcstr args) override
            {
                CCC_Integer::Execute(args);
                string_path path;
                flag_path(path);
                if (GetValue())
                {
                    if (FILE* f = fopen(path, "wb"))
                        fclose(f);
                    else
                        Msg("! mods_enabled: не создать %s (%s)", path, strerror(errno));
                }
                else
                    remove(path);
            }
            void Save(IWriter*) override {}
        };
        // Вылет при запуске (5.11; LocatorAPI.cpp): android_launch_ok -- главное меню показано, снять launch_pending и
        // узнать, выключила ли игра моды сама (android_mods_autooff = 1); android_mods_autooff_ack -- окно показано.
        static int s_mods_autooff = 0;
        class CCC_LaunchOk final : public IConsole_Command
        {
        public:
            CCC_LaunchOk(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override
            {
                string_path path;
                FS.update_path(path, "$fs_root$", "launch_pending");
                convert_path_separators(path);
                remove(path);
                FS.update_path(path, "$fs_root$", "mods_autooff");
                convert_path_separators(path);
                struct stat st;
                s_mods_autooff = stat(path, &st) == 0 ? 1 : 0;

                // xrMPE: лаунчер кладёт в xrmpe_start.txt команду запуска («start server(...)» или «start client(...)»);
                // главное меню показано -- выполняем её один раз.
                FS.update_path(path, "$fs_root$", "xrmpe_start.txt");
                convert_path_separators(path);
                if (FILE* f = fopen(path, "rb"))
                {
                    char line[1024]{};
                    const bool got = fgets(line, sizeof line, f) != nullptr;
                    fclose(f);
                    remove(path);
                    pstr end_of_line = line + xr_strlen(line);
                    while (end_of_line > line && (end_of_line[-1] == '\n' || end_of_line[-1] == '\r' || end_of_line[-1] == ' '))
                        *--end_of_line = '\0';
                    if (got && line[0])
                    {
                        Msg("* xrMPE: автозапуск из лаунчера: %s", line);
                        Console->Execute(line);
                    }
                }
            }
            void Save(IWriter*) override {}
        };
        class CCC_AutoOffAck final : public IConsole_Command
        {
        public:
            CCC_AutoOffAck(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override
            {
                string_path path;
                FS.update_path(path, "$fs_root$", "mods_autooff");
                convert_path_separators(path);
                remove(path);
                s_mods_autooff = 0;
            }
            void Save(IWriter*) override {}
        };
        CMD1(CCC_LaunchOk, "android_launch_ok");
        CMD1(CCC_AutoOffAck, "android_mods_autooff_ack");
        CMD4(CCC_Integer, "android_mods_autooff", &s_mods_autooff, 0, 1);

        class CCC_ModsAccessUpdate final : public IConsole_Command
        {
            int& m_value;
        public:
            CCC_ModsAccessUpdate(pcstr name, int& value) : IConsole_Command(name), m_value(value) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override { m_value = android_activity_call_bool("hasModsAccess") ? 1 : 0; }
            void Save(IWriter*) override {}
        };
        class CCC_ModsRequestAccess final : public IConsole_Command
        {
        public:
            CCC_ModsRequestAccess(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override { android_activity_call_void("requestModsAccess"); }
            void Save(IWriter*) override {}
        };
        // «Установить мод» и «Удалить моды» (вкладка «Игра», видны при включённых модах): окна -- внутри игры
        // (ui_mod_install.script), работу делает приложение (ModInstaller.kt).
        //   mods_inst_cmd <слово> -- pick_archive, pick_folder, replace, cancel, ack, delete (MainActivity.modCommand);
        //   mods_inst_poll        -- спросить у приложения состояние и положить его в mods_inst_state (читает скрипт).
        static char s_mods_inst_state[256] = "idle";
        class CCC_ModsInstCmd final : public IConsole_Command
        {
        public:
            CCC_ModsInstCmd(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = false; }
            void Execute(pcstr args) override { android_activity_call_str("modCommand", args); }
            void Save(IWriter*) override {}
        };
        class CCC_ModsInstPoll final : public IConsole_Command
        {
        public:
            CCC_ModsInstPoll(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override
            {
                string256 buf;
                if (android_activity_get_str("modStatus", buf, sizeof(buf)))
                {
                    // Приложение отдаёт строку в UTF-8 (имена файлов мода, текст ошибки), а игра ждёт cp1251: без перекодировки
                    // русские названия в окне установки показывались кракозябрами (14.11).
                    const xr_string cp = Utf8ToCp1251(buf);
                    xr_strcpy(s_mods_inst_state, cp.c_str());
                }
            }
            void Save(IWriter*) override {}
        };
        // «Заставка при запуске» (вкладка «Игра», по умолчанию выключена; 24.10): файл intro_on в папке игры -- его
        // проверяет CGamePersistent перед роликами. Как и моды -- файлом: ролики идут раньше чтения user.ltx.
        class CCC_IntroEnabled final : public CCC_Integer
        {
            static void flag_path(string_path& path)
            {
                FS.update_path(path, "$fs_root$", "intro_on");
                convert_path_separators(path);
            }

        public:
            CCC_IntroEnabled(pcstr name, int* value) : CCC_Integer(name, value, 0, 1)
            {
                string_path path;
                flag_path(path);
                struct stat st;
                *value = stat(path, &st) == 0 ? 1 : 0;
            }
            void Execute(pcstr args) override
            {
                CCC_Integer::Execute(args);
                string_path path;
                flag_path(path);
                if (GetValue())
                {
                    if (FILE* f = fopen(path, "wb"))
                        fclose(f);
                }
                else
                    remove(path);
            }
            void Save(IWriter*) override {}
        };
        static int s_intro_enabled = 0;
        CMD2(CCC_IntroEnabled, "intro_enabled", &s_intro_enabled);

        // «Отправить логи» (вкладка «Игра»): архив журналов -- в Telegram разработчика (LogShare.kt, 24.10).
        class CCC_SendLogs final : public IConsole_Command
        {
        public:
            CCC_SendLogs(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override
            {
                FlushLog();
                android_activity_call_void("sendLogs");
            }
            void Save(IWriter*) override {}
        };
        CMD1(CCC_SendLogs, "android_send_logs");
        // Окно приветствия открытого тестирования: 1 -- больше не показывать (ui_mobile_notice.script, 24.10).
        static int s_welcome_hidden = 0;
        CMD4(CCC_Integer, "android_welcome_hidden", &s_welcome_hidden, 0, 1);
        // 1 -- SSAO уже один раз принудительно выключен у этого игрока (25.10; ui_mobile_notice.script, try_welcome).
        static int s_ssao_reset = 0;
        CMD4(CCC_Integer, "android_ssao_reset", &s_ssao_reset, 0, 1);
        // 1 -- показ рук уже один раз включён у этого игрока (18.11).
        static int s_hands_shown = 0;
        CMD4(CCC_Integer, "android_hands_shown", &s_hands_shown, 0, 1);

        // Встроенный мод «Повелитель Зоны»: 1 -- включён игроком (Опции > Игра, после «Моды»; mobile_adapt.script).
        static int s_zone_master = 0;
        CMD4(CCC_Integer, "zone_master", &s_zone_master, 0, 1);

        static int s_mods_enabled = 0;
        static int s_mods_access = 0;
        CMD2(CCC_ModsEnabled, "mods_enabled", &s_mods_enabled);
        CMD4(CCC_TouchInt, "mods_access", &s_mods_access, 0, 1);
        CMD2(CCC_ModsAccessUpdate, "mods_access_update", s_mods_access);
        CMD1(CCC_ModsRequestAccess, "mods_request_access");
        CMD1(CCC_ModsInstCmd, "mods_inst_cmd");
        CMD1(CCC_ModsInstPoll, "mods_inst_poll");
        CMD3(CCC_String, "mods_inst_state", s_mods_inst_state, sizeof(s_mods_inst_state));
        // Обновление игры с сайта (SiteLink.kt): окно «Вышло обновление» в главном меню (ui_mobile_notice.script).
        // update_cmd start|cancel|later|ack -> updateCommand(); update_poll -> updateStatus() -> update_state.
        static string256 s_update_state = "none";
        class CCC_UpdateCmd final : public IConsole_Command
        {
        public:
            CCC_UpdateCmd(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = false; }
            void Execute(pcstr args) override { android_activity_call_str("updateCommand", args); }
            void Save(IWriter*) override {}
        };
        class CCC_UpdatePoll final : public IConsole_Command
        {
        public:
            CCC_UpdatePoll(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override
            {
                string256 buf;
                if (android_activity_get_str("updateStatus", buf, sizeof(buf)))
                    xr_strcpy(s_update_state, buf);
            }
            void Save(IWriter*) override {}
        };
        CMD1(CCC_UpdateCmd, "update_cmd");
        CMD1(CCC_UpdatePoll, "update_poll");
        CMD3(CCC_String, "update_state", s_update_state, sizeof(s_update_state));
        // Окна с сайта (админ-панель, SiteLink.kt, ui_mobile_remote.script): notice_poll -> noticeStatus() -> notice_state;
        // notice_cmd shown|url N -> noticeCommand(). Буфер больше, чем у update_state: в окне есть текст и три кнопки.
        static char s_notice_state[4096] = "none";
        // Скрипт читает значение консольной строки через GetStatus, а в нём всего 256 знаков (TStatus): длинное окно
        // приходило пустым. Поэтому то же состояние ещё и кусками по 250 знаков: notice_p0 .. notice_p15 (12.11).
        static char s_notice_parts[16][256];
        static char s_notice_part_names[16][16];
        class CCC_NoticeCmd final : public IConsole_Command
        {
        public:
            CCC_NoticeCmd(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = false; }
            void Execute(pcstr args) override { android_activity_call_str("noticeCommand", args); }
            void Save(IWriter*) override {}
        };
        class CCC_NoticePoll final : public IConsole_Command
        {
        public:
            CCC_NoticePoll(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override
            {
                static char buf[4096];
                if (android_activity_get_str("noticeStatus", buf, sizeof(buf)))
                {
                    xr_strcpy(s_notice_state, buf);
                    const size_t len = xr_strlen(buf);
                    for (size_t i = 0; i < 16; i++)
                    {
                        const size_t from = i * 250;
                        if (from >= len)
                        {
                            s_notice_parts[i][0] = 0;
                            continue;
                        }
                        const size_t n = len - from < 250 ? len - from : 250;
                        memcpy(s_notice_parts[i], buf + from, n);
                        s_notice_parts[i][n] = 0;
                    }
                }
            }
            void Save(IWriter*) override {}
        };
        CMD1(CCC_NoticeCmd, "notice_cmd");
        CMD1(CCC_NoticePoll, "notice_poll");
        CMD3(CCC_String, "notice_state", s_notice_state, sizeof(s_notice_state));
        for (int i = 0; i < 16; i++)
        {
            xr_sprintf(s_notice_part_names[i], "notice_p%d", i);
            s_notice_parts[i][0] = 0;
            Console->AddCommand(xr_new<CCC_String>(s_notice_part_names[i], s_notice_parts[i], 256));
        }
    }
#endif
    // CMD3(CCC_Mask, "rs_disable_objects_as_crows",&psDeviceFlags, rsDisableObjectsAsCrows );
    CMD1(CCC_Fullscreen, "rs_fullscreen");
    CMD1(CCC_Refresh60hz, "rs_refresh_60hz");
    CMD3(CCC_Mask, "rs_stats", &psDeviceFlags, rsStatistic);
    CMD3(CCC_Mask, "rs_fps", &psDeviceFlags, rsShowFPS);
    CMD3(CCC_Mask, "rs_fps_graph", &psDeviceFlags, rsShowFPSGraph);
    CMD4(CCC_Float, "rs_vis_distance", &psVisDistance, 0.4f, 1.5f);

    CMD3(CCC_Mask, "rs_cam_pos", &psDeviceFlags, rsCameraPos);
#ifdef DEBUG
    CMD3(CCC_Mask, "rs_occ_draw", &psDeviceFlags, rsOcclusionDraw);
// CMD4(CCC_Integer, "rs_skeleton_update", &psSkeletonUpdate, 2, 128 );
#endif // DEBUG

    CMD2(CCC_Gamma, "rs_c_gamma", &ps_gamma);
    CMD2(CCC_Gamma, "rs_c_brightness", &ps_brightness);
    CMD2(CCC_Gamma, "rs_c_contrast", &ps_contrast);
    // CMD4(CCC_Integer, "rs_vb_size", &rsDVB_Size, 32, 4096);
    // CMD4(CCC_Integer, "rs_ib_size", &rsDIB_Size, 32, 4096);

    // Texture manager
    CMD4(CCC_Integer, "texture_lod", &psTextureLOD, 0, 4);
    CMD4(CCC_Integer, "net_dedicated_sleep", &psNET_DedicatedSleep, 0, 64);

    // General video control
    CMD1(CCC_VidMonitor, "vid_monitor");
    CMD1(CCC_VidMode, "vid_mode");
#if defined(XR_PLATFORM_ANDROID)
    CMD1(CCC_MemPurge, "mem_purge");
#endif
#if defined(XR_PLATFORM_ANDROID)
    CMD2(CCC_VidCustom, "vid_custom_w", &g_vid_custom_w);
    CMD2(CCC_VidCustom, "vid_custom_h", &g_vid_custom_h);
    CMD2(CCC_UiFlag, "vid_custom_ui", &g_vid_custom_ui);
#endif
    CMD1(CCC_VidWindowMode, "vid_window_mode");

#ifdef DEBUG
    CMD3(CCC_Token, "vid_bpp", &psDeviceMode.BitsPerPixel, vid_bpp_token);
#endif // DEBUG

    CMD1(CCC_VID_Reset, "vid_restart");

    // Sound
    CMD2(CCC_Float, "snd_volume_eff", &psSoundVEffects);
#if defined(XR_PLATFORM_ANDROID)
    CMD1(CCC_MusicVolume, "snd_volume_music");
#else
    CMD2(CCC_Float, "snd_volume_music", &psSoundVMusic);
#endif
    CMD1(CCC_SND_Restart, "snd_restart");
    CMD3(CCC_Mask, "snd_acceleration", &psSoundFlags, ss_Hardware);
    CMD3(CCC_Mask, "snd_efx", &psSoundFlags, ss_EFX);
    CMD3(CCC_Mask, "snd_use_float32", &psSoundFlags, ss_UseFloat32);
    CMD4(CCC_Integer, "snd_targets", &psSoundTargets, 4, 256);
    CMD4(CCC_Integer, "snd_log_all", &psSoundLogAll, 0, 1);
    extern ENGINE_API int g_dbg_hide_npc;
    CMD4(CCC_Integer, "npc_hide", &g_dbg_hide_npc, 0, 1);
    CMD4(CCC_Integer, "snd_cache_size", &psSoundCacheSizeMB, 4, 64);

#ifdef DEBUG
    CMD3(CCC_Mask, "snd_stats", &g_stats_flags, st_sound);
    CMD3(CCC_Mask, "snd_stats_min_dist", &g_stats_flags, st_sound_min_dist);
    CMD3(CCC_Mask, "snd_stats_max_dist", &g_stats_flags, st_sound_max_dist);
    CMD3(CCC_Mask, "snd_stats_ai_dist", &g_stats_flags, st_sound_ai_dist);
    CMD3(CCC_Mask, "snd_stats_info_name", &g_stats_flags, st_sound_info_name);
    CMD3(CCC_Mask, "snd_stats_info_object", &g_stats_flags, st_sound_info_object);

    CMD4(CCC_Integer, "error_line_count", &g_ErrorLineCount, 6, 1024);
#endif // DEBUG

    // Mouse
    CMD3(CCC_Mask, "mouse_invert", &psMouseInvert, 1);
    psMouseSens = 0.12f;
    CMD4(CCC_Float, "mouse_sens", &psMouseSens, 0.001f, 0.6f);

    // Gamepad
    CMD3(CCC_Mask, "gamepad_invert_x", &psControllerFlags, ControllerInvertX);
    CMD3(CCC_Mask, "gamepad_invert_y", &psControllerFlags, ControllerInvertY);
    CMD4(CCC_Float, "gamepad_stick_sens_x", &psControllerStickSensX, 0.00001f, 2.0f);
    CMD4(CCC_Float, "gamepad_stick_sens_y", &psControllerStickSensY, 0.00001f, 2.0f);
    CMD4(CCC_Float, "gamepad_stick_inner_deadzone", &psControllerStickInnerDeadZone, 0.0f, 1.0f);
    CMD4(CCC_Float, "gamepad_stick_outer_deadzone", &psControllerStickOuterDeadZone, 0.0f, 1.0f);
    //CMD4(CCC_Float, "gamepad_stick_angular_deadzone", &psControllerStickAngularDeadZone, 0.0f, 1.0f);
    CMD4(CCC_Float, "gamepad_sensor_sens", &psControllerSensorSens, 0.01f, 3.f);
    CMD4(CCC_Float, "gamepad_sensor_deadzone", &psControllerSensorDeadZone, 0.001f, 1.f);
    CMD3(CCC_Mask,  "gamepad_sensors_enable", &psControllerFlags, ControllerEnableSensors);
    CMD4(CCC_Float, "gamepad_cursor_autohide_time", &psControllerCursorAutohideTime, 0.5f, 3.f);

    // Camera
#if defined(XR_PLATFORM_ANDROID)
    {
        // Инерцию камеры ставит сетевая игра (CActorMP, CSpectator) и возвращает,
        // только когда игрок уходит с уровня как положено. Android пишет user.ltx
        // при потере фокуса -- 0.7 из оборванной сетевой игры оставалась в
        // одиночной: камера «плыла» и сильнее качалась при ходьбе. Не сохраняем.
        class CCC_SessionFloat final : public CCC_Float
        {
        public:
            using CCC_Float::CCC_Float;
            void Save(IWriter*) override {}
        };
        CMD2(CCC_SessionFloat, "cam_inert", &psCamInert);
    }
#else
    CMD2(CCC_Float, "cam_inert", &psCamInert);
#endif
    CMD2(CCC_Float, "cam_slide_inert", &psCamSlideInert);

    CMD1(CCC_renderer, "renderer");

    if (!GEnv.isDedicatedServer)
        CMD1(CCC_soundDevice, "snd_device");

    // psSoundRolloff = pSettings->r_float ("sound","rolloff"); clamp(psSoundRolloff, EPS_S, 2.f);
    psSoundOcclusionScale = pSettings->r_float("sound", "occlusion_scale");
    clamp(psSoundOcclusionScale, 0.1f, .5f);

    extern int g_Dump_Export_Obj;
    extern int g_Dump_Import_Obj;
    CMD4(CCC_Integer, "net_dbg_dump_export_obj", &g_Dump_Export_Obj, 0, 1);
    CMD4(CCC_Integer, "net_dbg_dump_import_obj", &g_Dump_Import_Obj, 0, 1);

#ifdef DEBUG
    CMD1(CCC_DumpOpenFiles, "dump_open_files");
#endif

    CMD1(CCC_ExclusiveMode, "input_exclusive_mode");
#if defined(XR_PLATFORM_WINDOWS) // XXX: enable (remove ifdef) when text console will be available on Linux
    extern int g_svTextConsoleUpdateRate;
    CMD4(CCC_Integer, "sv_console_update_rate", &g_svTextConsoleUpdateRate, 1, 100);
#endif
    extern int g_svDedicateServerUpdateReate;
    CMD4(CCC_Integer, "sv_dedicated_server_update_rate", &g_svDedicateServerUpdateReate, 1, 1000);

    CMD1(CCC_HideConsole, "hide");

#ifdef DEBUG
    extern BOOL debug_destroy;
    CMD4(CCC_Integer, "debug_destroy", &debug_destroy, 0, 1);

    extern int g_bShowRedText;
    CMD4(CCC_Integer, "debug_show_red_text", &g_bShowRedText, 0, 1);
#endif

    extern int ps_disable_lens_flare;
    CMD4(CCC_Integer, "disable_lens_flare", &ps_disable_lens_flare, 0, 1);
};
