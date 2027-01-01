#pragma once

#pragma warning(push)
#pragma warning(disable : 4995)
#if defined(XR_PLATFORM_WINDOWS)
#include <io.h>
#endif
#pragma warning(pop)
#include "Common/Util.hpp"
#include "LocatorAPI_defs.h"
//#include "xrCore/Threading/Lock.hpp"
#include "xrCommon/xr_map.h"
#include "xrCommon/xr_unordered_map.h"
#include "xrCommon/xr_smart_pointers.h"
#include "xrCommon/predicates.h"
#include "Common/Noncopyable.hpp"

#include <functional>
#include <mutex>
#include <shared_mutex>

#if defined(XR_PLATFORM_POSIX)
#include <stdint.h>
#define _A_HIDDEN      0x02
#define _A_SUBDIR 0x00000010

#if defined(XR_ARCHITECTURE_X64) || defined(XR_ARCHITECTURE_E2K) || defined(XR_ARCHITECTURE_PPC64)
#define _finddata_t _finddata64i32_t
#elif defined(XR_ARCHITECTURE_X86) || defined(XR_ARCHITECTURE_ARM) || defined(XR_ARCHITECTURE_ARM64) || defined(XR_ARCHITECTURE_PPC)
#define _finddata_t _finddata32_t
#endif

typedef int64_t __int64;
typedef __int64 __time64_t;
typedef long __time32_t;
typedef unsigned long _fsize_t;

struct _finddata64i32_t {
    unsigned attrib;
    __time64_t time_create;
    __time64_t time_access;
    __time64_t time_write;
    _fsize_t size;
    char name[FILENAME_MAX];
};

struct _finddata32_t
{
    unsigned attrib;
    __time32_t time_create;
    __time32_t time_access;
    __time32_t time_write;
    _fsize_t size;
    char name[FILENAME_MAX];
};
#endif

class CStreamReader;
class Lock;

enum class FSType
{
    Virtual = 1,
    External = 2,
    Any = Virtual | External,
};

IMPLEMENT_ENUM_FLAG_OPERATORS(FSType, int);

class FileStatus
{
public:
    bool Exists;
    bool External; // File can be accessed only as external

    FileStatus(bool exists, bool external)
        : Exists(exists), External(external) {}

    operator bool() const { return Exists; }
};

#if defined(XR_PLATFORM_ANDROID)
// Языки текста и озвучки (коды папок в localization/: rus, eng, ukr...).
// Выбор хранится в language.ltx в корне игры и действует со следующего запуска.
extern XRCORE_API string64 g_android_languages;  // найденные, через пробел
extern XRCORE_API string32 g_android_text_lang;  // выбранный язык текста
extern XRCORE_API string32 g_android_voice_lang; // выбранный язык озвучки
XRCORE_API void android_save_language();
// Папка игры в «STALKER/<игра>» и прежняя _appdata_: синхронизация сохранений и user.ltx.
// wait -- выполнить сейчас и дождаться (выход из игры), иначе в фоне.
XRCORE_API void android_appdata_sync(bool wait);
// Опрос завершённой фоновой работы со снимком сохранения: ставит рендер, зовёт GamePersistent каждый кадр.
extern XRCORE_API void (*g_android_shot_poll)();
// Фоновые записи (сохранение, снимок сохранения) регистрируют здесь функцию, которая их дожидается и
// завершает; выход из игры вызывает все, прежде чем процесс будет убит (иначе сохранение пропадает).
XRCORE_API void android_add_flush_hook(void (*hook)());
XRCORE_API void android_flush_pending();
#endif

#if defined(XR_PLATFORM_ANDROID)
// Режим xrMPE (кооператив): включён -xrmpe или файлом xrmpe_on, архивы мода найдены (android_mount_xrmpe).
extern XRCORE_API bool g_xrmpe_mode;
#endif

class XRCORE_API CLocatorAPI : Noncopyable
{
    friend class FS_Path;

public:
    // IMPORTNT: don't replace u32 with size_t for this struct
    // (Letter A in the first word is forgotten intentionally,
    //  size_t will blow up the engine compatibility with it's resources)
    struct file
    {
        pcstr name; // low-case name
        size_t vfs; // 0xffffffff - standart file
        u32 crc; // contents CRC
        u32 ptr; // pointer inside vfs
        u32 size_real; //
        u32 size_compressed; // if (size_real==size_compressed) - uncompressed
        u32 modif; // for editor
    };

    struct archive
    {
        size_t size = 0;
        size_t vfs_idx = size_t(-1);
        shared_str path;
        u32 modif = 0;
#if defined(XR_PLATFORM_WINDOWS)
        void *hSrcFile = nullptr;
        void *hSrcMap = nullptr;
#elif defined(XR_PLATFORM_POSIX)
        int hSrcFile = 0;
#else
#   error Select or add implementation for your platform
#endif
        CInifile* header = nullptr;
#if defined(XR_PLATFORM_ANDROID)
        // Часть архива языка: 0 -- весь, 1 -- всё, кроме звуков (язык текста),
        // 2 -- только звуки (язык озвучки), 3 -- только тексты, под
        // text\rus_ref\ (сверка имён). См. android_mount_localization.
        u8 android_part = 0;
#endif

        archive() = default;
        void open();
        void close();
    };

    // IMPORTNT: don't replace u32 with size_t for this struct
    // (Letter A in the first word is forgotten intentionally,
    //  size_t will blow up the engine compatibility with it's resources)
    struct XRCORE_API archive_file_header
    {
        u16  size; // size of following members:
        u32  size_real;
        u32  size_compr;
        u32  crc;
        //char name[]; // there's a string with variable size between crc and ptr
        string_path name; // but we use fixed-size string for simplicity
        u32  ptr;

        // Used in file name string size calculation
        static constexpr auto ELEMENTS_SIZE = sizeof(size_real) + sizeof(size_compr) + sizeof(crc) + sizeof(ptr);

        archive_file_header(IReader& reader);
        archive_file_header(IWriter& writer, pcstr file_name, u32 real_size, u32 compressed_size, u32 crc_sum, u32 pointer);
    };

    using archives_vec = xr_vector<archive>;
    archives_vec m_archives;
    void LoadArchive(archive& A, pcstr entrypoint = nullptr);

private:
    struct file_pred
    {
        bool operator()(const file& x, const file& y) const { return xr_strcmp(x.name, y.name) < 0; }
    };

    using PathMap = xr_map<pcstr, FS_Path*, pred_str>;
    PathMap m_paths;

    using files_set = xr_set<file, file_pred>;
    using files_it = files_set::iterator;

    // Список файлов игры. Дерево держит порядок имён (обход папок), а поиск по полному имени идёт через таблицу
    // хэшей: озвучка каждого сталкера перебирает тысячи имён, которых нет, и дерево на каждое сравнивало по 17
    // длинных строк. На Redmi 9A первый сталкер останавливал игру на 4,7 с, на 888 -- на 0,6-0,9 с.
    // Имя файла освобождать только ПОСЛЕ erase: по нему считается хэш.
    class files_registry
    {
        files_set m_set;
        xr_unordered_map<u64, files_it> m_index;
        mutable std::shared_mutex m_guard;
        bool m_collision = false; // у двух имён совпал хэш: чего нет в таблице, ищем и в дереве

        static u64 hash(pcstr name)
        {
            size_t left = strlen(name);
            u64 h = 0x9E3779B97F4A7C15ull ^ left;
            while (left)
            {
                u64 part = 0;
                const size_t n = left < sizeof(part) ? left : sizeof(part);
                memcpy(&part, name, n);
                h = (h ^ part) * 0xFF51AFD7ED558CCDull;
                h ^= h >> 32;
                name += n;
                left -= n;
            }
            return h;
        }

        void forget(files_it it)
        {
            const auto known = m_index.find(hash(it->name));
            if (known != m_index.end() && known->second == it)
                m_index.erase(known);
        }

    public:
        files_it begin() const { return m_set.begin(); }
        files_it end() const { return m_set.end(); }
        size_t size() const { return m_set.size(); }
        files_it lower_bound(const file& desc) const { return m_set.lower_bound(desc); }

        files_it find(pcstr name) const
        {
            std::shared_lock<std::shared_mutex> lock(m_guard);
            const auto known = m_index.find(hash(name));
            if (known != m_index.end() && 0 == xr_strcmp(known->second->name, name))
                return known->second;
            if (!m_collision)
                return m_set.end();
            file desc;
            desc.name = name;
            return m_set.find(desc);
        }
        files_it find(const file& desc) const { return find(desc.name); }

        // Имена, которые начинаются с prefix, лежат в дереве подряд. visit получает остаток имени, false -- хватит.
        template <typename Visit>
        void starting(pcstr prefix, Visit&& visit) const
        {
            std::shared_lock<std::shared_mutex> lock(m_guard);
            const size_t length = strlen(prefix);
            file desc;
            desc.name = prefix;
            for (auto it = m_set.lower_bound(desc); it != m_set.end(); ++it)
                if (0 != strncmp(it->name, prefix, length) || !visit(it->name + length))
                    return;
        }

        std::pair<files_it, bool> insert(const file& desc)
        {
            std::unique_lock<std::shared_mutex> lock(m_guard);
            const auto result = m_set.insert(desc);
            if (result.second && !m_index.emplace(hash(desc.name), result.first).second)
                m_collision = true;
            return result;
        }

        void erase(files_it it)
        {
            std::unique_lock<std::shared_mutex> lock(m_guard);
            forget(it);
            m_set.erase(it);
        }
        void erase(const file& desc)
        {
            const files_it it = find(desc);
            if (it != end())
                erase(it);
        }

        void clear()
        {
            std::unique_lock<std::shared_mutex> lock(m_guard);
            m_index.clear();
            m_set.clear();
            m_collision = false;
        }
    };

    using FFVec = xr_vector<_finddata_t>;
    FFVec rec_files;

    int m_iLockRescan;
    void check_pathes();

    files_registry m_files;
    bool bNoRecurse{ true };

    Lock* m_auth_lock;
    u64 m_auth_code{};
#if defined(XR_PLATFORM_ANDROID)
    // Файлы из архивов игры (последний архив перекрывает прежние) -- CRC из
    // заголовка архива. По ним сверка файлов считается так, как у клиента на
    // чистой игре: файлы порта (шейдеры Vulkan, скрипты) в неё не входят.
    struct archive_crc
    {
        u32 crc;
        u32 size_real;
    };
    xr_map<xr_string, archive_crc> m_archive_crcs;
    u64 m_auth_code_vanilla{};
#endif

    const file* RegisterExternal(pcstr name);
    const file* Register(pcstr name, size_t vfs, u32 crc, u32 ptr, u32 size_real, u32 size_compressed, u32 modif);
    void ProcessArchive(pcstr path);
    void ProcessOne(pcstr path, const _finddata_t& entry);
    bool Recurse(pcstr path);
#if defined(XR_PLATFORM_ANDROID)
    // Папка модов в общей памяти устройства (как папка игры на ПК): её файлы
    // встают поверх файлов игры. Имя в FS -- как у файла игры, а читается
    // файл из папки модов (там регистр букв свой, у Windows-модов любой).
    xr_map<xr_string, xr_string> m_mod_redirect;
    void android_mount_mods();
    // xrMPE (кооператив): архивы из папки xrmpe/ в папке игрока -- patches/, mp/, addons/ -- подключаются, когда режим
    // включён ключом -xrmpe или файлом xrmpe_on (его кладёт лаунчер). Порядок: патчи, карты, аддон (аддон главнее).
    void android_mount_xrmpe();
    // Языки: localization/<код>/*.db; текст и озвучка -- из разных архивов
    // по выбору игрока (language.ltx в корне игры).
    void android_mount_localization(pcstr localization_path);
    void android_mount_localization_late();
    void android_mount_language(pcstr code, u8 part, bool late);
    u8 m_android_next_archive_part = 0;
    xr_string m_android_loc_base;
    bool m_android_loc_late = false;
    struct mod_file
    {
        xr_string name, real;
        u32 size, mtime;
    };
    void android_probe_mod_files(xr_vector<xr_string>& archives, xr_vector<mod_file>& loose);
    void android_scan_mods(const xr_string& real_dir, const xr_string& rel_dir,
        xr_vector<xr_string>& archives, xr_vector<mod_file>& loose);
#endif

    files_it file_find_it(pcstr n);

public:
    enum : u32
    {
        flNeedRescan = (1 << 0),
        flBuildCopy = (1 << 1),
        flReady = (1 << 2),
        flEBuildCopy = (1 << 3),
        flEventNotificator = (1 << 4),
        flTargetFolderOnly = (1 << 5),
        flCacheFiles = (1 << 6),
        flScanAppRoot = (1 << 7),
        flNeedCheck = (1 << 8),
        flDumpFileActivity = (1 << 9),
    };
    Flags32 m_Flags;
    u32 dwAllocGranularity;
    u32 dwOpenCounter;

private:
    void check_cached_files(pstr fname, const size_t& fname_size, const file& desc, pcstr& source_name);

    void file_from_cache_impl(IReader*& R, pstr fname, const file& desc);
    void file_from_cache_impl(CStreamReader*& R, pstr fname, const file& desc);
    template <typename T>
    void file_from_cache(T*& R, pstr fname, const size_t& fname_size, const file& desc, pcstr& source_name);

    void file_from_archive(IReader*& R, pcstr fname, const file& desc);
    void file_from_archive(CStreamReader*& R, pcstr fname, const file& desc);

    void copy_file_to_build(IWriter* W, IReader* r);
    void copy_file_to_build(IWriter* W, CStreamReader* r);
    template <typename T>
    void copy_file_to_build(T*& R, pcstr source_name);

    bool check_for_file(pcstr path, pcstr _fname, string_path& fname, const file*& desc);

    template <typename T>
    T* r_open_impl(pcstr path, pcstr _fname);

    void setup_fs_path(pcstr fs_name, string_path& fs_path);
    void setup_fs_path(pcstr fs_name);
    IReader* setup_fs_ltx(pcstr fs_name);

public:
    CLocatorAPI();
    ~CLocatorAPI();
    void _initialize(u32 flags, pcstr target_folder = nullptr, pcstr fs_name = nullptr);
    void _destroy();

    CStreamReader* rs_open(pcstr initial, pcstr N);
    IReader* r_open(pcstr initial, pcstr N);
    IReader* r_open(pcstr N) { return r_open(nullptr, N); }
#if defined(XR_PLATFORM_ANDROID)
    // Путь на диске, по которому r_open открыл бы обычный файл (регистр, подмена модов); false -- нет такого
    // или файл в архиве.
    bool open_path(pcstr N, string_path& out);
#endif
    void r_close(IReader*& S);
    void r_close(CStreamReader*& fs);

    IWriter* w_open(pcstr initial, pcstr N);
    IWriter* w_open(pcstr N) { return w_open(nullptr, N); }
    IWriter* w_open_ex(pcstr initial, pcstr N);
    IWriter* w_open_ex(pcstr N) { return w_open_ex(nullptr, N); }
    void w_close(IWriter*& S);
    // For registered files only
    const file* GetFileDesc(pcstr path);
    // Имя файла из реестра, совпадающее с path без учёта регистра (nullptr -- нет).
    pcstr find_nocase(pcstr path);

    // Обойти файлы папки initial, чьи имена начинаются с name (регистр -- как у update_path). visit получает остаток
    // имени, false -- хватит. Один проход вместо проверки каждого возможного имени.
    void files_starting(pcstr initial, pcstr name, const std::function<bool(pcstr)>& visit);

    FileStatus exist(pcstr N, FSType fsType = FSType::Virtual);
    FileStatus exist(pcstr path, pcstr name, FSType fsType = FSType::Virtual);
    FileStatus exist(string_path& fn, pcstr path, pcstr name, FSType fsType = FSType::Virtual);
    FileStatus exist(string_path& fn, pcstr path, pcstr name, pcstr ext, FSType fsType = FSType::Virtual);

    bool can_write_to_folder(pcstr path);
    bool can_write_to_alias(pcstr path);
    bool can_modify_file(pcstr fname);
    bool can_modify_file(pcstr path, pcstr name);

    bool dir_delete(pcstr path, pcstr nm, bool remove_files);
    bool dir_delete(pcstr full_path, bool remove_files) { return dir_delete(nullptr, full_path, remove_files); }
    void file_delete(pcstr path, pcstr nm);
    void file_delete(pcstr full_path) { file_delete(nullptr, full_path); }
    void file_copy(pcstr src, pcstr dest);
    void file_rename(pcstr src, pcstr dest, bool overwrite = true);
    int file_length(pcstr src);

    u32 get_file_age(pcstr nm);
    void set_file_age(pcstr nm, u32 age);

    xr_vector<pstr>* file_list_open(pcstr initial, pcstr folder, u32 flags = FS_ListFiles);
    xr_vector<pstr>* file_list_open(pcstr path, u32 flags = FS_ListFiles);
    void file_list_close(xr_vector<pstr>*& lst);

    bool path_exist(pcstr path);
#if defined(XR_PLATFORM_ANDROID)
    // Файл path\name подменён файлом из папки модов: true, в native -- путь копии игры/порта на диске (22.10).
    bool android_mod_override(pcstr path, pcstr name, string_path& native);
#endif
    FS_Path* get_path(pcstr path);
    bool get_path(pcstr path, FS_Path** outPath);
    FS_Path* append_path(pcstr path_alias, pcstr root, pcstr add, bool recursive);
    pcstr update_path(string_path& dest, pcstr initial, pcstr src, bool crashOnNotFound = true);

    size_t file_list(FS_FileSet& dest, pcstr path, u32 flags = FS_ListFiles, pcstr mask = nullptr);

    void unload_archive(archive& A);

    void auth_generate(xr_vector<shared_str>& ignore, xr_vector<shared_str>& important);
    u64 auth_get();
#if defined(XR_PLATFORM_ANDROID)
    u64 auth_get_vanilla(); // сверка по одним архивам игры -- как у клиента на чистой игре
    // то же по списку файлов оригинального ЧН 1.5.10; variant: бит 0 -- CRC
    // system.ltx, биты 1-2 -- что сверяется (0 конфиги и шейдеры, 1 шейдеры, 2 конфиги)
    u64 auth_get_original_cs(u32 variant);
#endif
    void auth_runtime(void*);

    // Файл записан в обход FS.w_open (фоновым потоком) -- занести его в реестр.
    bool register_written_file(pcstr os_path) { return RegisterExternal(os_path) != nullptr; }
    void rescan_path(pcstr full_path, bool bRecurse);
    // editor functions
    void rescan_pathes();
    void lock_rescan();
    void unlock_rescan();
};

extern XRCORE_API xr_unique_ptr<CLocatorAPI> xr_FS;
#define FS (*xr_FS)
