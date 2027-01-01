// LocatorAPI.cpp: implementation of the CLocatorAPI class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif
#pragma hdrstop // huh?

#if defined(XR_PLATFORM_ANDROID)
extern XRCORE_API void android_clean_save_name(pstr s);
#endif

#if defined(XR_PLATFORM_WINDOWS)
#include <direct.h>
#include <sys/stat.h>
#include <sys/utime.h>
#elif defined(XR_PLATFORM_POSIX)
#include <SDL.h>
#include <glob.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <atomic>
#include <future>
#include <map>
#include <mutex>
#include <unordered_map>
#include <algorithm>
#include <set>
#include <string>
#include <thread>
#endif

#include "FS_internal.h"
#include "stream_reader.h"
#include "file_stream_reader.h"
#include "xrCore/Threading/Lock.hpp"
#include "Crypto/trivial_encryptor.h"

constexpr size_t VFS_STANDARD_FILE = std::numeric_limits<size_t>::max();

const u32 BIG_FILE_READER_WINDOW_SIZE = 1024 * 1024;

xr_unique_ptr<CLocatorAPI> xr_FS;

#ifdef _EDITOR
static constexpr pcstr FSLTX = "fs.ltx"
#else
static constexpr pcstr FSLTX = "fsgame.ltx";
#endif

struct _open_file
{
    union
    {
        IReader* _reader;
        CStreamReader* _stream_reader;
    };
    shared_str _fn;
    u32 _used;
};

template <typename T>
struct eq_pointer;

template <>
struct eq_pointer<IReader>
{
    IReader* _val;
    eq_pointer(IReader* p) : _val(p) {}
    bool operator()(_open_file& itm) const { return _val == itm._reader; }
};

template <>
struct eq_pointer<CStreamReader>
{
    CStreamReader* _val;
    eq_pointer(CStreamReader* p) : _val(p) {}
    bool operator()(_open_file& itm) const { return _val == itm._stream_reader; }
};

struct eq_fname_free
{
    shared_str _val;
    eq_fname_free(shared_str s) : _val(s) {}
    bool operator()(_open_file& itm) const { return _val == itm._fn && itm._reader == nullptr; }
};

struct eq_fname_check
{
    shared_str _val;
    eq_fname_check(shared_str s) : _val(s) {}
    bool operator()(_open_file& itm) const { return _val == itm._fn && itm._reader != nullptr; }
};

XRCORE_API xr_vector<_open_file> g_open_files;

void _check_open_file(const shared_str& _fname)
{
    auto it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_fname_check(_fname));
    if (it != g_open_files.end())
        Log("file opened at least twice", _fname.c_str());
}

_open_file& find_free_item(const shared_str& _fname)
{
    auto it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_fname_free(_fname));
    if (it == g_open_files.end())
    {
        g_open_files.resize(g_open_files.size() + 1);
        _open_file& _of = g_open_files.back();
        _of._fn = _fname;
        _of._used = 0;
        return _of;
    }
    return *it;
}

void setup_reader(CStreamReader* _r, _open_file& _of) { _of._stream_reader = _r; }
void setup_reader(IReader* _r, _open_file& _of) { _of._reader = _r; }
template <typename T>
void _register_open_file(T* _r, pcstr _fname)
{
    Lock _lock;
    _lock.Enter();

    shared_str f = _fname;
    _check_open_file(f);

    _open_file& _of = find_free_item(_fname);
    setup_reader(_r, _of);
    _of._used += 1;

    _lock.Leave();
}

template <typename T>
void _unregister_open_file(T* _r)
{
    Lock _lock;
    _lock.Enter();

    auto it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_pointer<T>(_r));
    VERIFY(it != g_open_files.end());
    _open_file& _of = *it;
    _of._reader = nullptr;
    _lock.Leave();
}

XRCORE_API void _dump_open_files(int mode)
{
    if (mode == 1)
    {
        for (const auto& file : g_open_files)
        {
            Log("----opened files");
            if (file._reader != nullptr)
                Msg("[%d] fname:%s", file._used, file._fn.c_str());
        }
    }
    else
    {
        Log("----un-used");
        for (const auto& file : g_open_files)
        {
            if (file._reader == nullptr)
                Msg("[%d] fname:%s", file._used, file._fn.c_str());
        }
    }
    Log("----total count = ", g_open_files.size());
}

CLocatorAPI::CLocatorAPI() :
#ifdef CONFIG_PROFILE_LOCKS
    m_auth_lock(xr_new<Lock>(MUTEX_PROFILE_ID(CLocatorAPI::m_auth_lock)))
#else
    m_auth_lock(xr_new<Lock>())
#endif // CONFIG_PROFILE_LOCKS
{
    m_Flags.zero();
#if defined(XR_PLATFORM_WINDOWS)
    // get page size
    SYSTEM_INFO sys_inf;
    GetSystemInfo(&sys_inf);
    dwAllocGranularity = sys_inf.dwAllocationGranularity;
#elif defined(XR_PLATFORM_APPLE)
    dwAllocGranularity = getpagesize();
#elif defined(XR_PLATFORM_POSIX)
    dwAllocGranularity = sysconf(_SC_PAGE_SIZE);
#else
#   error Select or add implementation for your platform
#endif
    m_iLockRescan = 0;
    dwOpenCounter = 0;
}

CLocatorAPI::~CLocatorAPI()
{
    VERIFY(0 == m_iLockRescan);
    xr_delete(m_auth_lock);
}

const CLocatorAPI::file* CLocatorAPI::RegisterExternal(pcstr name)
{
    struct stat buffer;
    if (stat(name, &buffer) == -1)
        return nullptr;
    return Register(name, size_t(-1), 0, 0, buffer.st_size, buffer.st_size, u32(buffer.st_mtime));
}

const CLocatorAPI::file* CLocatorAPI::Register(
    pcstr name, size_t vfs, u32 crc, u32 ptr, u32 size_real, u32 size_compressed, u32 modif)
{
    ZoneScoped;

    string256 temp_file_name;
    xr_strcpy(temp_file_name, sizeof temp_file_name, name);
    xr_fs_strlwr(temp_file_name);

    restore_path_separators(temp_file_name);
    //Msg("Register[%d] [%s]",vfs,temp_file_name);

    // Register file
    file desc;
    // desc.name = xr_strlwr(xr_strdup(name));
    desc.name = temp_file_name;
    desc.vfs = vfs;
    desc.crc = crc;
    desc.ptr = ptr;
    desc.size_real = size_real;
    desc.size_compressed = size_compressed;
    desc.modif = modif & ~u32(0x3);
#if defined(XR_PLATFORM_ANDROID)
    if (vfs != size_t(-1))
        m_archive_crcs[temp_file_name] = { crc, size_real };
#endif
    // Msg("registering file %s - %d", name, size_real);
    // if file already exist - update info
    files_it I = m_files.find(desc);
    if (I != m_files.end())
    {
        //. Msg("-- file already scanned [%s]", I->name);
        desc.name = I->name;

        // sad but true, performance option
        // correct way is to erase and then insert new record:
        const_cast<file&>(*I) = desc;
        return &*I;
    }
    else
    {
        desc.name = xr_strdup(desc.name);
    }

    // otherwise insert file
    auto result = m_files.insert(desc).first;

    // Try to register folder(s)
    string_path temp;
    xr_strcpy(temp, sizeof temp, desc.name);
    string_path path;
    string_path folder;
    while (temp[0])
    {
        _splitpath(temp, path, folder, nullptr, nullptr);
        xr_strcat(path, folder);
#if defined(XR_PLATFORM_ANDROID)
        // Папка уже в реестре -- значит, и все, в которых она лежит: этот же цикл заносит их вместе с ней.
        if (exist(path))
            break;
#endif
        if (!exist(path))
        {
            desc.name = xr_strdup(path);
            desc.vfs = VFS_STANDARD_FILE;
            desc.ptr = 0;
            desc.size_real = 0;
            desc.size_compressed = 0;
            desc.modif = u32(-1);
            std::pair<files_it, bool> I2 = m_files.insert(desc);

            cpcstr failureDescription = "Failed to register file in filesystem.\n"
                "First argument is the file we tried to insert, "
                "second is the file that prevented the insertion.";
            R_ASSERT4(I2.second, failureDescription, path, I2.first->name);
        }
        xr_strcpy(temp, sizeof temp, folder);
        if (xr_strlen(temp))
            temp[xr_strlen(temp) - 1] = 0;
    }
    return &*result;
}

#if defined(XR_PLATFORM_WINDOWS)
IReader* open_chunk(void* ptr, u32 ID, pcstr archiveName, size_t archiveSize, bool shouldDecrypt = false)
{
    u32 dwType = INVALID_SET_FILE_POINTER;
    size_t dwSize = 0;
    DWORD read_byte;
    u32 pt = SetFilePointer(ptr, 0, nullptr, FILE_BEGIN);
    VERIFY(pt != INVALID_SET_FILE_POINTER);

    while (true)
    {
        bool res = ReadFile(ptr, &dwType, 4, &read_byte, nullptr);

        if (read_byte == 0)
            return nullptr;
        //. VERIFY(res&&(read_byte==4));

        u32 tempSize = 0;
        res = ReadFile(ptr, &tempSize, 4, &read_byte, nullptr);
        dwSize = tempSize;

        if (read_byte == 0)
            return nullptr;
        //. VERIFY(res&&(read_byte==4));

        if ((dwType & ~CFS_CompressMark) == ID)
        {
            u8* src_data = xr_alloc<u8>(dwSize);
            res = ReadFile(ptr, src_data, dwSize, &read_byte, nullptr);

            VERIFY(res && (read_byte == dwSize));
            if (dwType & CFS_CompressMark)
            {
                u8* dest = nullptr;
                size_t dest_sz = 0;

                if (shouldDecrypt) // Try WW key first
                    g_trivial_encryptor.decode(src_data, dwSize, src_data);

                bool result = _decompressLZ(&dest, &dest_sz, src_data, dwSize, archiveSize);

                if (!result && shouldDecrypt)
                {
                    // Let's try to decode with RU key
                    g_trivial_encryptor.encode(src_data, dwSize, src_data); // rollback
                    g_trivial_encryptor.decode(src_data, dwSize, src_data, trivial_encryptor::key_flag::russian);
                    result = _decompressLZ(&dest, &dest_sz, src_data, dwSize, archiveSize);
                }
                R_ASSERT3(result, "Can't decompress archive", archiveName);

                xr_free(src_data);
                return xr_new<CTempReader>(dest, dest_sz, 0);
            }
            return xr_new<CTempReader>(src_data, dwSize, 0);
        }

        pt = SetFilePointer(ptr, dwSize, nullptr, FILE_CURRENT);
        if (pt == INVALID_SET_FILE_POINTER)
            return nullptr;
    }
    return nullptr;
};
#elif defined(XR_PLATFORM_POSIX)
IReader* open_chunk(int fd, u32 ID, pcstr archiveName, size_t archiveSize, bool shouldDecrypt = false)
{
    u32 dwType;
    size_t dwSize = 0;
    ssize_t read_byte;
    ::lseek(fd, 0L, SEEK_SET);

    while (true)
    {
        read_byte = _read(fd, &dwType, 4);
        if (read_byte == -1)
            return nullptr;
        else if (read_byte == 0)
            return nullptr;

        u32 tempSize = 0;
        read_byte = _read(fd, &tempSize, 4);
        dwSize = tempSize;
        if (read_byte == -1)
            return nullptr;
        else if (read_byte == 0)
            return nullptr;

        if ((dwType & ~CFS_CompressMark) == ID)
        {
            u8* src_data = xr_alloc<u8>(dwSize);
            read_byte = _read(fd, src_data, dwSize);

            VERIFY(static_cast<size_t>(read_byte) == dwSize);
            if (dwType & CFS_CompressMark)
            {
                u8* dest = nullptr;
                size_t dest_sz = 0;

                if (shouldDecrypt)
                    g_trivial_encryptor.decode(src_data, dwSize, src_data);

                bool result = _decompressLZ(&dest, &dest_sz, src_data, dwSize, archiveSize);

                if (!result && shouldDecrypt)
                {
                    // Let's try to decode with RU key. Roll back the WW decode
                    // first, as the Windows open_chunk() above does: src_data
                    // holds WW-decoded garbage here, and RU-decoding garbage
                    // never succeeds.
                    g_trivial_encryptor.encode(src_data, dwSize, src_data); // rollback
                    g_trivial_encryptor.decode(src_data, dwSize, src_data, trivial_encryptor::key_flag::russian);
                    result = _decompressLZ(&dest, &dest_sz, src_data, dwSize, archiveSize);
                }

                if (!result && shouldDecrypt)
                {
                    // Unencrypted archive without an ini header (made by xrCompress
                    // without a key): roll back the RU decode and decompress as is.
                    g_trivial_encryptor.encode(src_data, dwSize, src_data, trivial_encryptor::key_flag::russian); // rollback
                    result = _decompressLZ(&dest, &dest_sz, src_data, dwSize, archiveSize);
                }
                R_ASSERT3(result, "Can't decompress archive", archiveName);

                xr_free(src_data);
                return xr_new<CTempReader>(dest, dest_sz, 0);
            }
            return xr_new<CTempReader>(src_data, dwSize, 0);
        }

        if(-1 == ::lseek(fd, dwSize, SEEK_CUR))
            return nullptr;
    }
    return nullptr;
};
#else
#   error Select or add implementation for your platform
#endif

#if defined(XR_PLATFORM_ANDROID)
// К113. Разобранные оглавления архивов. Оглавление зашифровано и сжато LZHUF (по биту за раз), и каждый запуск оно разбиралось
// заново. Копия годится, пока у архива те же путь, размер и время.
namespace
{
struct toc_head
{
    u32 magic, crc;
    u64 archive_size, archive_time, bytes, path_hash;
};
constexpr u32 TOC_MAGIC = 0x31434f54; // "TOC1"

bool toc_path(string_path& out, pcstr archive, u64& path_hash)
{
    pcstr app = getenv("XRAY_APP_PATH");
    if (!app || !app[0])
        return false;
    path_hash = 14695981039346656037ull;
    for (pcstr c = archive; *c; ++c)
        path_hash = (path_hash ^ u8(*c)) * 1099511628211ull;
    string_path dir;
    xr_sprintf(dir, "%s/toc_cache", app);
    ::mkdir(dir, 0770);
    xr_sprintf(out, "%s/%016llx.toc", dir, static_cast<unsigned long long>(path_hash));
    return true;
}

IReader* toc_load(pcstr archive, size_t size, u32 time)
{
    string_path path;
    toc_head want{};
    if (!toc_path(path, archive, want.path_hash))
        return nullptr;
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0)
        return nullptr;
    toc_head head{};
    struct stat st{};
    u8* data = nullptr;
    if (::read(fd, &head, sizeof head) == ssize_t(sizeof head) && ::fstat(fd, &st) == 0 && head.magic == TOC_MAGIC &&
        head.archive_size == size && head.archive_time == time && head.path_hash == want.path_hash && head.bytes &&
        head.bytes < (64u << 20) && u64(st.st_size) == sizeof head + head.bytes)
    {
        data = xr_alloc<u8>(head.bytes);
        if (::read(fd, data, head.bytes) != ssize_t(head.bytes) || crc32(data, u32(head.bytes)) != head.crc)
            xr_free(data);
    }
    ::close(fd);
    return data ? xr_new<CTempReader>(data, size_t(head.bytes), 0) : nullptr;
}

void toc_save(pcstr archive, size_t size, u32 time, const IReader& toc)
{
    string_path path, temp;
    toc_head head{};
    if (!toc_path(path, archive, head.path_hash))
        return;
    head.magic = TOC_MAGIC;
    head.bytes = toc.length();
    head.crc = crc32(toc.pointer(), u32(head.bytes));
    head.archive_size = size;
    head.archive_time = time;
    xr_sprintf(temp, "%s.tmp", path);
    const int fd = ::open(temp, O_WRONLY | O_CREAT | O_TRUNC, 0660);
    if (fd < 0)
        return;
    const bool ok = ::write(fd, &head, sizeof head) == ssize_t(sizeof head) &&
        ::write(fd, toc.pointer(), head.bytes) == ssize_t(head.bytes);
    ::close(fd);
    if (!ok || ::rename(temp, path) != 0)
        ::unlink(temp);
}
} // namespace
#endif

void CLocatorAPI::LoadArchive(archive& A, pcstr entrypoint)
{
    ZoneScoped;

    // Create base path
    string_path fs_entry_point;
    bool shouldDecrypt = false;
    fs_entry_point[0] = 0;
    if (A.header)
    {
        shared_str read_path = A.header->r_string("header", "entry_point");
        if (0 == xr_stricmp(read_path.c_str(), "gamedata"))
        {
            read_path = "$fs_root$";
            FS_Path* root = nullptr;
            if (get_path(read_path.c_str(), &root))
            {
                // R_ASSERT3 (root, "path not found ", read_path.c_str());
                xr_strcpy(fs_entry_point, sizeof fs_entry_point, root->m_Path);
            }
            xr_strcat(fs_entry_point, "gamedata" DELIMITER);
        }
        else
        {
            string256 alias_name;
            alias_name[0] = 0;
            R_ASSERT2(*read_path.c_str() == '$', read_path.c_str());

            int count = sscanf(read_path.c_str(), "%[^\\]s", alias_name);
            R_ASSERT2(count == 1, read_path.c_str());

            FS_Path* root = nullptr;
            if (get_path("$fs_root$", &root))
            {
                // R_ASSERT3 (root, "path not found ", alias_name);
                xr_strcpy(fs_entry_point, sizeof fs_entry_point, root->m_Path);
            }
            xr_strcat(fs_entry_point, sizeof fs_entry_point, read_path.c_str() + xr_strlen(alias_name) + 1);
        }
    }
    else
    {
        Msg("~ Found archive without ini header: %s", A.path.c_str());

        if (!strstr(A.path.c_str(), ".xdb"))
        {
            Msg("Assuming that [%s] is encrypted ShoC archive", A.path.c_str());
            shouldDecrypt = true;
        }
        FS_Path* root = nullptr;
        if (get_path("$fs_root$", &root))
        {
            // R_ASSERT3 (root, "path not found ", read_path.c_str());
            xr_strcpy(fs_entry_point, sizeof fs_entry_point, root->m_Path);
        }
        else
        {
            // Папка программы обходится раньше, чем известен $fs_root$. На Android это и есть папка игры, и архивы ТЧ лежат
            // прямо в ней: без корня файлы попадали в реестр как «gamedata\config\system.ltx», второй проход тот же архив уже
            // не читает, и ТЧ закрывалась на старте (спасала только копия архивов в общей папке STALKER). Корень -- папка архива.
            const xr_string archive_dir = EFS_Utils::ExtractFilePath(A.path.c_str());
            xr_strcpy(fs_entry_point, sizeof fs_entry_point, archive_dir.c_str());
        }
        xr_strcat(fs_entry_point, "gamedata" DELIMITER);
    }
    if (entrypoint)
        xr_strcpy(fs_entry_point, sizeof fs_entry_point, entrypoint);

    // Read FileSystem
    A.open();
#if defined(XR_PLATFORM_ANDROID)
    IReader* hdr = shouldDecrypt ? toc_load(A.path.c_str(), A.size, A.modif) : nullptr;
    const bool cached = hdr != nullptr;
    if (!hdr)
        hdr = open_chunk(A.hSrcFile, 1, A.path.c_str(), A.size, shouldDecrypt);
#else
    IReader* hdr = open_chunk(A.hSrcFile, 1, A.path.c_str(), A.size, shouldDecrypt);
#endif

#if defined(XR_PLATFORM_ANDROID)
    // В папке модов попадаются .db, которые не архивы игры (Thumbs.db -- кэш эскизов Windows в
    // распакованных модах): без оглавления файл пропускаем, а не роняем запуск.
    if (!hdr)
    {
        Msg("! Не архив игры (нет оглавления), пропущен: %s", A.path.c_str());
        return;
    }
    if (shouldDecrypt && !cached)
        toc_save(A.path.c_str(), A.size, A.modif, *hdr);
#endif
    R_ASSERT(hdr);

    while (!hdr->eof())
    {
        archive_file_header header{ *hdr };

#if defined(XR_PLATFORM_ANDROID)
        // Часть 3: только тексты, и под text\rus_ref\ -- см. android_mount_localization.
        string_path ref_name;
        if (A.android_part == 3)
        {
            constexpr size_t len = 17; // "configs\text\rus\"
            const pcstr n = header.name;
            if (xr_strlen(n) <= len || 0 != strncasecmp(n, "configs", 7) || 0 != strncasecmp(n + 8, "text", 4) ||
                0 != strncasecmp(n + 13, "rus", 3) || (n[16] != '\\' && n[16] != '/'))
                continue;
            strconcat(ref_name, "configs" DELIMITER "text" DELIMITER "rus_ref" DELIMITER, n + len);
            xr_strcpy(header.name, ref_name);
        }
        else if (A.android_part)
        {
            const bool sound = 0 == strncasecmp(header.name, "sounds\\", 7) || 0 == strncasecmp(header.name, "sounds/", 7);
            if ((A.android_part == 1 && sound) || (A.android_part == 2 && !sound))
                continue;
        }
#endif

        string_path full;
        strconcat(full, fs_entry_point, header.name);
        Register(full, A.vfs_idx, header.crc, header.ptr, header.size_real, header.size_compr, A.modif);
    }
    hdr->close();
} //-V773

void CLocatorAPI::archive::open()
{
    struct stat file_info;
#if defined(XR_PLATFORM_WINDOWS)
    // Open the file
    if (hSrcFile && hSrcMap)
        return;

    hSrcFile = CreateFile(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    R_ASSERT(hSrcFile != INVALID_HANDLE_VALUE);
    hSrcMap = CreateFileMapping(hSrcFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
    R_ASSERT(hSrcMap != INVALID_HANDLE_VALUE);
    stat(path.c_str(), &file_info);
    modif = file_info.st_mtime;
#elif defined(XR_PLATFORM_POSIX)
    // Open the file
    if (hSrcFile)
        return;

    pstr conv_path = xr_strdup(path.c_str());
    convert_path_separators(conv_path);
    hSrcFile = ::open(conv_path, O_RDONLY, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
    R_ASSERT(hSrcFile != -1);
    stat(conv_path, &file_info);
#   ifdef XR_PLATFORM_APPLE
    modif = file_info.st_mtimespec.tv_sec;
#   else
    modif = file_info.st_mtim.tv_sec;
#   endif
    xr_free(conv_path);
#else
#   error Select or add implementation for your platform
#endif
    size = file_info.st_size;
    R_ASSERT(size > 0);
}

void CLocatorAPI::archive::close()
{
#if defined(XR_PLATFORM_WINDOWS)
    CloseHandle(hSrcMap);
    hSrcMap = nullptr;
    CloseHandle(hSrcFile);
    hSrcFile = nullptr;
#elif defined(XR_PLATFORM_POSIX)
    ::close(hSrcFile);
#   if defined(XR_PLATFORM_ANDROID)
    // «Закрыт» -- 0, как у нового архива: open() и IGame_Persistent::Level_ID
    // считают открытым любой ненулевой. С -1 архив карты (auto_load = false)
    // не подгружался никогда, и сетевые карты не находились.
    hSrcFile = 0;
#   else
    hSrcFile = -1;
#   endif
#else
#   error Select or add implementation for your platform
#endif
}

void CLocatorAPI::ProcessArchive(pcstr _path)
{
    ZoneScoped;

    // find existing archive
    shared_str path = _path;

    for (const auto& it : m_archives)
#if defined(XR_PLATFORM_ANDROID)
        // Русский архив бывает подключён дважды: озвучкой и текстами для сверки.
        if (it.path == path && it.android_part == m_android_next_archive_part)
#else
        if (it.path == path)
#endif
            return;

    m_archives.push_back(archive());
    archive& A = m_archives.back();
    A.vfs_idx = m_archives.size() - 1;
    A.path = path;
#if defined(XR_PLATFORM_ANDROID)
    A.android_part = m_android_next_archive_part;
#endif

    A.open();

    // Read header
    bool bProcessArchiveLoading = true;
    IReader* hdr = open_chunk(A.hSrcFile, CFS_HeaderChunkID, A.path.c_str(), A.size);

    if (hdr)
    {
        A.header = xr_new<CInifile>(hdr, "archive_header");
        hdr->close();
        bProcessArchiveLoading = A.header->r_bool("header", "auto_load");
    }
    if (bProcessArchiveLoading || strstr(Core.Params, "-auto_load_arch"))
        LoadArchive(A);
    else
        A.close();
}

void CLocatorAPI::unload_archive(CLocatorAPI::archive& A)
{
    files_it I = m_files.begin();
    for (; I != m_files.end(); ++I)
    {
        const file& entry = *I;
        if (entry.vfs == A.vfs_idx)
        {
#ifndef MASTER_GOLD
            Msg("unregistering file [%s]", I->name);
#endif // #ifndef MASTER_GOLD
            auto str = pstr(I->name);
            m_files.erase(I);
            xr_free(str);
            break;
        }
    }
    A.close();
}

bool ignore_name(const char* _name)
{
    if (!strcmp(_name, "Thumbs.db"))
        return true; // ignore windows hidden Thumbs.db
    if (!strcmp(_name, ".svn"))
        return true; // ignore ".svn" folders
    if (!strcmp(_name, ".vs"))
        return true; // ignore ".vs" folders
    const size_t len = strlen(_name);
#define ENDS_WITH(n) (len > sizeof(n) && !strcmp(_name + len - (sizeof(n) - 1), n))
    if (ENDS_WITH("Thumbs.db"))
        return true;
    if (ENDS_WITH(".VC.db"))
        return true;
    if (ENDS_WITH(".VC.opendb"))
        return true;
    if (ENDS_WITH(".sln"))
        return true;
    if (ENDS_WITH(".pdb"))
        return true;
    if (ENDS_WITH(".ipdb"))
        return true;
    if (ENDS_WITH(".iobj"))
        return true;
#undef ENDS_WITH
    return false;
}

#if defined(XR_PLATFORM_ANDROID)
// Корень $game_data$ (с разделителями '\\', как в реестре). На POSIX xr_fs_strlwr -- пустая заглушка, и файлы реального
// каталога files/gamedata с заглавными буквами в имени («Configs\\Game_Levels.ltx») регистрировались как на диске, а
// FS_Path::_update ищет путь в нижнем регистре -- файл не находился (ЗП, моды, 3.11). Теперь часть пути после корня
// регистрируется в нижнем регистре (только ASCII), а настоящий путь кладётся в m_mod_redirect, откуда его берёт
// file_from_cache. Каталоги обходятся по настоящему имени. Остальные корни (сохранения и т.п.) не трогаем.
static char g_android_lower_root[512];
static size_t g_android_lower_root_len = 0;

// Общая папка игрока ($app_data_root$, /sdcard/STALKER/<игра>) стоит в fsgame.ltx раньше архивов игры. Архивы из неё
// подключает только android_mount_mods -- последними и при включённых модах: подключённые здесь, они работали и при
// выключенных модах, а архивы игры перекрывали их (мод архивом .db не действовал).
static std::string g_android_player_root;

static bool android_in_player_root(const char* name)
{
    if (g_android_player_root.empty())
        return false;
    for (const char c : g_android_player_root) // разделители бывают и «/», и «\»
    {
        const char n = *name++;
        if (n != c && !((n == '/' || n == '\\') && (c == '/' || c == '\\')))
            return false;
    }
    return true;
}

// Нижний регистр -- только для config*/scripts (там моды кладут свои .ltx/.script с произвольным регистром). Шейдеры,
// текстуры и остальное остаются как на диске: шейдерная библиотека R1 просит gl_r1\_G.s с заглавной буквой, и с
// нижним регистром все шейдеры R1 пустые (белый экран, патчи 1z56-1z57).
static bool android_lower_allowed(const char* rel)
{
    const auto starts = [&](const char* word, size_t n)
    {
        for (size_t i = 0; i < n; ++i)
        {
            char c = rel[i];
            if (c >= 'A' && c <= 'Z')
                c = char(c + ('a' - 'A'));
            if (c != word[i])
                return false;
        }
        return true;
    };
    return starts("config", 6) || starts("scripts", 7);
}
#endif

void CLocatorAPI::ProcessOne(pcstr path, const _finddata_t& entry)
{
    ZoneScoped;

    string_path N;
#if defined(XR_PLATFORM_WINDOWS)
    xr_strcpy(N, sizeof N, path);
    xr_strcat(N, entry.name);
#elif defined(XR_PLATFORM_POSIX)
    xr_strcpy(N, sizeof N, entry.name);
#else
#   error Specify code path for your platform
#endif
    xr_fs_strlwr(N);

#if defined(XR_PLATFORM_ANDROID)
    string_path real_N;
    real_N[0] = '\0';
    if (g_android_lower_root_len && 0 == strncmp(N, g_android_lower_root, g_android_lower_root_len) &&
        android_lower_allowed(N + g_android_lower_root_len))
    {
        bool changed = false;
        for (const char* c = N + g_android_lower_root_len; *c; ++c)
            if (*c >= 'A' && *c <= 'Z')
            {
                changed = true;
                break;
            }
        if (changed)
        {
            xr_strcpy(real_N, N); // настоящее имя; N ниже -- в нижнем регистре
            for (char* c = N + g_android_lower_root_len; *c; ++c)
                if (*c >= 'A' && *c <= 'Z')
                    *c = char(*c + ('a' - 'A'));
        }
    }
    const bool lowered = real_N[0] != '\0';
    pcstr const real_name = lowered ? real_N : N;
    bool ignore = ignore_name(real_name);
#else
    bool ignore = ignore_name(N);
#endif

    if (ignore)
        return;

    if (entry.attrib & _A_HIDDEN)
        return;

    if (entry.attrib & _A_SUBDIR)
    {
        if (bNoRecurse)
            return;
        if (0 == xr_strcmp(entry.name, "."))
            return;
        if (0 == xr_strcmp(entry.name, ".."))
            return;
        if (path[xr_strlen(path) - 1] != _DELIMITER || path[xr_strlen(path) - 1] != '/')
            xr_strcat(N, DELIMITER);
#if defined(XR_PLATFORM_ANDROID)
        if (lowered)
            xr_strcat(real_N, DELIMITER);
#endif
        Register(N, VFS_STANDARD_FILE, 0, 0, entry.size, entry.size, (u32)entry.time_write);
#if defined(XR_PLATFORM_ANDROID)
        Recurse(lowered ? real_N : N); // по диску -- под настоящим именем
#else
        Recurse(N);
#endif
    }
    else
    {
#if defined(XR_PLATFORM_ANDROID)
        // Архивы -- по настоящему имени (на диске регистр имеет значение).
        if (strext(real_name) && (0 == strncmp(strext(real_name), ".db", 3) || 0 == strncmp(strext(real_name), ".xdb", 4)))
        {
            if (!android_in_player_root(real_name))
                ProcessArchive(real_name);
        }
        else
        {
            const file* f = Register(N, VFS_STANDARD_FILE, 0, 0, entry.size, entry.size, (u32)entry.time_write);
            if (lowered && f)
            {
                string_path native;
                xr_strcpy(native, real_N);
                convert_path_separators(native);
                m_mod_redirect[f->name] = native;
            }
        }
#else
        if (strext(N) && (0 == strncmp(strext(N), ".db", 3) || 0 == strncmp(strext(N), ".xdb", 4)))
            ProcessArchive(N);
        else
            Register(N, VFS_STANDARD_FILE, 0, 0, entry.size, entry.size, (u32)entry.time_write);
#endif
    }
}

// we need to check for file existance
// because Unicode file names can
// be interpolated by FindNextFile()

bool ignore_path(pcstr _path)
{
#if defined(XR_PLATFORM_WINDOWS)
    HANDLE h = CreateFile(_path, 0, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_READONLY | FILE_FLAG_NO_BUFFERING, nullptr);

    if (h != INVALID_HANDLE_VALUE)
    {
        CloseHandle(h);
        return false;
    }
    else
        return true;
#elif defined(XR_PLATFORM_POSIX)
    pstr conv_path = xr_strdup(_path);
    convert_path_separators(conv_path);
    int h = ::open(conv_path, O_RDONLY | O_CLOEXEC);
    xr_free(conv_path);
    if (h != -1)
    {
        ::close(h);
        return false;
    }
    else
        return true;
#else
#   error Select or add implementation for your platform
#endif
}

bool CLocatorAPI::Recurse(pcstr path)
{
    ZoneScoped;

    string_path scanPath = { 0 };
    xr_strcpy(scanPath, sizeof scanPath, path);
    xr_strcat(scanPath, ".xrignore");
    struct stat buffer;
    if (!stat(scanPath, &buffer))
        return true;
    xr_strcpy(scanPath, sizeof scanPath, path);
    xr_strcat(scanPath, "*");
    _finddata_t findData;
    convert_path_separators(scanPath);
#ifdef XR_PLATFORM_WINDOWS
    intptr_t handle = _findfirst(scanPath, &findData);
    if (handle == -1)
        return false;
#elif defined(XR_PLATFORM_POSIX) && defined(XR_PLATFORM_ANDROID)
    // Имена в windows-1251 (сохранения с русскими названиями) bionic-овский
    // glob() отбрасывает как неверный UTF-8 -- такие сохранения пропадали из
    // списков после каждого пересканирования каталога. readdir() отдаёт
    // байты как есть.
    xr_vector<xr_string> androidNames;
    {
        string_path dirPath;
        xr_strcpy(dirPath, sizeof dirPath, path);
        convert_path_separators(dirPath);
        if (DIR* dir = opendir(dirPath[0] ? dirPath : "."))
        {
            while (const dirent* de = readdir(dir))
            {
                // Как _findfirst на ПК: «.» и «..» -- мимо, а файлы с точкой в начале -- в списке (у Gunslinger
                // конфиги патронов «.45.ltx», 24.10: их не было -- вылет «Can't find include file»).
                if (de->d_name[0] == '.' && (!de->d_name[1] || (de->d_name[1] == '.' && !de->d_name[2])))
                    continue;
                androidNames.emplace_back(xr_string(dirPath) + de->d_name);
            }
            closedir(dir);
        }
    }
    if (androidNames.empty())
        return false;
    intptr_t handle = intptr_t(androidNames.size()) - 1;
#elif defined(XR_PLATFORM_POSIX)
    glob_t globbuf;

    globbuf.gl_offs = 256;
    int result = glob(scanPath, GLOB_NOSORT, NULL, &globbuf);

    if(0 != result)
        return false;

    intptr_t handle = globbuf.gl_pathc - 1;
#else
#   error Select or add implementation for your platform
#endif

    rec_files.reserve(256);
    size_t oldSize = rec_files.size();
    intptr_t done = handle;
    while (done != -1)
    {
#if defined(XR_PLATFORM_WINDOWS)
        // do nothing
#elif defined(XR_PLATFORM_POSIX)
#   if defined(XR_PLATFORM_ANDROID)
        xr_strcpy(findData.name, androidNames[handle - done].c_str());
#   else
        xr_strcpy(findData.name, globbuf.gl_pathv[handle - done]);
#   endif
        struct stat fi;
        memset(&fi, 0, sizeof fi);
        if (0 != stat(findData.name, &fi))
        {
#   if defined(XR_PLATFORM_ANDROID)
            // Без этого запись молча считалась «пропустить» и каталог пропадал целиком
            // (на части устройств stat по файлам чужого uid отдаёт EACCES).
            static int reported = 0;
            if (reported++ < 20)
                Msg("! FS: stat('%s') -> errno %d", findData.name, errno);
#   endif
        }
        findData.size = fi.st_size;
#   ifdef XR_PLATFORM_APPLE
        findData.time_access = fi.st_atimespec.tv_sec;
        findData.time_create = fi.st_ctimespec.tv_sec;
        findData.time_write = fi.st_mtimespec.tv_sec;
#   else
        findData.time_access = fi.st_atim.tv_sec;
        findData.time_create = fi.st_ctim.tv_sec;
        findData.time_write = fi.st_mtim.tv_sec;
#   endif
        switch (fi.st_mode & S_IFMT)
        {
        case S_IFDIR: findData.attrib = _A_SUBDIR; break;
        case S_IFREG: findData.attrib = 0;         break; // File
        default:      findData.attrib = _A_HIDDEN; break; // Skip
        }
        restore_path_separators(findData.name);
#else
#   error Select or add implementation for your platform
#endif
        string1024 fullPath;
        bool ignore = false;
        if (m_Flags.test(flNeedCheck))
        {
#ifdef XR_PLATFORM_WINDOWS
            xr_strcpy(fullPath, sizeof fullPath, path);
            xr_strcat(fullPath, findData.name);
            ignore = ignore_name(findData.name) || ignore_path(fullPath);
#elif defined(XR_PLATFORM_POSIX)
            xr_strcpy(fullPath, sizeof fullPath, findData.name); // glob return full path to file
            ignore = ignore_name(findData.name);
#else
#   error Select or add implementation for your platform
#endif
        }
        else
        {
            ignore = ignore_name(findData.name);
        }
        if (!ignore)
            rec_files.push_back(findData);
#ifdef XR_PLATFORM_WINDOWS
        done = _findnext(handle, &findData);
#elif defined(XR_PLATFORM_POSIX)
        done--;
#else
#   error Select or add implementation for your platform
#endif
    }
#ifdef XR_PLATFORM_WINDOWS
    _findclose(handle);
#elif defined(XR_PLATFORM_POSIX)
#   if !defined(XR_PLATFORM_ANDROID)
    globfree(&globbuf);
#   endif
#else
#   error Select or add implementation for your platform
#endif
    size_t newSize = rec_files.size();
    if (newSize > oldSize)
    {
        std::sort(rec_files.begin() + oldSize, rec_files.end(), [](const _finddata_t& x, const _finddata_t& y)
        {
            return xr_strcmp(x.name, y.name) < 0;
        });
        for (size_t i = oldSize; i < newSize; i++) // Don't replace this with range-based for!
            ProcessOne(path, rec_files[i]); // only index-based for can work correctly here
        rec_files.erase(rec_files.begin() + oldSize, rec_files.end());
    }
    // insert self
    if (path[0] != '\0')
    {
#if defined(XR_PLATFORM_ANDROID)
        // Сам каталог -- тоже в нижнем регистре, если он внутри $game_data$ (см. ProcessOne).
        string_path self_lowered;
        xr_strcpy(self_lowered, path);
        if (g_android_lower_root_len && 0 == strncmp(self_lowered, g_android_lower_root, g_android_lower_root_len) &&
            android_lower_allowed(self_lowered + g_android_lower_root_len))
            for (char* c = self_lowered + g_android_lower_root_len; *c; ++c)
                if (*c >= 'A' && *c <= 'Z')
                    *c = char(*c + ('a' - 'A'));
        Register(self_lowered, VFS_STANDARD_FILE, 0, 0, 0, 0, 0);
#else
        Register(path, VFS_STANDARD_FILE, 0, 0, 0, 0, 0);
#endif
    }

    return true;
}

bool file_handle_internal(pcstr file_name, size_t& size, int& file_handle);
void* FileDownload(pcstr file_name, const int& file_handle, size_t& file_size);

void CLocatorAPI::setup_fs_path(pcstr fs_name, string_path& fs_path)
{
    xr_strcpy(fs_path, fs_name ? fs_name : "");
    pstr slash = strrchr(fs_path, _DELIMITER);
    if (!slash)
        slash = strrchr(fs_path, '/');
    if (!slash)
    {
        xr_strcpy(fs_path, "");
        return;
    }

    *(slash + 1) = 0;
}

void CLocatorAPI::setup_fs_path(pcstr fs_name)
{
    string_path fs_path;
    setup_fs_path(fs_name, fs_path);

    string_path full_current_directory;

#if defined(XR_PLATFORM_WINDOWS)
    _fullpath(full_current_directory, fs_path, sizeof full_current_directory);
#elif defined(XR_PLATFORM_ANDROID)
    // Android takes a deliberately short path here. The generic POSIX branch
    // below falls back to the current working directory and then to
    // SDL_GetPrefPath(), creating symlinks into the system install prefix --
    // none of which exists on Android, and SDL_GetPrefPath() itself crashes
    // without an attached JVM. The resource root is supplied from outside and
    // already resolved into Core.ApplicationPath (see xrCore.cpp).
    if (SDL_strlen(fs_path) != 0)
    {
        char* resolved = realpath(fs_path, nullptr);
        CHECK_OR_EXIT(resolved && resolved[0],
            make_string("Cannot get realpath for \"%s\": %s", fs_path, strerror(errno)));
        SDL_strlcpy(full_current_directory, resolved, sizeof full_current_directory);
        free(resolved);
    }
    else
    {
        SDL_strlcpy(full_current_directory, Core.ApplicationPath, sizeof full_current_directory);
    }

    // setup_fs_ltx() below opens the descriptor by its bare name, so the
    // process working directory has to follow the resource root. The desktop
    // POSIX branch achieves this with its own chdir() into the pref path.
    if (::chdir(full_current_directory) != 0)
        Msg("! Cannot chdir to \"%s\": %s", full_current_directory, strerror(errno));
#elif defined(XR_PLATFORM_POSIX)
    if (SDL_strlen(fs_path) != 0)
    {
        char *tmp_path = realpath(fs_path, NULL);
        CHECK_OR_EXIT(tmp_path && tmp_path[0],
            make_string("Cannot get realpath for \"%s\": %s", fs_path, strerror(errno)));
        SDL_strlcpy(full_current_directory, tmp_path, sizeof full_current_directory);
        free(tmp_path);
    }
    else
    {
        // If the fs ltx exists in the current working directory use it, if not use the perf path
        if (access(FSLTX, F_OK) == 0)
            getcwd(full_current_directory, sizeof full_current_directory);
        else
        {
            char* pref_path;
            if (strstr(Core.Params, "-shoc") || strstr(Core.Params, "-soc"))
                pref_path = SDL_GetPrefPath("GSC Game World", "S.T.A.L.K.E.R. - Shadow of Chernobyl");
            else if (strstr(Core.Params, "-cs"))
                pref_path = SDL_GetPrefPath("GSC Game World", "S.T.A.L.K.E.R. - Clear Sky");
            else
                pref_path = SDL_GetPrefPath("GSC Game World", "S.T.A.L.K.E.R. - Call of Pripyat");

            /* A final decision must be made regarding the changed resources. Since only OpenGL shaders remain mandatory for Linux for the entire trilogy,
             * I propose adding shaders from <CMAKE_INSTALL_FULL_DATAROOTDIR>/openxray/gamedata/shaders so that we remove unnecessary questions from users who want to start
             * the game using resources not from the proposed ~/.local/share/GSC Game World/Game in this case, this section of code can be safely removed */
            chdir(pref_path);
            static constexpr pcstr install_dir = CMAKE_INSTALL_FULL_DATAROOTDIR;
            string_path tmp, tmp_link;
            xr_sprintf(tmp, "%sfsgame.ltx", pref_path);
            struct stat statbuf;
            ZeroMemory(&statbuf, sizeof(statbuf));
            /* First check if following symlinks returns success.
             * If it doesn't, additionally check if not following symlinks is successful (catches symlink itself being broken),
             * -> delete the symlink if it is broken.
             * Then, make a new symlink to our resources.
             * TODO This doesn't account for other stat errors (EACCES, ENAMETOOLONG, ENOENT caused by missing path component) */
            int res = stat(tmp, &statbuf);
            if (res != 0)
            {
                ZeroMemory(&statbuf, sizeof(statbuf));
                res = lstat(tmp, &statbuf);
                if (res == 0)
                    xr_unlink(tmp);
                xr_sprintf(tmp_link, "%s/openxray/fsgame.ltx", install_dir);
                symlink(tmp_link, tmp);
            }
            xr_sprintf(tmp, "%sgamedata/shaders/gl", pref_path);
            ZeroMemory(&statbuf, sizeof(statbuf));
            res = stat(tmp, &statbuf);
            if (res != 0)
            {
                ZeroMemory(&statbuf, sizeof(statbuf));
                res = lstat(tmp, &statbuf);
                if (res == 0)
                    xr_unlink(tmp);
                else
                {
                    mkdir("gamedata", S_IRWXU | S_IRWXG | S_IROTH | S_IXOTH);
                    mkdir("gamedata/shaders", S_IRWXU | S_IRWXG | S_IROTH | S_IXOTH);
                }
                xr_sprintf(tmp_link, "%s/openxray/gamedata/shaders/gl", install_dir);
                symlink(tmp_link, tmp);
            }

            SDL_strlcpy(full_current_directory, pref_path, sizeof full_current_directory);
            SDL_free(pref_path);
        }
    }
#else
#   error Select or add implementation for your platform
#endif

    FS_Path* path = xr_new<FS_Path>(full_current_directory, "", "", "", 0);
    m_paths.emplace(xr_strdup("$fs_root$"), path);

    Msg("$fs_root$ = %s", full_current_directory);
}

IReader* CLocatorAPI::setup_fs_ltx(pcstr fs_name)
{
    setup_fs_path(fs_name);

    // if (m_Flags.is(flTargetFolderOnly)) {
    // append_path ("$fs_root$", "", 0, FALSE);
    // return (0);
    // }

    pcstr fs_file_name = FSLTX;
    if (fs_name && *fs_name)
        fs_file_name = fs_name;

    Log("using fs-ltx", fs_file_name);

    int file_handle;
    size_t file_size;
    CHECK_OR_EXIT(file_handle_internal(fs_file_name, file_size, file_handle),
        make_string("Cannot open file \"%s\".\nCheck your working folder.", fs_file_name));

    void* buffer = FileDownload(fs_file_name, file_handle, file_size);
    IReader* result = xr_new<CTempReader>(buffer, file_size, 0);

#ifdef DEBUG
    if (result && m_Flags.is(flBuildCopy | flReady))
        copy_file_to_build(result, fs_file_name);
#endif // DEBUG

    if (m_Flags.test(flDumpFileActivity))
        _register_open_file(result, fs_file_name);

    return result;
}

#if defined(XR_PLATFORM_ANDROID)
XRCORE_API string64 g_android_languages = "";
XRCORE_API string32 g_android_text_lang = "rus";
XRCORE_API string32 g_android_voice_lang = "rus";

static xr_string android_language_file()
{
    FS_Path* root = FS.get_path("$fs_root$");
    string_path path;
    xr_strcpy(path, root ? root->m_Path : "");
    convert_path_separators(path);
    xr_strcat(path, "language.ltx");
    return path;
}

void android_save_language()
{
    if (FILE* f = fopen(android_language_file().c_str(), "wb"))
    {
        fprintf(f, "text = %s\nvoice = %s\n", g_android_text_lang, g_android_voice_lang);
        fclose(f);
    }
}

// Языки: в localization/ по папке на язык (rus, eng, ukr, fra...), в ней архив
// с текстом и озвучкой. Текст и озвучку игрок выбирает раздельно, поэтому
// архивы подключаются частями: язык озвучки -- только звуки, язык текста --
// всё остальное (шрифты, localization.ltx, картинки с надписями), последним,
// чтобы на совпадающих файлах брал верх он. Старая раскладка (архив прямо в
// localization/) подключается как раньше -- обычным проходом по папке.
// Русский -- на месте обычного архива локализации, патч 1.5.10 его перекрывает.
// Остальные -- после патчей (android_mount_localization_late): патч русский,
// с кириллическими шрифтами и текстами, и поверх французского «é» рисовалась
// бы как «й».
// Язык по настройкам телефона (2.12): берётся один раз, пока игрок сам ничего не выбирал. Пустая строка -- подходящего
// архива нет.
static xr_string android_system_language(const xr_vector<xr_string>& langs)
{
    char locale[128] = "";
#if defined(__ANDROID__)
    if (__system_property_get("persist.sys.locale", locale) <= 0)
        __system_property_get("ro.product.locale", locale);
#endif
    if (!locale[0])
        return "";
    const xr_string code(locale, strcspn(locale, "-_"));
    static constexpr struct { pcstr sys; pcstr game; } known_locales[] = {
        { "ru", "rus" }, { "be", "rus" }, { "kk", "rus" }, { "ky", "rus" }, { "tg", "rus" }, { "uz", "rus" },
        { "uk", "ukr" }, { "en", "eng" }, { "de", "ger" }, { "fr", "fra" }, { "it", "ita" }, { "es", "spa" },
        { "pl", "pol" }, { "cs", "cze" } };
    pcstr want = "eng";
    for (const auto& m : known_locales)
        if (code == m.sys)
            want = m.game;
    const auto has = [&](pcstr lang) { return std::find(langs.begin(), langs.end(), xr_string(lang)) != langs.end(); };
    if (has(want))
        return want;
    // Украинского нет -- русский; для прочих отсутствующих -- английский, если он есть.
    if (0 == xr_strcmp(want, "ukr") && has("rus"))
        return "rus";
    if (0 != xr_strcmp(want, "rus") && has("eng"))
        return "eng";
    return "";
}

void CLocatorAPI::android_mount_localization(pcstr localization_path)
{
    string_path base;
    xr_strcpy(base, localization_path);
    convert_path_separators(base);
    const size_t len = xr_strlen(base);
    if (len && base[len - 1] != '/')
        xr_strcat(base, "/");

    xr_vector<xr_string> langs;
    if (DIR* dir = opendir(base))
    {
        while (dirent* e = readdir(dir))
        {
            if (e->d_name[0] == '.')
                continue;
            const xr_string sub = xr_string(base) + e->d_name + "/";
            struct stat st;
            if (stat(sub.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
                continue;
            bool has_db = false;
            if (DIR* d2 = opendir(sub.c_str()))
            {
                while (dirent* f = readdir(d2))
                    if (strstr(f->d_name, ".db"))
                        has_db = true;
                closedir(d2);
            }
            if (has_db)
            {
                xr_string code = e->d_name;
                for (char& c : code)
                    c = char(tolower(c));
                // «mov» -- папка роликов из ПК-установки, а не язык (2.12).
                if (code != "mov")
                    langs.push_back(code);
            }
        }
        closedir(dir);
    }
    // Языки, у которых есть только тексты (папка configs/text/<код> с файлами игры, кроме
    // openxray.xml), без архива озвучки: раньше они жили в отдельном списке «Язык» --
    // теперь в «Языке текста» и «Языке озвучки». Озвучка такого языка остаётся прежней.
    {
        xr_string text_dir = base;
        if (const size_t cut = text_dir.rfind("localization/"); cut != xr_string::npos)
            text_dir.erase(cut);
        text_dir += "gamedata/configs/text/";
        if (DIR* dir = opendir(text_dir.c_str()))
        {
            while (dirent* e = readdir(dir))
            {
                if (e->d_name[0] == '.')
                    continue;
                xr_string code = e->d_name;
                for (char& c : code)
                    c = char(tolower(c));
                if (code.size() != 3 || std::find(langs.begin(), langs.end(), code) != langs.end())
                    continue;
                bool own = false;
                if (DIR* d2 = opendir((text_dir + e->d_name + "/").c_str()))
                {
                    while (dirent* f = readdir(d2))
                        if (f->d_name[0] != '.' && 0 != strcasecmp(f->d_name, "openxray.xml") &&
                            0 != strcasecmp(f->d_name, "ui_st_touch.xml"))
                            own = true;
                    closedir(d2);
                }
                if (own)
                    langs.push_back(code);
            }
            closedir(dir);
        }
    }
    std::sort(langs.begin(), langs.end());
    g_android_languages[0] = 0;
    for (const xr_string& l : langs)
    {
        if (g_android_languages[0])
            xr_strcat(g_android_languages, " ");
        xr_strcat(g_android_languages, l.c_str());
    }
    if (langs.empty())
        return;

    bool chosen = false;
    if (FILE* f = fopen(android_language_file().c_str(), "rb"))
    {
        chosen = true;
        char line[128], key[32], value[32];
        while (fgets(line, sizeof line, f))
        {
            if (sscanf(line, " %31[a-z] = %31s", key, value) != 2)
                continue;
            if (!xr_strcmp(key, "text"))
                xr_strcpy(g_android_text_lang, value);
            else if (!xr_strcmp(key, "voice"))
                xr_strcpy(g_android_voice_lang, value);
        }
        fclose(f);
    }
    // Первый запуск (нет ни выбора языка, ни настроек игры) -- язык по настройкам телефона. Уже игравшим и
    // выбравшим ничего не меняем.
    if (!chosen && path_exist("$app_data_root$"))
    {
        string_path settings;
        xr_strcpy(settings, get_path("$app_data_root$")->m_Path);
        convert_path_separators(settings);
        xr_strcat(settings, "user.ltx");
        if (access(settings, F_OK) != 0)
        {
            const xr_string pick = android_system_language(langs);
            if (!pick.empty())
            {
                xr_strcpy(g_android_text_lang, pick.c_str());
                xr_strcpy(g_android_voice_lang, pick.c_str());
                android_save_language();
                chosen = true;
                Msg("* Язык по настройкам телефона: %s", pick.c_str());
            }
        }
    }
    const auto known = [&](pstr lang, u32 size) {
        if (std::find(langs.begin(), langs.end(), xr_string(lang)) == langs.end())
            xr_strcpy(lang, size, std::find(langs.begin(), langs.end(), "rus") != langs.end() ? "rus" : langs[0].c_str());
    };
    known(g_android_text_lang, sizeof(g_android_text_lang));
    known(g_android_voice_lang, sizeof(g_android_voice_lang));

    // Папки в localization/ названы кодами, а на диске могут быть и Ru, Eng...
    // (как на ПК) -- ищем без учёта регистра.
    m_android_loc_base = base;
    m_android_loc_late = false;
    // Тексты русского архива -- ещё и под text\rus_ref\, в стороне от всего:
    // в сохранении имена персонажей записаны уже переведёнными, и по русскому
    // тексту видно, какая строка имелась в виду (CStringTable::translate_ref,
    // xrServer_Objects_ALife_Monsters.cpp).
    if (0 != xr_strcmp(g_android_text_lang, "rus"))
        android_mount_language("rus", 3, false);
    if (0 == xr_strcmp(g_android_text_lang, g_android_voice_lang))
        android_mount_language(g_android_text_lang, 0, false);
    else
    {
        android_mount_language(g_android_voice_lang, 2, false);
        android_mount_language(g_android_text_lang, 1, false);
    }
    Msg("* Языки: есть [%s], текст -- %s, озвучка -- %s", g_android_languages, g_android_text_lang,
        g_android_voice_lang);
}

void CLocatorAPI::android_mount_localization_late()
{
    if (m_android_loc_late || m_android_loc_base.empty())
        return;
    m_android_loc_late = true;
    if (0 == xr_strcmp(g_android_text_lang, g_android_voice_lang))
        android_mount_language(g_android_text_lang, 0, true);
    else
    {
        android_mount_language(g_android_voice_lang, 2, true);
        android_mount_language(g_android_text_lang, 1, true);
    }
}

// late == false -- только русский (на месте архива локализации),
// late == true -- только остальные (после патчей).
void CLocatorAPI::android_mount_language(pcstr code, u8 part, bool late)
{
    if (part != 3 && (0 == xr_strcmp(code, "rus")) == late)
        return;
    const char* base = m_android_loc_base.c_str();
    if (DIR* dir = opendir(base))
    {
        while (dirent* e = readdir(dir))
        {
            if (0 != strcasecmp(e->d_name, code))
                continue;
            const xr_string sub = xr_string(base) + e->d_name + "/";
            if (DIR* d2 = opendir(sub.c_str()))
            {
                while (dirent* f = readdir(d2))
                {
                    if (!strstr(f->d_name, ".db"))
                        continue;
                    m_android_next_archive_part = part;
                    ProcessArchive((sub + f->d_name).c_str());
                    m_android_next_archive_part = 0;
                }
                closedir(d2);
            }
        }
        closedir(dir);
    }
}

// Where mods and player data live: the game's folder in shared storage
// ("STALKER/Clear Sky", "STALKER/Call of Pripyat"), like the game folder on a PC.
// BaseGameActivity passes the path in XR_USER_ROOT, so the same code serves all
// three games. mods_path.txt next to fsgame.ltx can point somewhere else.
static xr_string android_mods_root(pcstr fs_root)
{
    xr_string root = "/storage/emulated/0/STALKER/";
    if (pcstr env = getenv("XR_USER_ROOT"); env && env[0])
    {
        root = env;
        if (root.back() != '/')
            root += '/';
    }
    else
        Msg("! Android: XR_USER_ROOT is not set, player folder is %s", root.c_str());
    string_path cfg;
    xr_strcpy(cfg, fs_root);
    convert_path_separators(cfg);
    xr_strcat(cfg, "mods_path.txt");
    if (FILE* f = fopen(cfg, "rb"))
    {
        char line[512];
        if (fgets(line, sizeof line, f))
        {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0])
            {
                root = line;
                if (root.back() != '/')
                    root += '/';
            }
        }
        fclose(f);
    }
    return root;
}

// ---------------------------------------------------------------------------
// Данные игрока: сохранения, user.ltx, раскладка кнопок.
//
// Рабочее место -- папка игры в «STALKER/<игра>» (общая память, игрок видит и правит),
// если доступ к общей памяти есть; иначе прежняя _appdata_
// в папке приложения. Если общая папка игры доступна, вторая копия
// держится синхронной (решение пользователя 3.10):
//  * при запуске -- двусторонне: новее побеждает, удалённое в одной папке
//    удаляется и в другой (что удалено -- видно по списку sync_manifest.txt:
//    файл в списке, но в одной папке его нет -- значит, его там удалили);
//  * в игре -- рабочая папка -> вторая (после каждого сохранения и при выходе).
// Копируем, а не переносим. shaders_cache не трогаем.
namespace
{
std::string g_ad_old, g_ad_new, g_ad_work; // с косой в конце
bool g_ad_active = false;
std::atomic<bool> g_ad_busy{ false };
std::mutex g_ad_mtx;
std::thread g_ad_thread;

struct AdEnt
{
    time_t mtime;
};
typedef std::map<std::string, AdEnt> AdMap;

bool ad_mkdirs(const std::string& p)
{
    for (size_t i = 1; i < p.size(); ++i)
        if (p[i] == '/')
            mkdir(p.substr(0, i).c_str(), 0775);
    return mkdir(p.c_str(), 0775) == 0 || errno == EEXIST;
}

bool ad_writable(const std::string& dir)
{
    if (!ad_mkdirs(dir))
        return false;
    const std::string probe = dir + ".write_probe";
    int fd = open(probe.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (fd < 0)
        return false;
    close(fd);
    unlink(probe.c_str());
    return true;
}

bool ad_synced_name(const char* rel)
{
    return !strncmp(rel, "savedgames/", 11) || !strncmp(rel, "screenshots/", 12) || !strcmp(rel, "user.ltx") || !strcmp(rel, "touch_layout.ltx");
}

// false -- папку просмотреть не удалось (общая память отвалилась, права отозваны): список неполный,
// и по нему нельзя судить, что файл «удалён».
bool ad_scan(const std::string& root, AdMap& out)
{
    bool complete = true;
    auto add_dir = [&](const std::string& sub) {
        DIR* d = opendir((root + sub).c_str());
        if (!d)
        {
            complete = false;
            return;
        }
        while (dirent* e = readdir(d))
        {
            if (e->d_name[0] == '.')
                continue;
            const size_t len = strlen(e->d_name);
            if (len > 5 && !strcmp(e->d_name + len - 5, ".tmp~"))
                continue;
            const std::string rel = sub + e->d_name;
            struct stat st;
            if (stat((root + rel).c_str(), &st) != 0 || !S_ISREG(st.st_mode))
                continue;
            if (ad_synced_name(rel.c_str()))
                out[rel] = { st.st_mtime };
        }
        closedir(d);
    };
    add_dir("savedgames/");
    add_dir("screenshots/");
    add_dir("");
    return complete;
}

// Удалённое синхронизацией не пропадает сразу: файл уходит в .trash рядом (две недели).
void ad_trash(const std::string& root, const std::string& rel)
{
    const std::string dir = root + ".trash/";
    ad_mkdirs(dir);
    std::string flat = rel;
    for (char& c : flat)
        if (c == '/')
            c = '_';
    if (rename((root + rel).c_str(), (dir + flat).c_str()) != 0)
        unlink((root + rel).c_str());
}

void ad_trash_purge(const std::string& root)
{
    const std::string dir = root + ".trash/";
    DIR* d = opendir(dir.c_str());
    if (!d)
        return;
    const time_t limit = time(nullptr) - 14 * 24 * 3600;
    while (dirent* e = readdir(d))
    {
        if (e->d_name[0] == '.')
            continue;
        struct stat st;
        const std::string path = dir + e->d_name;
        if (stat(path.c_str(), &st) == 0 && st.st_mtime < limit)
            unlink(path.c_str());
    }
    closedir(d);
}

bool ad_copy(const std::string& src, const std::string& dst)
{
    int in = open(src.c_str(), O_RDONLY);
    if (in < 0)
        return false;
    const std::string tmp = dst + ".tmp~";
    int out = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (out < 0)
    {
        close(in);
        return false;
    }
    bool ok = true;
    static thread_local char buf[1 << 16];
    for (;;)
    {
        ssize_t n = read(in, buf, sizeof buf);
        if (n < 0)
        {
            ok = false;
            break;
        }
        if (n == 0)
            break;
        if (write(out, buf, n) != n)
        {
            ok = false;
            break;
        }
    }
    struct stat st;
    const bool have_st = fstat(in, &st) == 0;
    close(in);
    close(out);
    if (!ok || rename(tmp.c_str(), dst.c_str()) != 0)
    {
        unlink(tmp.c_str());
        return false;
    }
    // Время ставим после переименования: при замене файла общая память оставляет
    // прежнее время, и сверка видела бы копию «старой».
    if (have_st)
    {
        timespec ts[2] = { st.st_atim, st.st_mtim };
        utimensat(AT_FDCWD, dst.c_str(), ts, 0);
    }
    return true;
}

void ad_sync(const std::string& A, const std::string& B, bool bidir)
{
    const std::string manifest_path = g_ad_old + "sync_manifest.txt";
    std::set<std::string> known, now;
    if (FILE* f = fopen(manifest_path.c_str(), "rb"))
    {
        char line[1024];
        while (fgets(line, sizeof line, f))
        {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0])
                known.insert(line);
        }
        fclose(f);
    }
    ad_mkdirs(A + "savedgames/");
    ad_mkdirs(B + "savedgames/");
    ad_mkdirs(A + "screenshots/");
    ad_mkdirs(B + "screenshots/");
    AdMap a, b;
    const bool scanned_a = ad_scan(A, a);
    const bool scanned_b = ad_scan(B, b);
    if (!scanned_a || !scanned_b)
    {
        Msg("! Данные игрока: папка %s просмотрена не целиком -- синхронизация пропущена, ничего не удалено",
            scanned_a ? B.c_str() : A.c_str());
        return;
    }
    ad_trash_purge(A);
    ad_trash_purge(B);
    std::set<std::string> names;
    for (auto& i : a)
        names.insert(i.first);
    for (auto& i : b)
        names.insert(i.first);
    int copied = 0, deleted = 0;
    for (const std::string& n : names)
    {
        const bool ia = a.count(n) != 0, ib = b.count(n) != 0, k = known.count(n) != 0;
        if (ia && ib)
        {
            const double d = difftime(a[n].mtime, b[n].mtime);
            if (d > 2)
            {
                if (ad_copy(A + n, B + n))
                    ++copied;
            }
            else if (d < -2 && bidir)
            {
                if (ad_copy(B + n, A + n))
                    ++copied;
            }
            now.insert(n);
        }
        else if (ia)
        {
            if (bidir && k)
            {
                ad_trash(A, n);
                ++deleted;
            }
            else if (ad_copy(A + n, B + n))
            {
                ++copied;
                now.insert(n);
            }
        }
        else
        {
            if (k)
            {
                ad_trash(B, n);
                ++deleted;
            }
            else if (bidir && ad_copy(B + n, A + n))
            {
                ++copied;
                now.insert(n);
            }
        }
    }
    if (now != known)
    {
        if (FILE* f = fopen(manifest_path.c_str(), "wb"))
        {
            for (const std::string& n : now)
                fprintf(f, "%s\n", n.c_str());
            fclose(f);
        }
    }
    if (copied || deleted)
        Msg("* Данные игрока: %s -> %s, скопировано %d, удалено %d", A.c_str(), B.c_str(), copied, deleted);
}

// Журналы: один раз копируем то, чего в новой папке ещё нет (не синхронизируем).
void ad_copy_logs_once(const std::string& from, const std::string& to)
{
    DIR* d = opendir((from + "logs/").c_str());
    if (!d)
        return;
    ad_mkdirs(to + "logs/");
    while (dirent* e = readdir(d))
    {
        if (e->d_name[0] == '.')
            continue;
        const std::string src = from + "logs/" + e->d_name, dst = to + "logs/" + e->d_name;
        struct stat st;
        if (stat(src.c_str(), &st) == 0 && S_ISREG(st.st_mode) && stat(dst.c_str(), &st) != 0)
            ad_copy(src, dst);
    }
    closedir(d);
}

// Сохранения со скобками и т.п. в имени (старое имя устройства «S23 Ultra(Иван)») переименовываются: с такими именами
// игра отказывалась их загружать. Переименование -- в обеих копиях папки, иначе сверка вернёт старые имена.
void ad_clean_save_names(const std::string& root)
{
    const std::string dir = root + "savedgames/";
    DIR* d = opendir(dir.c_str());
    if (!d)
        return;
    std::vector<std::string> names;
    while (dirent* e = readdir(d))
        names.emplace_back(e->d_name);
    closedir(d);
    int renamed = 0;
    for (const std::string& n : names)
    {
        if (n.find_first_of(":*?\"<>|^()[]%") == std::string::npos)
            continue;
        char buf[512];
        xr_strcpy(buf, n.c_str());
        android_clean_save_name(buf);
        // «.sav» после очистки хвостовых пробелов остаётся: расширение не содержит запрещённых символов
        if (!buf[0] || n == buf)
            continue;
        struct stat st;
        if (stat((dir + buf).c_str(), &st) == 0)
            continue;
        if (rename((dir + n).c_str(), (dir + buf).c_str()) == 0)
            ++renamed;
    }
    if (renamed)
        Msg("* Сохранения: переименовано %d файлов (скобки и другие запрещённые символы в имени)", renamed);
}

// Содержимое savedgames для журнала: имена с байтами не из ASCII -- в виде \xNN (сохранения ТЧ с русским именем
// записаны в cp1251), размер, время. Бетатестер видел после обновления пустой список сохранений (19.10).
void ad_log_saves(const std::string& root, pcstr tag)
{
    const std::string dir = root + "savedgames/";
    DIR* d = opendir(dir.c_str());
    if (!d)
    {
        Msg("* Сохранения (%s): %s не открывается (errno %d)", tag, dir.c_str(), errno);
        return;
    }
    int count = 0;
    while (dirent* e = readdir(d))
    {
        if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2])))
            continue;
        ++count;
        if (count > 40)
            continue;
        std::string name;
        for (const char* p = e->d_name; *p; ++p)
        {
            const u8 c = u8(*p);
            if (c >= 0x20 && c < 0x80)
                name += char(c);
            else
            {
                char hex[8];
                xr_sprintf(hex, "\\x%02x", c);
                name += hex;
            }
        }
        struct stat st;
        if (stat((dir + e->d_name).c_str(), &st) == 0)
            Msg("*   %s  %lld байт, время %lld", name.c_str(), (long long)st.st_size, (long long)st.st_mtime);
        else
            Msg("*   %s  (stat errno %d)", name.c_str(), errno);
    }
    closedir(d);
    Msg("* Сохранения (%s): %s -- файлов %d", tag, dir.c_str(), count);
}
} // namespace

// Вызывается при чтении fsgame.ltx вместо пути $app_data_root$. Возвращает путь
// рабочей папки данных (с косой в конце).
static std::string android_appdata_root(pcstr fs_root)
{
    std::string root = fs_root;
    for (char& c : root)
        if (c == '\\')
            c = '/';
    if (root.empty() || root.back() != '/')
        root += '/';
    g_ad_old = root + "_appdata_/";
    ad_mkdirs(g_ad_old);
    g_ad_work = g_ad_old;

    std::string nw = android_mods_root(fs_root).c_str();
    const bool nw_ok = ad_writable(nw);
    Msg("* Данные игрока: %s %s (errno %d)", nw.c_str(), nw_ok ? "доступна" : "недоступна", nw_ok ? 0 : errno);
    ad_clean_save_names(g_ad_old);
    ad_log_saves(g_ad_old, "приложение, до сверки");
    if (nw_ok)
    {
        g_ad_new = nw;
        g_ad_active = true;
        ad_clean_save_names(g_ad_new);
        ad_log_saves(g_ad_new, "общая папка, до сверки");
        ad_sync(g_ad_old, g_ad_new, true);
        ad_log_saves(g_ad_new, "общая папка, после сверки");
        ad_copy_logs_once(g_ad_old, g_ad_new);
        // Рабочее место не зависит от переключателя «Моды»: иначе при его смене сохранения
        // «появлялись и пропадали» (рабочей становилась то одна папка, то другая).
        g_ad_work = g_ad_new;
    }
    // Рабочие папки должны существовать всегда: без доступа к общей памяти синхронизация (ad_sync)
    // их не создаёт, и запись сохранения падала с errno 2 -- кнопка «Последнее сохранение» не работала.
    ad_mkdirs(g_ad_work + "savedgames/");
    ad_mkdirs(g_ad_work + "screenshots/");
    return g_ad_work;
}

void (*g_android_shot_poll)() = nullptr;

namespace
{
std::mutex g_flush_mtx;
std::vector<void (*)()> g_flush_hooks;
} // namespace

void android_add_flush_hook(void (*hook)())
{
    std::lock_guard<std::mutex> lock(g_flush_mtx);
    if (std::find(g_flush_hooks.begin(), g_flush_hooks.end(), hook) == g_flush_hooks.end())
        g_flush_hooks.push_back(hook);
}

void android_flush_pending()
{
    std::vector<void (*)()> hooks;
    {
        std::lock_guard<std::mutex> lock(g_flush_mtx);
        hooks = g_flush_hooks;
    }
    for (auto hook : hooks)
        hook();
}

void android_appdata_sync(bool wait)
{
    if (!g_ad_active)
        return;
    std::lock_guard<std::mutex> lock(g_ad_mtx);
    const std::string& other = (g_ad_work == g_ad_new) ? g_ad_old : g_ad_new;
    if (wait)
    {
        if (g_ad_thread.joinable())
            g_ad_thread.join();
        ad_sync(g_ad_work, other, false);
        return;
    }
    if (g_ad_busy)
        return; // идущая синхронизация или следующая догонит
    if (g_ad_thread.joinable())
        g_ad_thread.join();
    g_ad_busy = true;
    g_ad_thread = std::thread([&other] {
        ad_sync(g_ad_work, other, false);
        g_ad_busy = false;
    });
}

void CLocatorAPI::android_scan_mods(const xr_string& real_dir, const xr_string& rel_dir,
    xr_vector<xr_string>& archives, xr_vector<mod_file>& loose)
{
    DIR* dir = opendir(real_dir.c_str());
    if (!dir)
        return;
    xr_vector<std::pair<xr_string, xr_string>> subdirs;
    while (dirent* e = readdir(dir))
    {
        // Только «.» и «..»: файлы вида «.45.ltx» (Gunslinger, ЗП, 25.10: конфиги патронов терялись при копировании
        // мода -- «Can't open section ammo_11.43x23_fmj») -- обычные файлы мода.
        if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2])))
            continue;
        const xr_string real = real_dir + e->d_name;
        // Тип записи берём из readdir (d_type): stat на каждый из 24 тысяч файлов мода на общей памяти (FUSE) стоил
        // секунд запуска. Размер и время файла достаёт android_probe_mod_files вместе с проверкой открытия, в потоках.
        bool is_dir;
        if (e->d_type == DT_DIR)
            is_dir = true;
        else if (e->d_type == DT_REG)
            is_dir = false;
        else
        {
            struct stat st;
            if (stat(real.c_str(), &st) != 0)
                continue;
            is_dir = S_ISDIR(st.st_mode);
        }
        // Проверка «файл открывается» вынесена из обхода (android_probe_mod_files): последовательный open() каждого
        // из 24 тысяч файлов на общей памяти (FUSE) занимал около минуты запуска.

        string_path lower;
        xr_strcpy(lower, e->d_name);
        xr_strlwr(lower);

        if (is_dir)
        {
            // bin -- программа для Windows (здесь свой движок), _appdata_ --
            // сохранения и настройки, они живут в папке приложения.
            if (rel_dir.empty() && (!xr_strcmp(lower, "bin") || !xr_strcmp(lower, "_appdata_") ||
                !xr_strcmp(lower, "savedgames") || !xr_strcmp(lower, "logs") || !xr_strcmp(lower, "screenshots") ||
                !xr_strcmp(lower, "reports") || !strncmp(lower, "shaders_cache", 13) || !xr_strcmp(lower, ".mod_trash")))
            {
                Msg("* Моды: папка %s пропущена", e->d_name);
                continue;
            }
            subdirs.emplace_back(real + "/", rel_dir + lower + "\\");
            continue;
        }

        if (rel_dir.empty())
        {
            // Архивы мода прямо в корне («gamedata.dbe» и т. п., так их кладёт установщик) подключает общий проход по
            // корню папки игры; здесь это не «лишний файл».
            if (cpcstr rext = strext(lower); rext && (!strncmp(rext, ".db", 3) || !strncmp(rext, ".xdb", 4)))
                continue;
            // fsgame.ltx, readme и прочее в корне -- не файлы игры. Раньше молча: мод, положивший game_levels.ltx
            // или levels.ltx прямо в корень, «не виделся» без единой строки в журнале.
            static int skipped_root_files = 0;
            if (skipped_root_files++ < 20)
                Msg("* Моды: файл в корне мода пропущен (нужен путь gamedata\\...): %s", e->d_name);
            continue;
        }
        // Thumbs.db (Windows) в моде: имя уже в нижнем регистре, ignore_name ждёт «Thumbs.db» -- файл шёл как архив и ронял игру
        // («Плохая компания», ЗП, 26.10).
        if (ignore_name(lower) || ignore_name(e->d_name) || !strcmp(lower, "thumbs.db") || !strcmp(lower, "desktop.ini"))
            continue;
        cpcstr ext = strext(lower);
        if (ext && (!strncmp(ext, ".db", 3) || !strncmp(ext, ".xdb", 4)))
        {
            archives.push_back(real);
            continue;
        }

        // Мод, распакованный во вложенную папку («Имя\\gamedata\\...»), не накладывался: префикс «имя\\» делал
        // все пути чужими. Срезаем всё до компонента gamedata, если сам путь с него не начинается.
        xr_string rel = rel_dir + lower;
        if (rel.compare(0, 9, "gamedata\\") != 0)
        {
            const size_t gd = rel.find("\\gamedata\\");
            if (gd != xr_string::npos)
            {
                static xr_vector<xr_string> reported_prefixes;
                static std::mutex prefix_mtx;
                std::lock_guard<std::mutex> prefix_lock(prefix_mtx);
                const xr_string prefix = rel.substr(0, gd + 1);
                if (std::find(reported_prefixes.begin(), reported_prefixes.end(), prefix) == reported_prefixes.end())
                {
                    reported_prefixes.push_back(prefix);
                    Msg("* Моды: корень мода сдвинут на %s", prefix.c_str());
                }
                rel = rel.substr(gd + 1);
            }
        }

        string_path name;
        FS_Path* root = get_path("$fs_root$");
        xr_strcpy(name, root->m_Path);
        xr_strcat(name, rel.c_str());
        loose.push_back({ name, real, 0, 0 });
    }
    closedir(dir);
    // Подпапки: до третьего уровня -- в потоках (readdir на общей памяти -- обращение к FUSE, обход 24 тысяч файлов
    // мода шёл около 8 с). Результаты склеиваются в порядке подпапок, как при последовательном обходе.
    size_t depth = 0;
    for (char c : rel_dir)
        depth += (c == '\\');
    if (depth < 3 && subdirs.size() > 1)
    {
        struct Part
        {
            xr_vector<xr_string> archives;
            xr_vector<mod_file> loose;
        };
        std::vector<std::future<Part>> parts;
        for (auto& sd : subdirs)
            parts.push_back(std::async(std::launch::async, [this, &sd] {
                Part p;
                android_scan_mods(sd.first, sd.second, p.archives, p.loose);
                return p;
            }));
        for (auto& f : parts)
        {
            Part p = f.get();
            archives.insert(archives.end(), p.archives.begin(), p.archives.end());
            loose.insert(loose.end(), std::make_move_iterator(p.loose.begin()), std::make_move_iterator(p.loose.end()));
        }
    }
    else
    {
        for (auto& sd : subdirs)
            android_scan_mods(sd.first, sd.second, archives, loose);
    }
}

void CLocatorAPI::android_probe_mod_files(xr_vector<xr_string>& archives, xr_vector<mod_file>& loose)
{
    // Файл, который виден в списке, но не открывается (имя папки в неверной кодировке после распаковки чужой
    // программой, чужие права): раньше его путь попадал в переопределения и игра падала на первом же чтении
    // (FileDownload: can't open file). Такой файл пропускаем -- берётся файл игры. Проверки идут в нескольких
    // потоках: на общей памяти каждый open() -- обращение к FUSE, и последовательный проход по 24 тысячам файлов
    // мода занимал около минуты.
    const size_t na = archives.size(), nl = loose.size(), n = na + nl;
    std::vector<char> bad(n, 0);
    std::atomic<size_t> next{ 0 };
    auto work = [&] {
        for (size_t i; (i = next.fetch_add(1)) < n;)
        {
            const xr_string& real = i < na ? archives[i] : loose[i - na].real;
            const int probe = open(real.c_str(), O_RDONLY);
            if (probe < 0)
            {
                bad[i] = 1;
                continue;
            }
            if (i >= na)
            {
                struct stat st;
                if (fstat(probe, &st) == 0)
                {
                    loose[i - na].size = u32(st.st_size);
                    loose[i - na].mtime = u32(st.st_mtime);
                }
            }
            close(probe);
        }
    };
    const unsigned threads = 16;
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t)
        pool.emplace_back(work);
    work();
    for (auto& t : pool)
        t.join();
    int reported = 0;
    xr_vector<xr_string> a2;
    for (size_t i = 0; i < na; ++i)
    {
        if (!bad[i])
            a2.push_back(archives[i]);
        else if (reported++ < 10)
            Msg("* Моды: файл не открывается, пропущен: %s", archives[i].c_str());
    }
    xr_vector<mod_file> l2;
    l2.reserve(nl);
    for (size_t i = 0; i < nl; ++i)
    {
        if (!bad[na + i])
            l2.push_back(std::move(loose[i]));
        else if (reported++ < 10)
            Msg("* Моды: файл не открывается, пропущен: %s", loose[i].real.c_str());
    }
    archives.swap(a2);
    loose.swap(l2);
}

XRCORE_API bool g_xrmpe_mode = false;

void CLocatorAPI::android_mount_xrmpe()
{
    FS_Path* root = get_path("$fs_root$");
    if (!root)
        return;
    bool enabled = Core.Params && strstr(Core.Params, "-xrmpe");
    // Режим «Оборона» играется без аддона Call of Pripyat Co-op (аддоны взаимоисключающие, как в ПК-лаунчере): в файле xrmpe_on
    // лаунчер пишет «defence». Иначе у аддона свой system.ltx со списком персонажей Затона/Юпитера и карты Обороны не грузятся.
    bool without_addon = Core.Params && strstr(Core.Params, "-xrmpe_defence");
    if (!enabled)
    {
        string_path flag;
        xr_strcpy(flag, root->m_Path);
        convert_path_separators(flag);
        xr_strcat(flag, "xrmpe_on");
        struct stat fst;
        enabled = stat(flag, &fst) == 0;
        if (enabled)
        {
            if (FILE* ff = fopen(flag, "rb"))
            {
                char word[16]{};
                fread(word, 1, sizeof(word) - 1, ff);
                fclose(ff);
                if (!strncmp(word, "defence", 7))
                    without_addon = true;
            }
        }
    }
    if (!enabled)
        return;
    const xr_string base = android_mods_root(root->m_Path) + "xrmpe/";
    struct stat st;
    if (stat(base.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
    {
        Msg("! xrMPE: папки %s нет, режим не включён", base.c_str());
        return;
    }
    g_xrmpe_mode = true;
    // patches (общие данные мода) -> mp (карты Defence) -> addons (кооператив CoP).
    static const char* const groups[] = { "patches/", "mp/", "addons/" };
    size_t mounted = 0;
    for (const char* g : groups)
    {
        if (without_addon && !strcmp(g, "addons/"))
        {
            Msg("* xrMPE: режим «Оборона», аддон кооператива не подключается");
            continue;
        }
        const xr_string dir = base + g;
        xr_vector<xr_string> found;
        if (DIR* d = opendir(dir.c_str()))
        {
            while (dirent* e = readdir(d))
            {
                cpcstr ext = strext(e->d_name);
                if (ext && (!strncasecmp(ext, ".db", 3) || !strncasecmp(ext, ".xdb", 4)))
                    found.push_back(dir + e->d_name);
            }
            closedir(d);
        }
        std::sort(found.begin(), found.end());
        for (const xr_string& a : found)
        {
            if (access(a.c_str(), R_OK) != 0)
            {
                Msg("! xrMPE: файл не открывается, пропущен: %s", a.c_str());
                continue;
            }
            Msg("* xrMPE: архив %s", a.c_str());
            ProcessArchive(a.c_str());
            ++mounted;
        }
    }
    Msg("* xrMPE: режим включён, подключено архивов: %zu (папка %s)", mounted, base.c_str());
}

void CLocatorAPI::android_mount_mods()
{
    FS_Path* root = get_path("$fs_root$");
    if (!root)
        return;
    // Защита от вылета при запуске (5.11): launch_pending кладётся на каждом старте и снимается, когда дошли до главного
    // меню (android_launch_ok). Если он остался с прошлого запуска -- игра упала до меню; при включённых модах
    // выключаем их (убираем mods_on) и оставляем метку mods_autooff, по которой меню покажет игроку окно.
    {
        string_path pend, on, autooff;
        xr_strcpy(pend, root->m_Path);
        convert_path_separators(pend);
        xr_strcpy(on, pend);
        xr_strcpy(autooff, pend);
        xr_strcat(pend, "launch_pending");
        xr_strcat(on, "mods_on");
        xr_strcat(autooff, "mods_autooff");
        struct stat pst;
        if (stat(pend, &pst) == 0 && stat(on, &pst) == 0)
        {
            Msg("! Прошлый запуск не дошёл до главного меню, моды включены -- выключаем автоматически");
            remove(on);
            if (FILE* f = fopen(autooff, "wb"))
                fclose(f);
        }
        if (FILE* f = fopen(pend, "wb"))
            fclose(f);
    }
    // Моды включает игрок: переключатель «Моды» в настройках (вкладка
    // «Игра») кладёт в папку игры файл mods_on.
    {
        string_path flag;
        xr_strcpy(flag, root->m_Path);
        convert_path_separators(flag);
        xr_strcat(flag, "mods_on");
        struct stat fst;
        if (stat(flag, &fst) != 0)
        {
            Msg("* Моды выключены");
            return;
        }
    }
    const xr_string mods = android_mods_root(root->m_Path);
    struct stat st;
    if (stat(mods.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
    {
        Msg("* Моды: папки %s нет (или нет доступа к общей памяти)", mods.c_str());
        return;
    }

    xr_vector<xr_string> archives;
    xr_vector<mod_file> loose;
    CTimer scan_t;
    scan_t.Start();
    android_scan_mods(mods, "", archives, loose);
    Msg("* Моды: обход папок %.1f с", scan_t.GetElapsed_sec());
    // Отдельные файлы мода (десятки тысяч) при запуске больше не проверяются: open() на общей памяти -- обращение к
    // FUSE, и на слабых телефонах (Infinix HOT 50, 24 тысячи файлов) проверка занимала 43 из 56 секунд запуска.
    // Размер файла берётся при первом открытии, а файл мода, который не открылся (чужие права, имя в неверной
    // кодировке), при открытии заменяется файлом игры (file_from_cache). Архивов мода единицы -- их проверяем сразу.
    {
        xr_vector<xr_string> ok_archives;
        for (const xr_string& a : archives)
        {
            if (access(a.c_str(), R_OK) == 0)
                ok_archives.push_back(a);
            else
                Msg("* Моды: файл не открывается, пропущен: %s", a.c_str());
        }
        archives.swap(ok_archives);
    }
    // Сперва архивы, потом отдельные файлы: файл мода важнее архива мода,
    // как на ПК файл в gamedata важнее архива.
    // Порядок архивов мода -- по имени (gamedata.dbe, dbf, dbg...): readdir на общей памяти его не гарантирует,
    // а позднему архиву положено перекрывать ранний.
    std::sort(archives.begin(), archives.end(),
        [](const xr_string& a, const xr_string& b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });
    // Игрок часто держит в этой же папке саму игру (из неё её и ставили). Её архивы -- не мод: подключённые последними,
    // они перекрыли бы файлы порта, и игра падала бы при загрузке (WeaponKnife). Архив с именем и размером игрового
    // пропускается всегда. Копия другой сборки (размеры не сходятся) узнаётся по раскладке: в одном корне не меньше
    // трёх архивов с именами игровых; из неё пропускаются они же и всё из папок levels, localization, mp, resources.
    // Прочее (xpatch_03.db, gamedata.dbe рядом с игрой) -- мод.
    const auto file_name = [](const xr_string& path)
    {
        const size_t at = path.find_last_of("/\\");
        return at == xr_string::npos ? path : path.substr(at + 1);
    };
    struct own_archive
    {
        xr_string name;
        size_t size;
    };
    xr_vector<own_archive> own;
    for (const archive& A : m_archives)
        own.push_back({ file_name(A.path.c_str()), size_t(A.size) });
    const auto own_name = [&](const xr_string& name)
    {
        return std::any_of(own.begin(), own.end(), [&](const own_archive& o) { return strcasecmp(o.name.c_str(), name.c_str()) == 0; });
    };
    const auto own_same = [&](const xr_string& path)
    {
        struct stat ast;
        const xr_string name = file_name(path);
        return stat(path.c_str(), &ast) == 0 && std::any_of(own.begin(), own.end(), [&](const own_archive& o)
            { return o.size == size_t(ast.st_size) && strcasecmp(o.name.c_str(), name.c_str()) == 0; });
    };
    // Корень копии: всё до первой папки раскладки ЧН и ЗП, а без неё (ТЧ) -- папка архива. data -- папка с данными игры.
    const auto copy_root = [&](const xr_string& path, bool& data)
    {
        static const char* const dirs[] = { "levels", "localization", "mp", "resources", "patches" };
        data = false;
        // mods кончается на «/»: с неё и начинаем, иначе папки самого верхнего уровня (levels, patches) не узнаются.
        for (size_t at = mods.size() - 1, end; (end = path.find('/', at + 1)) != xr_string::npos; at = end)
            for (const char* d : dirs)
                if (path[at] == '/' && end - at - 1 == strlen(d) && strncasecmp(path.c_str() + at + 1, d, end - at - 1) == 0)
                {
                    data = d != dirs[4];
                    return path.substr(0, at);
                }
        return path.substr(0, path.find_last_of('/'));
    };
    xr_map<xr_string, u32> copies;
    for (const xr_string& a : archives)
    {
        bool data;
        if (own_name(file_name(a)))
            ++copies[copy_root(a, data)];
    }
    const auto is_game_archive = [&](const xr_string& path)
    {
        if (own_same(path))
            return true;
        bool data;
        const auto it = copies.find(copy_root(path, data));
        return it != copies.end() && it->second >= 3 && (data || own_name(file_name(path)));
    };
    for (const xr_string& a : archives)
    {
        if (is_game_archive(a))
        {
            Msg("* Моды: архив самой игры, пропущен: %s", a.c_str());
            continue;
        }
        Msg("* Моды: архив %s", a.c_str());
        ProcessArchive(a.c_str());
    }
    // Окно опций -- мобильное (скрипты и разметка из приложения): моды на базе OpenXRay (Gunslinger и др.) несут
    // его ПК-версию с настройками, которых на мобильном нет (режим шейдеров, градация цвета, «Настройки
    // шейдеров», язык, стиль интерфейса). Эти файлы мод подменить не может; остальные опции мода (клавиши, звук,
    // расширенные) читаются как прежде.
    static const char* const mobile_owned[] = {
        "gamedata\\scripts\\ui_mm_opt_main.script", "gamedata\\scripts\\ui_mm_opt_video.script",
        "gamedata\\scripts\\ui_mm_opt_gameplay.script", "gamedata\\configs\\ui\\ui_mm_opt.xml",
        "gamedata\\configs\\ui\\ui_mm_opt_16.xml",
    };
    size_t owned_skipped = 0;
    for (const mod_file& m : loose)
    {
        bool owned = false;
        for (const char* o : mobile_owned)
        {
            const size_t ol = strlen(o);
            if (m.name.size() > ol && (m.name[m.name.size() - ol - 1] == '\\' || m.name[m.name.size() - ol - 1] == '/') &&
                strcasecmp(m.name.c_str() + m.name.size() - ol, o) == 0)
                owned = true;
        }
        // Шейдеры -- часть движка (GLSL для Vulkan с правками под мобильные видеочипы): моды на базе OpenXRay несут
        // свои копии тех же файлов, которые ухудшают картинку или ломают видеочип. Файл, уже имеющийся в игре или
        // приложении, мод не подменяет; новые шейдеры мода (которых нет) подключаются.
        if (!owned && m.name.size() > 17)
        {
            const char* p = strstr(m.name.c_str(), "gamedata\\shaders\\");
            if (!p)
                p = strstr(m.name.c_str(), "gamedata/shaders/");
            if (p && file_find_it(m.name.c_str()) != m_files.end())
                owned = true;
        }
        if (owned)
        {
            ++owned_skipped;
            continue;
        }
        const file* f = Register(m.name.c_str(), VFS_STANDARD_FILE, 0, 0, m.size, m.size, m.mtime);
        m_mod_redirect[f->name] = m.real;
    }
    Msg("* Моды: %s -- файлов %zu, архивов %zu (мобильные файлы опций и шейдеры не подменены: %zu)", mods.c_str(),
        loose.size(), archives.size(), owned_skipped);

    // Диагностика: что мод кладёт и куда (жалобы «движок не видит levels.ltx мода»).
    {
        const size_t root_len = xr_strlen(root->m_Path);
        size_t outside_gamedata = 0;
        xr_vector<xr_string> outside_examples;
        bool game_ltx = false, game_levels = false, levels_ltx = false, alife = false;
        for (const mod_file& m : loose)
        {
            const xr_string rel = m.name.size() > root_len ? m.name.substr(root_len) : m.name;
            if (rel.compare(0, 9, "gamedata\\") != 0)
            {
                ++outside_gamedata;
                if (outside_examples.size() < 8)
                    outside_examples.push_back(rel);
                continue;
            }
            const size_t slash = rel.rfind('\\');
            const xr_string base = slash == xr_string::npos ? rel : rel.substr(slash + 1);
            if (base == "game.ltx")
            {
                game_ltx = true;
                Msg("* Моды: найден %s", rel.c_str());
            }
            else if (base == "game_levels.ltx")
            {
                game_levels = true;
                Msg("* Моды: найден %s", rel.c_str());
            }
            else if (base == "levels.ltx")
            {
                levels_ltx = true;
                Msg("* Моды: найден %s (движок сам levels.ltx не читает -- нужен #include в game.ltx)", rel.c_str());
            }
            else if (rel.find("\\alife\\") != xr_string::npos)
                alife = true;
        }
        Msg("* Моды: game.ltx %s, game_levels.ltx %s, levels.ltx %s, alife\\ %s; файлов вне gamedata: %zu",
            game_ltx ? "есть" : "нет", game_levels ? "есть" : "нет", levels_ltx ? "есть" : "нет",
            alife ? "есть" : "нет", outside_gamedata);
        for (const xr_string& ex : outside_examples)
            Msg("* Моды: вне gamedata: %s", ex.c_str());
    }
}
#endif


#if defined(XR_PLATFORM_ANDROID)
// Архивы, пересобранные в фоне на устройстве (vkAstcRepack.h): <архив>.astc -> <архив>. Вызывается до чтения архивов.
// Незавершённые <архив>.astc.tmp (игру закрыли посреди перепаковки) удаляются. Оригинал заменяется целиком
// (rename атомарен); в astc_state.txt записывается «каталог/имя размер» готового архива.
static void android_apply_astc_pending(pcstr root_path)
{
    static const char* const dirs[] = { "resources", "levels", "" };
    std::string root = root_path;
    for (auto& c : root)
        if (c == '\\')
            c = '/';
    if (root.empty() || root.back() != '/')
        root += '/';
    for (const char* sub : dirs)
    {
        const std::string dir = *sub ? root + sub + "/" : root;
        DIR* d = opendir(dir.c_str());
        if (!d)
            continue;
        std::vector<std::string> names;
        while (dirent* e = readdir(d))
            names.push_back(e->d_name);
        closedir(d);
        for (const std::string& n : names)
        {
            if (n.size() > 9 && n.compare(n.size() - 9, 9, ".astc.tmp") == 0)
            {
                remove((dir + n).c_str());
                continue;
            }
            if (n.size() <= 5 || n.compare(n.size() - 5, 5, ".astc") != 0)
                continue;
            const std::string target = dir + n.substr(0, n.size() - 5);
            const std::string ready = dir + n;
            struct stat st{};
            if (stat(ready.c_str(), &st) != 0 || st.st_size < 1024)
                continue;
            // 6.11: перепаковка ASTC отключена (белые текстуры у игроков). Готовые, но не подменённые <архив>.astc больше не
            // подставляются на место оригинала -- удаляются (оригинал при этом не тронут, место освобождается).
            constexpr bool k_apply_astc = false;
            if (!k_apply_astc)
            {
                remove(ready.c_str());
                continue;
            }
            if (rename(ready.c_str(), target.c_str()) == 0)
            {
                if (FILE* sf = fopen((root + "astc_state.txt").c_str(), "ab"))
                {
                    fprintf(sf, "%s%s%s %lld\n", sub, *sub ? "/" : "", n.substr(0, n.size() - 5).c_str(), static_cast<long long>(st.st_size));
                    fclose(sf);
                }
            }
        }
    }
}
#endif

void CLocatorAPI::_initialize(u32 flags, pcstr target_folder, pcstr fs_name)
{
    ZoneScoped;

    char _delimiter = '|'; //','
    if (m_Flags.is(flReady))
        return;
    CTimer t;
    t.Start();
    Log("Initializing File System...");
    const size_t M1 = Memory.mem_usage();

    m_Flags.set(flags, true);

    // scan root directory
    string4096 buf;

    // append application path
    if (m_Flags.is(flScanAppRoot))
        append_path("$app_root$", Core.ApplicationPath, nullptr, false);

    //-----------------------------------------------------------
    // append application data path
    // target folder
    if (m_Flags.is(flTargetFolderOnly))
    {
        append_path("$target_folder$", target_folder, nullptr, true);
    }
    else
    {
        ZoneScopedN("Process FS ltx");
        IReader* pFSltx = setup_fs_ltx(fs_name);
#if defined(XR_PLATFORM_ANDROID)
        // Корень игры уже известен (fsgame.ltx его не объявляет), архивы ещё не читались: подмена готовых <архив>.astc.
        {
            FS_Path* astc_root = nullptr;
            if (get_path("$fs_root$", &astc_root) && astc_root)
                android_apply_astc_pending(astc_root->m_Path);
        }
#endif

        // append all pathes
        string_path id, root, add, def, capt;
        pcstr lp_add, lp_def, lp_capt;
        string16 b_v;
        string4096 temp;

        while (!pFSltx->eof())
        {
            ZoneScopedN("Read string");

            pFSltx->r_string(buf, sizeof buf);
            if (buf[0] == ';')
                continue;

            _GetItem(buf, 0, id, '=');

            if (!m_Flags.is(flBuildCopy) && 0 == xr_strcmp(id, "$build_copy$"))
                continue;

            _GetItem(buf, 1, temp, '=');
            int cnt = _GetItemCount(temp, _delimiter);
            R_ASSERT2(cnt >= 3, temp);
            u32 fl = 0;
            _GetItem(temp, 0, b_v, _delimiter);

            if (CInifile::isBool(b_v))
                fl |= FS_Path::flRecurse;

            _GetItem(temp, 1, b_v, _delimiter);
            if (CInifile::isBool(b_v))
                fl |= FS_Path::flNotif;

            _GetItem(temp, 2, root, _delimiter);
            _GetItem(temp, 3, add, _delimiter);
            _GetItem(temp, 4, def, _delimiter);
            _GetItem(temp, 5, capt, _delimiter);
            xr_strlwr(id);

            xr_fs_strlwr(root);
            lp_add = cnt >= 4 ? xr_fs_strlwr(add) : 0;
            lp_def = cnt >= 5 ? def : 0;
            lp_capt = cnt >= 6 ? capt : 0;

            auto p_it = m_paths.find(root);

#if defined(XR_PLATFORM_ANDROID)
            std::string android_data_root;
            if (0 == xr_strcmp(id, "$app_data_root$") && p_it != m_paths.end())
                g_android_player_root = android_data_root = android_appdata_root(p_it->second->m_Path);
            FS_Path* P = android_data_root.empty() ?
                xr_new<FS_Path>(p_it != m_paths.end() ? p_it->second->m_Path : root, lp_add, lp_def, lp_capt, fl) :
                xr_new<FS_Path>(android_data_root.c_str(), nullptr, lp_def, lp_capt, fl);
#else
            FS_Path* P = xr_new<FS_Path>(p_it != m_paths.end() ? p_it->second->m_Path : root, lp_add, lp_def, lp_capt, fl);
#endif
            bNoRecurse = !(fl & FS_Path::flRecurse);
#if defined(XR_PLATFORM_ANDROID)
            if (0 == xr_strcmp(id, "$game_data$") && xr_strlen(P->m_Path) < sizeof g_android_lower_root)
            {
                xr_strcpy(g_android_lower_root, sizeof g_android_lower_root, P->m_Path);
                g_android_lower_root_len = xr_strlen(g_android_lower_root);
            }
#endif
            Recurse(P->m_Path);
#if defined(XR_PLATFORM_ANDROID)
            // Языки: русский -- на месте обычного архива локализации (патчи
            // дальше по списку его перекрывают), остальные -- после патчей.
            if (0 == xr_strcmp(id, "$arch_dir_localization$"))
                android_mount_localization(P->m_Path);
            else if (0 == xr_strcmp(id, "$arch_dir_patches$"))
                android_mount_localization_late();
#endif
            auto I = m_paths.emplace(xr_strdup(id), P);
#ifndef DEBUG
            m_Flags.set(flCacheFiles, false);
#endif // DEBUG

            CHECK_OR_EXIT(I.second,
                "The file 'fsgame.ltx' is corrupted (it contains duplicated lines).\n"
                "Please reinstall the game or fix the problem manually.");
        }
        r_close(pFSltx);
        R_ASSERT(path_exist("$app_data_root$"));
#if defined(XR_PLATFORM_ANDROID)
        android_mount_localization_late(); // если патчей в fsgame.ltx нет
        android_mount_xrmpe();
        android_mount_mods();
#endif
    };

    const size_t M2 = Memory.mem_usage();
    Msg("FS: %zu files cached %zu archives, %zuKb memory used.", m_files.size(), m_archives.size(), (M2 - M1) / 1024);

    m_Flags.set(flReady, true);

    Msg("Init FileSystem %f sec", t.GetElapsed_sec());
    //-----------------------------------------------------------
    if (strstr(Core.Params, "-overlaypath"))
    {
        string1024 c_newAppPathRoot;
        sscanf(strstr(Core.Params, "-overlaypath ") + 13, "%[^ ] ", c_newAppPathRoot);
        FS_Path* pLogsPath = get_path("$logs$");
        FS_Path* pAppdataPath = get_path("$app_data_root$");

        if (pLogsPath)
            pLogsPath->_set_root(c_newAppPathRoot);
        if (pAppdataPath)
        {
            pAppdataPath->_set_root(c_newAppPathRoot);
            rescan_path(pAppdataPath->m_Path, pAppdataPath->m_Flags.is(FS_Path::flRecurse));
        }
    }

    rec_files.clear();
    //-----------------------------------------------------------

    CreateLog(nullptr != strstr(Core.Params, "-nolog"));
    xrDebug::OnFilesystemInitialized();
}

void CLocatorAPI::_destroy()
{
    ZoneScoped;

#if defined(XR_PLATFORM_ANDROID)
    // Чистое завершение игры: метка «запуск не дошёл до меню» не нужна, иначе при выходе до главного меню (например, закрыли окно
    // отчёта о вылете) следующий запуск ошибочно выключит моды. После настоящего вылета сюда не доходим -- метка остаётся (14.11).
    if (FS_Path* root = get_path("$fs_root$"))
    {
        string_path pend;
        xr_strcpy(pend, root->m_Path);
        convert_path_separators(pend);
        xr_strcat(pend, "launch_pending");
        remove(pend);
    }
#endif

    for (auto& it : m_files)
    {
        auto str = pstr(it.name);
        xr_free(str);
    }
    m_files.clear();

    for (auto& it : m_paths)
    {
        auto str = pstr(it.first);
        xr_free(str);
        xr_delete(it.second);
    }
    m_paths.clear();

    for (auto& it : m_archives)
    {
        xr_delete(it.header);
        it.close();
    }
    m_archives.clear();

    _dump_open_files(1);
    CloseLog();
}

pcstr CLocatorAPI::find_nocase(pcstr path)
{
    check_pathes();
    // Файлы одной папки идут в реестре подряд: начинаем с начала папки.
    string_path dir;
    xr_strcpy(dir, path);
    pstr slash = strrchr(dir, _DELIMITER);
    if (!slash)
        return nullptr;
    slash[1] = 0;
    file desc;
    desc.name = dir;
    const size_t dir_len = xr_strlen(dir);
    for (auto it = m_files.lower_bound(desc); it != m_files.end(); ++it)
    {
        if (0 != strncmp(it->name, dir, dir_len))
            break;
        if (0 == strcasecmp(it->name, path))
            return it->name;
    }
    return nullptr;
}

const CLocatorAPI::file* CLocatorAPI::GetFileDesc(pcstr path)
{
    auto it = file_find_it(path);
    return it != m_files.end() ? &*it : nullptr;
}

void CLocatorAPI::files_starting(pcstr initial, pcstr name, const std::function<bool(pcstr)>& visit)
{
    FS_Path* path;
    if (!get_path(initial, &path))
        return;
    check_pathes();
    string_path prefix;
    strconcat(prefix, path->m_Path, name);
    m_files.starting(prefix, visit);
    string_path lowered;
    xr_strcpy(lowered, name);
    xr_strlwr(lowered);
    if (0 == xr_strcmp(lowered, name))
        return;
    strconcat(prefix, path->m_Path, lowered);
    m_files.starting(prefix, visit);
}

FileStatus CLocatorAPI::exist(pcstr fn, FSType fsType /*= FSType::Virtual*/)
{
    if ((fsType | FSType::Virtual) == FSType::Virtual)
    {
        auto it = file_find_it(fn);
        if (it != m_files.end())
            return FileStatus(true, false);
    }
    if ((fsType | FSType::External) == FSType::External)
    {
        struct stat buffer;
        return FileStatus(stat(fn, &buffer) == 0, true);
    }
    return FileStatus(false, false);
}

FileStatus CLocatorAPI::exist(pcstr path, pcstr name, FSType fsType /*= FSType::Virtual*/)
{
    string_path temp;
    update_path(temp, path, name);
    return exist(temp, fsType);
}

FileStatus CLocatorAPI::exist(string_path& fn, pcstr path, pcstr name, FSType fsType /*= FSType::Virtual*/)
{
    update_path(fn, path, name);
    return exist(fn, fsType);
}

FileStatus CLocatorAPI::exist(
    string_path& fn, pcstr path, pcstr name, pcstr ext, FSType fsType /*= FSType::Virtual*/)
{
    string_path nm;
    strconcat(sizeof nm, nm, name, ext);
    update_path(fn, path, nm);
    return exist(fn, fsType);
}

xr_vector<pstr>* CLocatorAPI::file_list_open(pcstr initial, pcstr folder, u32 flags)
{
    string_path N;
    R_ASSERT(initial && initial[0]);
    update_path(N, initial, folder);
    return file_list_open(N, flags);
}

xr_vector<pstr>* CLocatorAPI::file_list_open(pcstr _path, u32 flags)
{
    R_ASSERT(_path);
    VERIFY(flags);
    check_pathes();

    string_path N;

    if (path_exist(_path))
        update_path(N, _path, "");
    else
        xr_strcpy(N, sizeof N, _path);

    file desc;
    desc.name = N;
    files_it I = m_files.find(desc);
    if (I == m_files.end())
        return nullptr;

    xr_vector<char*>* dest = xr_new<xr_vector<char*>>();

    size_t base_len = xr_strlen(N);
    for (++I; I != m_files.end(); ++I)
    {
        const file& entry = *I;
        if (0 != strncmp(entry.name, N, base_len))
            break; // end of list
        const char* end_symbol = entry.name + xr_strlen(entry.name) - 1;
        if (*end_symbol != _DELIMITER)
        {
            // file
            if ((flags & FS_ListFiles) == 0)
                continue;

            const char* entry_begin = entry.name + base_len;
            if (flags & FS_RootOnly && strchr(entry_begin, _DELIMITER))
                continue; // folder in folder
            dest->push_back(xr_strdup(entry_begin));
            pstr fname = dest->back();
            if (flags & FS_ClampExt)
                if (nullptr != strext(fname))
                    *strext(fname) = 0;
        }
        else
        {
            // folder
            if ((flags & FS_ListFolders) == 0)
                continue;
            const char* entry_begin = entry.name + base_len;

            if (flags & FS_RootOnly && strchr(entry_begin, _DELIMITER) != end_symbol)
                continue; // folder in folder

            dest->push_back(xr_strdup(entry_begin));
        }
    }
    return dest;
}

void CLocatorAPI::file_list_close(xr_vector<pstr>*& lst)
{
    if (lst)
    {
        for (xr_vector<char*>::iterator I = lst->begin(); I != lst->end(); ++I)
            xr_free(*I);
        xr_delete(lst);
    }
}

size_t CLocatorAPI::file_list(FS_FileSet& dest, pcstr path, u32 flags /*= FS_ListFiles*/, pcstr mask /*= nullptr*/)
{
    R_ASSERT(path);
    VERIFY(flags);
    check_pathes();

    string_path N;
    if (path_exist(path))
        update_path(N, path, "");
    else
        xr_strcpy(N, sizeof N, path);

    file desc;
    desc.name = N;
    files_it I = m_files.find(desc);
    if (I == m_files.end())
        return 0;

    xr_vector<xr_string> masks;
    _SequenceToList(masks, mask);
    bool b_mask = !masks.empty();

    size_t base_len = xr_strlen(N);
    for (++I; I != m_files.end(); ++I)
    {
        const file& entry = *I;
        if (0 != strncmp(entry.name, N, base_len))
            break; // end of list
        pcstr end_symbol = entry.name + xr_strlen(entry.name) - 1;
        if (*end_symbol != _DELIMITER)
        {
            // file
            if ((flags & FS_ListFiles) == 0)
                continue;
            pcstr entry_begin = entry.name + base_len;
            if (flags & FS_RootOnly && strchr(entry_begin, _DELIMITER))
                continue; // folder in folder
            // check extension
            if (b_mask)
            {
                bool bOK = false;
                for (const auto& it : masks)
                {
                    if (PatternMatch(entry_begin, it.c_str()))
                    {
                        bOK = true;
                        break;
                    }
                }
                if (!bOK)
                    continue;
            }
            FS_File file;
            if (flags & FS_ClampExt)
                file.name = EFS.ChangeFileExt(entry_begin, "");
            else
                file.name = entry_begin;
            u32 fl = entry.vfs != VFS_STANDARD_FILE ? FS_File::flVFS : 0;
            file.size = entry.size_real;
            file.time_write = entry.modif;
            file.attrib = fl;
            dest.insert(file);
        }
        else
        {
            // folder
            if ((flags & FS_ListFolders) == 0)
                continue;
            pcstr entry_begin = entry.name + base_len;

            if (flags & FS_RootOnly && strchr(entry_begin, _DELIMITER) != end_symbol)
                continue; // folder in folder
            u32 fl = FS_File::flSubDir | (entry.vfs ? FS_File::flVFS : 0);
            dest.insert(FS_File(entry_begin, entry.size_real, entry.modif, fl));
        }
    }
    return dest.size();
}

void CLocatorAPI::check_cached_files(pstr fname, const size_t& fname_size, const file& desc, pcstr& source_name)
{
    string_path fname_copy;
    if (m_paths.size() <= 1)
        return;

    if (!path_exist("$server_root$"))
        return;

    pcstr path_base = get_path("$server_root$")->m_Path;
    size_t len_base = xr_strlen(path_base);
    pcstr path_file = fname;
    const size_t len_file = xr_strlen(path_file);
    if (len_file <= len_base)
        return;

    if (len_base == 1 && *path_base == _DELIMITER)
        len_base = 0;

    if (0 != memcmp(path_base, fname, len_base))
        return;

    bool bCopy = false;

    string_path fname_in_cache;
    update_path(fname_in_cache, "$cache$", path_file + len_base);
    files_it fit = file_find_it(fname_in_cache);
    if (fit != m_files.end())
    {
        // use
        const file& fc = *fit;
        if (fc.size_real == desc.size_real && fc.modif == desc.modif)
        {
            // use
        }
        else
        {
            // copy & use
            Msg("copy: db[%X],cache[%X] - '%s', ", desc.modif, fc.modif, fname);
            bCopy = true;
        }
    }
    else
    {
        // copy & use
        bCopy = true;
    }

    // copy if need
    if (bCopy)
    {
        IReader* _src;
        if (desc.size_real < 256 * 1024)
            _src = xr_new<CFileReader>(fname);
        else
            _src = xr_new<CVirtualFileReader>(fname);
        IWriter* _dst = xr_new<CFileWriter>(fname_in_cache, false);
        _dst->w(_src->pointer(), _src->length());
        xr_delete(_dst);
        xr_delete(_src);
        set_file_age(fname_in_cache, desc.modif);
        Register(fname_in_cache, VFS_STANDARD_FILE, 0, 0, desc.size_real, desc.size_real, desc.modif);
    }

    // Use
    source_name = &fname_copy[0];
    xr_strcpy(fname_copy, sizeof fname_copy, fname);
    xr_strcpy(fname, fname_size, fname_in_cache);
}

#if defined(XR_PLATFORM_ANDROID)
// access() на общем хранилище (FUSE) говорит «можно» для имён, которые open() не открывает (имя с байтами не UTF-8 из мода,
// «item_с4.thm» Spectrum, 17.11) -- проверяем настоящим open().
extern "C" __attribute__((weak)) int __wrap_open(const char* path, int flags, ...); // android_fs_names.cpp: cp1251 -> UTF-8
static bool android_file_openable(const char* path)
{
    // Прямой вызов обёртки: open() с двумя аргументами в этом файле превращается в __open_2 (FORTIFY), а он линкёром
    // не подменяется -- путь с русским именем (cp1251) не переводился в UTF-8 и не открывался (18.11, S26 Ultra).
    // Сначала access(): на общем хранилище (FUSE) он «находит» файл (lookup), и только после этого open() открывает имя с
    // байтами не из UTF-8 (русские сохранения ТЧ/ЧН в windows-1251). Голый open() давал ENOENT -- в 002.15-002.17 такие
    // сохранения перестали открываться («Не совпадает версия», 18.11). Старый код делал access() и затем open().
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        if (attempt)
            usleep(20000);
        if (access(path, R_OK) != 0)
            continue;
        const int fd = __wrap_open ? __wrap_open(path, O_RDONLY) : open(path, O_RDONLY);
        if (fd >= 0)
        {
            close(fd);
            return true;
        }
    }
    return false;
}
#endif

void CLocatorAPI::file_from_cache_impl(IReader*& R, pstr fname, const file& desc)
{
#if defined(XR_PLATFORM_ANDROID)
    // Имя из реестра файлов не открывается (бета-тест 27.10, мод «Будни Школьника»: имя текстуры с испорченными первыми
    // байтами) -- прежде FileDownload закрывал игру ASSERT-ом, теперь файл считается отсутствующим.
    // Имя в реестре -- с «\»: для access() разделители приводятся как при открытии файла (иначе не открывался ни один файл)
    string_path conv_name;
    xr_strcpy(conv_name, fname);
    convert_path_separators(conv_name);
    if (!android_file_openable(conv_name))
    {
        Msg("! FS: файл не открывается (errno %d): %s", errno, fname);
        R = nullptr;
        return;
    }
#endif
    if (desc.size_real < 16 * 1024)
    {
        R = xr_new<CFileReader>(fname);
        return;
    }

    R = xr_new<CVirtualFileReader>(fname);
}

void CLocatorAPI::file_from_cache_impl(CStreamReader*& R, pstr fname, const file& desc)
{
#if defined(XR_PLATFORM_ANDROID)
    // Имя в реестре -- с «\»: для access() разделители приводятся как при открытии файла (иначе не открывался ни один файл)
    string_path conv_name;
    xr_strcpy(conv_name, fname);
    convert_path_separators(conv_name);
    if (!android_file_openable(conv_name))
    {
        Msg("! FS: файл не открывается (errno %d): %s", errno, fname);
        R = nullptr;
        return;
    }
#endif
    CFileStreamReader* r = xr_new<CFileStreamReader>();
    r->construct(fname, BIG_FILE_READER_WINDOW_SIZE);
    R = r;
}

template <typename T> void CLocatorAPI::file_from_cache(T*& R, pstr fname, const size_t& fname_size, const file& desc, pcstr& source_name)
{
#if defined(XR_PLATFORM_ANDROID)
    // Файл мода: размер при запуске не определялся (см. android_mount_mods) -- берём настоящий здесь. Если файл мода не
    // открывается, вместо него берётся файл игры (раньше такой файл отсеивался проверкой при запуске).
    if (!m_mod_redirect.empty())
    {
        const auto it = m_mod_redirect.find(desc.name);
        if (it != m_mod_redirect.end())
        {
            string_path orig_name;
            xr_strcpy(orig_name, fname);
            xr_strcpy(fname, fname_size, it->second.c_str());
            file real_desc = desc;
            string_path conv_real;
            xr_strcpy(conv_real, fname);
            convert_path_separators(conv_real);
            struct stat rst;
            if (stat(conv_real, &rst) == 0)
                real_desc.size_real = real_desc.size_compressed = u32(rst.st_size);
            file_from_cache_impl(R, fname, real_desc);
            if (!R)
            {
                xr_strcpy(fname, fname_size, orig_name);
                real_desc.size_real = real_desc.size_compressed = 0;
                string_path conv_orig;
                xr_strcpy(conv_orig, orig_name);
                convert_path_separators(conv_orig);
                if (stat(conv_orig, &rst) == 0)
                    real_desc.size_real = real_desc.size_compressed = u32(rst.st_size);
                file_from_cache_impl(R, fname, real_desc);
            }
            return;
        }
    }
#endif
#ifdef DEBUG
    if (m_Flags.is(flCacheFiles))
        check_cached_files(fname, fname_size, desc, source_name);
#endif // DEBUG

    file_from_cache_impl(R, fname, desc);
}

#if defined(XR_PLATFORM_ANDROID)
// Учёт открытых читателей файлов из архивов: каждый держит отображение архива в память, и забытый
// читатель съедает ячейки таблицы отображений процесса (предел -- около 65 тысяч). Отчёт -- stat_memory.
namespace
{
std::mutex g_pack_lock;
std::unordered_map<void*, std::string>& pack_live()
{
    static auto& map = *new std::unordered_map<void*, std::string>();
    return map;
}
} // namespace

void pack_reader_forget(void* base)
{
    std::scoped_lock guard(g_pack_lock);
    pack_live().erase(base);
}

XRCORE_API void pack_reader_report()
{
    std::scoped_lock guard(g_pack_lock);
    std::unordered_map<std::string, u32> count;
    for (const auto& [base, name] : pack_live())
    {
        ++count[name];
    }
    std::vector<std::pair<u32, std::string>> sorted;
    for (const auto& [name, n] : count)
        sorted.emplace_back(n, name);
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    Msg("* Читателей архивов открыто: %zu", pack_live().size());
    for (size_t i = 0; i < sorted.size() && i < 25; ++i)
        Msg("*   %u x %s", sorted[i].first, sorted[i].second.c_str());
}
#endif

void CLocatorAPI::file_from_archive(IReader*& R, pcstr fname, const file& desc)
{
    // Archived one
    archive& A = m_archives[desc.vfs];
    size_t start = desc.ptr / dwAllocGranularity * dwAllocGranularity;
    size_t end = (desc.ptr + desc.size_compressed) / dwAllocGranularity;
    if ((desc.ptr + desc.size_compressed) % dwAllocGranularity)
        end += 1;
    end *= dwAllocGranularity;
    if (end > A.size)
        end = A.size;
    const size_t sz = end - start;
#if defined(XR_PLATFORM_WINDOWS)
    u8* ptr = (u8*)MapViewOfFile(A.hSrcMap, FILE_MAP_READ, 0, start, sz);
    VERIFY3(ptr, "cannot create file mapping on file", fname);
#elif defined(XR_PLATFORM_POSIX)
    u8* ptr = (u8*)::mmap(NULL, sz, PROT_READ, MAP_SHARED, A.hSrcFile, start);
    VERIFY3(ptr && ptr != MAP_FAILED, "cannot create file mapping on file", fname);
#else
#   error Select or add implementation for your platform
#endif

    string1024 temp;
    xr_sprintf(temp, sizeof temp, "%s:%s", A.path.c_str(), fname);

#ifdef FS_DEBUG
    register_file_mapping(ptr, sz, temp);
#endif // DEBUG

    size_t ptr_offs = desc.ptr - start;
    if (desc.size_real == desc.size_compressed)
    {
#if defined(__arm__)
        // Файл лежит в архиве с любого байта, а дробные числа 32-битный ARM читает лишь с адреса, кратного четырём
        // (карта путей уровня: SIGBUS). Такой файл копируется.
        if (ptr_offs & 3)
        {
            u8* copy = xr_alloc<u8>(desc.size_real);
            CopyMemory(copy, ptr + ptr_offs, desc.size_real);
            ::munmap(ptr, sz);
            R = xr_new<CTempReader>(copy, desc.size_real, 0);
            return;
        }
#endif
        R = xr_new<CPackReader>(ptr, ptr + ptr_offs, desc.size_real, sz);
#if defined(XR_PLATFORM_ANDROID)
        {
            std::scoped_lock guard(g_pack_lock);
            pack_live()[ptr] = fname;
        }
#endif
        return;
    }

    // Compressed
    u8* dest = xr_alloc<u8>(desc.size_real);
    rtc_decompress(dest, desc.size_real, ptr + ptr_offs, desc.size_compressed);
    R = xr_new<CTempReader>(dest, desc.size_real, 0);
#if defined(XR_PLATFORM_WINDOWS)
    UnmapViewOfFile(ptr);
#elif defined(XR_PLATFORM_POSIX)
    ::munmap(ptr, sz);
#else
#   error Select or add implementation for your platform
#endif

#ifdef FS_DEBUG
    unregister_file_mapping(ptr, sz);
#endif // DEBUG
}

void CLocatorAPI::file_from_archive(CStreamReader*& R, pcstr fname, const file& desc)
{
    archive& A = m_archives[desc.vfs];
    R_ASSERT2(desc.size_compressed == desc.size_real,
        make_string("cannot use stream reading for compressed data %s, do not compress data to be streamed", fname));

    R = xr_new<CStreamReader>();
#if defined(XR_PLATFORM_WINDOWS)
    R->construct(A.hSrcMap, desc.ptr, desc.size_compressed, A.size, BIG_FILE_READER_WINDOW_SIZE);
#elif defined(XR_PLATFORM_POSIX)
    R->construct(A.hSrcFile, desc.ptr, desc.size_compressed, A.size, BIG_FILE_READER_WINDOW_SIZE);
#else
#   error Select or add implementation for your platform
#endif
}

void CLocatorAPI::copy_file_to_build(IWriter* W, IReader* r) { W->w(r->pointer(), r->length()); }
void CLocatorAPI::copy_file_to_build(IWriter* W, CStreamReader* r)
{
    const size_t buffer_size = r->length();
    u8* buffer = xr_alloc<u8>(buffer_size);
    r->r(buffer, buffer_size);
    W->w(buffer, buffer_size);
    xr_free(buffer);
    r->seek(0);
}

template <typename T>
void CLocatorAPI::copy_file_to_build(T*& r, pcstr source_name)
{
    string_path cpy_name;
    string_path e_cpy_name;
    FS_Path* P;
    // if (!(source_name==strstr(source_name,(P=get_path("$server_root$"))->m_Path)||
    // source_name==strstr(source_name,(P=get_path("$server_data_root$"))->m_Path)))
    // return;

    string_path fs_root;
    update_path(fs_root, "$fs_root$", "");
    pcstr const position = strstr(source_name, fs_root);
    if (position == source_name)
        update_path(cpy_name, "$build_copy$", source_name + xr_strlen(fs_root));
    else
        update_path(cpy_name, "$build_copy$", source_name);

    IWriter* W = w_open(cpy_name);
    if (!W)
    {
        Log("!Can't build:", source_name);
        return;
    }

    copy_file_to_build(W, r);
    w_close(W);
    set_file_age(cpy_name, get_file_age(source_name));
    if (!m_Flags.is(flEBuildCopy))
        return;

    pcstr ext = strext(cpy_name);
    if (!ext)
        return;

    IReader* R = nullptr;
    if (0 == xr_strcmp(ext, ".dds"))
    {
        P = get_path("$game_textures$");
        update_path(e_cpy_name, "$textures$", source_name + xr_strlen(P->m_Path));
        // tga
        *strext(e_cpy_name) = 0;
        xr_strcat(e_cpy_name, ".tga");
        r_close(R = r_open(e_cpy_name));
        // thm
        *strext(e_cpy_name) = 0;
        xr_strcat(e_cpy_name, ".thm");
        r_close(R = r_open(e_cpy_name));
        return;
    }

    if (0 == xr_strcmp(ext, ".ogg"))
    {
        P = get_path("$game_sounds$");
        update_path(e_cpy_name, "$sounds$", source_name + xr_strlen(P->m_Path));
        // wav
        *strext(e_cpy_name) = 0;
        xr_strcat(e_cpy_name, ".wav");
        r_close(R = r_open(e_cpy_name));
        // thm
        *strext(e_cpy_name) = 0;
        xr_strcat(e_cpy_name, ".thm");
        r_close(R = r_open(e_cpy_name));
        return;
    }

    if (0 == xr_strcmp(ext, ".object"))
    {
        xr_strcpy(e_cpy_name, sizeof e_cpy_name, source_name);
        // object thm
        *strext(e_cpy_name) = 0;
        xr_strcat(e_cpy_name, ".thm");
        R = r_open(e_cpy_name);
        if (R)
            r_close(R);
    }
}

bool CLocatorAPI::check_for_file(pcstr path, pcstr _fname, string_path& fname, const file*& desc)
{
    check_pathes();

    // correct path
    xr_strcpy(fname, _fname);
    xr_fs_strlwr(fname);

    if (path && path[0])
        update_path(fname, path, fname);

    // Search entry
    file desc_f;
    desc_f.name = fname;
    files_it I = m_files.find(desc_f);
    if (I == m_files.end())
    {
        if (!exist(fname, FSType::External))
            return false;
        const file* extFile = RegisterExternal(fname);
        if (!extFile)
            return false;
        desc = extFile;
    }
    else
        desc = &*I;
    ++dwOpenCounter;
    return true;
}

template <typename T>
T* CLocatorAPI::r_open_impl(pcstr path, pcstr _fname)
{
    T* R = nullptr;
    string_path fname;
    const file* desc = nullptr;
    pcstr source_name = &fname[0];

    if (!check_for_file(path, _fname, fname, desc))
        return nullptr;
#if defined(XR_PLATFORM_POSIX)
    // Пустое имя файла даёт путь самой папки ("$game_config$" + "" -> "...\config\"): у скриптов ТЧ это бывает --
    // ini_file("") для торговли NPC без строки trade (Infinix Hot 40 Pro, 20.10: вылет FileDownload на
    // "gamedata\config\" сразу после загрузки сохранения). На Windows открыть папку нельзя, файл просто не
    // находится; здесь open() папку открывает, а чтение падает. Папка -- не файл: как будто его нет.
    if (const size_t len = xr_strlen(fname); len && (fname[len - 1] == '\\' || fname[len - 1] == '/'))
    {
        Msg("! FS: попытка открыть папку как файл: %s", fname);
        return nullptr;
    }
#endif

    // OK, analyse
    if (VFS_STANDARD_FILE == desc->vfs)
        file_from_cache(R, fname, sizeof fname, *desc, source_name);
    else
        file_from_archive(R, fname, *desc);

#ifdef DEBUG
    if (R && m_Flags.is(flBuildCopy | flReady))
        copy_file_to_build(R, source_name);
#endif // DEBUG

    if (m_Flags.test(flDumpFileActivity))
        _register_open_file(R, fname);

    return (R);
}

CStreamReader* CLocatorAPI::rs_open(pcstr path, pcstr _fname) { return r_open_impl<CStreamReader>(path, _fname); }
IReader* CLocatorAPI::r_open(pcstr path, pcstr _fname) { return r_open_impl<IReader>(path, _fname); }

#if defined(XR_PLATFORM_ANDROID)
bool CLocatorAPI::open_path(pcstr N, string_path& out)
{
    const file* desc = nullptr;
    if (!check_for_file(nullptr, N, out, desc) || !desc || desc->vfs != VFS_STANDARD_FILE)
        return false;
    if (!m_mod_redirect.empty())
    {
        const auto it = m_mod_redirect.find(desc->name);
        // Файл мода, который не открывается, заменяется файлом игры (при запуске файлы мода не проверяются).
        if (it != m_mod_redirect.end() && access(it->second.c_str(), R_OK) == 0)
            xr_strcpy(out, it->second.c_str());
    }
    convert_path_separators(out);
    return true;
}
#endif
void CLocatorAPI::r_close(IReader*& fs)
{
    if (m_Flags.test(flDumpFileActivity))
        _unregister_open_file(fs);

    xr_delete(fs);
}

void CLocatorAPI::r_close(CStreamReader*& fs)
{
    if (m_Flags.test(flDumpFileActivity))
        _unregister_open_file(fs);

    fs->close();
}

IWriter* CLocatorAPI::w_open(pcstr path, pcstr _fname)
{
    string_path fname;
    xr_strcpy(fname, _fname);
    xr_fs_strlwr(fname); //,".$");

    if (path && path[0])
        update_path(fname, path, fname);
    CFileWriter* W = xr_new<CFileWriter>(fname, false);
#ifdef _EDITOR
    if (!W->valid())
        xr_delete(W);
#endif
    return W;
}

IWriter* CLocatorAPI::w_open_ex(pcstr path, pcstr _fname)
{
    string_path fname;
    xr_strcpy(fname, _fname);
    xr_fs_strlwr(fname); //,".$");

    if (path && path[0])
        update_path(fname, path, fname);
    CFileWriter* W = xr_new<CFileWriter>(fname, true);
#ifdef _EDITOR
    if (!W->valid())
        xr_delete(W);
#endif
    return W;
}

void CLocatorAPI::w_close(IWriter*& S)
{
    if (S)
    {
        R_ASSERT(S->fName.size());
        string_path fname;
        xr_strcpy(fname, sizeof fname, S->fName.c_str());
        bool bReg = S->valid();
        xr_delete(S);

        if (bReg)
        {
#if defined(XR_PLATFORM_WINDOWS)
            struct _stat st;
            _stat(fname, &st);
            Register(fname, VFS_STANDARD_FILE, 0, 0, st.st_size, st.st_size, (u32)st.st_mtime);
#elif defined(XR_PLATFORM_POSIX)
            struct stat st;
            ::stat(fname, &st);
            Register(fname, VFS_STANDARD_FILE, 0, 0, st.st_size, st.st_size, (u32)st.st_mtime);
#else
#   error Select or add implementation for your platform
#endif
        }
    }
}

#if defined(XR_PLATFORM_ANDROID)
bool CLocatorAPI::android_mod_override(pcstr path, pcstr name, string_path& native)
{
    if (m_mod_redirect.empty())
        return false;
    update_path(native, path, name);
    const auto it = file_find_it(native);
    const auto red = it == m_files.end() ? m_mod_redirect.end() : m_mod_redirect.find(it->name);
    if (red == m_mod_redirect.end() || access(red->second.c_str(), R_OK) != 0)
        return false;
    convert_path_separators(native);
    return true;
}
#endif

CLocatorAPI::files_it CLocatorAPI::file_find_it(pcstr fname)
{
    check_pathes();

    return m_files.find(fname);
}

bool CLocatorAPI::dir_delete(pcstr initial, pcstr nm, bool remove_files)
{
    string_path fpath;
    if (initial && initial[0])
        update_path(fpath, initial, nm);
    else
        xr_strcpy(fpath, sizeof fpath, nm);

    files_set folders;
    files_it I;
    // remove files
    I = file_find_it(fpath);
    if (I != m_files.end())
    {
        size_t base_len = xr_strlen(fpath);
        for (; I != m_files.end();)
        {
            files_it cur_item = I;
            const file& entry = *cur_item;
            I = cur_item;
            ++I;
            if (0 != strncmp(entry.name, fpath, base_len))
                break; // end of list
            const char* end_symbol = entry.name + xr_strlen(entry.name) - 1;
            if (*end_symbol != _DELIMITER)
            {
                // const char* entry_begin = entry.name+base_len;
                if (!remove_files)
                    return false;
                xr_unlink(entry.name);
                m_files.erase(cur_item);
            }
            else
            {
                folders.insert(entry);
            }
        }
    }
    // remove folders
    files_set::reverse_iterator r_it = folders.rbegin();
    for (; r_it != folders.rend(); ++r_it)
    {
        const char* end_symbol = r_it->name + xr_strlen(r_it->name) - 1;
        if (*end_symbol == _DELIMITER)
        {
            _rmdir(r_it->name);
            m_files.erase(*r_it);
        }
    }
    return true;
}

void CLocatorAPI::file_delete(pcstr path, pcstr nm)
{
    string_path fname;
    if (path && path[0])
        update_path(fname, path, nm);
    else
        xr_strcpy(fname, sizeof fname, nm);

    const files_it I = file_find_it(fname);
    if (I != m_files.end())
    {
        // remove file
        xr_unlink(I->name);
        auto str = pstr(I->name);
        m_files.erase(I);
        xr_free(str);
    }
}

void CLocatorAPI::file_copy(pcstr src, pcstr dest)
{
    if (exist(src))
    {
        IReader* S = r_open(src);
        if (S)
        {
            IWriter* D = w_open(dest);
            if (D)
            {
                D->w(S->pointer(), S->length());
                w_close(D);
            }
            r_close(S);
        }
    }
}

void CLocatorAPI::file_rename(pcstr src, pcstr dest, bool overwrite)
{
    files_it S = file_find_it(src);
    if (S != m_files.end())
    {
        files_it D = file_find_it(dest);
        if (D != m_files.end())
        {
            if (!overwrite)
                return;
            xr_unlink(D->name);
            auto str = pstr(D->name);
            m_files.erase(D);
            xr_free(str);
        }

        file new_desc = *S;
        // remove existing item
        auto str = pstr(S->name);
        m_files.erase(S);
        xr_free(str);
        // insert updated item
        new_desc.name = xr_fs_strlwr(xr_strdup(dest));
        m_files.insert(new_desc);

        // physically rename file
        VerifyPath(dest);
        pstr conv_dest = xr_strdup(dest);
        convert_path_separators(conv_dest);
        rename(src, conv_dest);
        xr_free(conv_dest);
    }
}

int CLocatorAPI::file_length(pcstr src)
{
    files_it it = file_find_it(src);
    if (it != m_files.end())
        return it->size_real;
    struct stat buffer;
    if (stat(src, &buffer) != -1)
        return buffer.st_size;
    return -1;
}

bool CLocatorAPI::path_exist(pcstr path)
{
    return m_paths.find(path) != m_paths.end();
}

FS_Path* CLocatorAPI::append_path(pcstr path_alias, pcstr root, pcstr add, bool recursive)
{
    VERIFY(root /**&&root[0]**/);
    VERIFY(false == path_exist(path_alias));
    FS_Path* P = xr_new<FS_Path>(root, add, nullptr, nullptr, 0);
    bNoRecurse = !recursive;
    Recurse(P->m_Path);
    m_paths.emplace(xr_strdup(path_alias), P);
    return P;
}

FS_Path* CLocatorAPI::get_path(pcstr path)
{
    const auto P = m_paths.find(path);
    R_ASSERT2(P != m_paths.end(), path);
    return P->second;
}

bool CLocatorAPI::get_path(pcstr path, FS_Path** outPath)
{
    const auto P = m_paths.find(path);

    if (P != m_paths.end())
    {
        if (outPath)
            *outPath = P->second;
        return true;
    }

    return false;
}

pcstr CLocatorAPI::update_path(string_path& dest, pcstr initial, pcstr src, bool crashOnNotFound /*= true*/)
{
    FS_Path* path;
    if (!get_path(initial, &path))
    {
        R_ASSERT3(!crashOnNotFound, "Failed to find FS path", initial);
        return nullptr;
    }

    return path->_update(dest, src);
}
/*
void CLocatorAPI::update_path(xr_string& dest, pcstr initial, pcstr src)
{
    return get_path(initial)->_update(dest,src);
}
}*/

u32 CLocatorAPI::get_file_age(pcstr nm)
{
    check_pathes();

    files_it I = file_find_it(nm);
    return I != m_files.end() ? I->modif : u32(-1);
}

void CLocatorAPI::set_file_age(pcstr nm, u32 age)
{
    check_pathes();

    // set file
    _utimbuf tm;
    tm.actime = age;
    tm.modtime = age;
    int res = _utime(nm, &tm);
    if (0 != res)
    {
        string1024 error;
        xr_strerror(errno, error, sizeof(error));
        Msg("! Can't set file age: '%s'. Error: '%s'", nm, error);
    }
    else
    {
        // update record
        files_it I = file_find_it(nm);
        if (I != m_files.end())
        {
            file& F = (file&)*I;
            F.modif = age;
        }
    }
}

void CLocatorAPI::rescan_path(pcstr full_path, bool bRecurse)
{
    file desc;
    desc.name = full_path;
    files_it I = m_files.lower_bound(desc);
    if (I == m_files.end())
        return;

    size_t base_len = xr_strlen(full_path);
    for (; I != m_files.end();)
    {
        files_it cur_item = I;
        const file& entry = *cur_item;
        I = cur_item;
        ++I;
        if (0 != strncmp(entry.name, full_path, base_len))
            break; // end of list
        if (entry.vfs != VFS_STANDARD_FILE)
            continue;
        pcstr entry_begin = entry.name + base_len;
        if (!bRecurse && strchr(entry_begin, _DELIMITER))
            continue;
        // erase item
        auto str = pstr(cur_item->name);
        m_files.erase(cur_item);
        xr_free(str);
    }
    bNoRecurse = !bRecurse;
    Recurse(full_path);
}

void CLocatorAPI::rescan_pathes()
{
    m_Flags.set(flNeedRescan, false);
    for (const auto& it : m_paths)
    {
        FS_Path* P = it.second;
        if (P->m_Flags.is(FS_Path::flNeedRescan))
        {
            rescan_path(P->m_Path, P->m_Flags.is(FS_Path::flRecurse));
            P->m_Flags.set(FS_Path::flNeedRescan, false);
        }
    }
}

void CLocatorAPI::lock_rescan() { m_iLockRescan++; }
void CLocatorAPI::unlock_rescan()
{
    m_iLockRescan--;
    VERIFY(m_iLockRescan >= 0);
    if (0 == m_iLockRescan && m_Flags.is(flNeedRescan))
        rescan_pathes();
}

void CLocatorAPI::check_pathes()
{
    if (m_Flags.is(flNeedRescan) && 0 == m_iLockRescan)
    {
        lock_rescan();
        rescan_pathes();
        unlock_rescan();
    }
}

bool CLocatorAPI::can_write_to_folder(pcstr path)
{
    if (path && path[0])
    {
        string_path temp;
        pcstr fn = "$!#%TEMP%#!$.$$$";
        strconcat(sizeof temp, temp, path, path[xr_strlen(path) - 1] != _DELIMITER ? DELIMITER : "", fn);
        FILE* hf = fopen(temp, "wb");
        if (hf == nullptr)
            return false;
        fclose(hf);
        xr_unlink(temp);
        return true;
    }
    return false;
}

bool CLocatorAPI::can_write_to_alias(pcstr path)
{
    string_path temp;
    update_path(temp, path, "");
    return can_write_to_folder(temp);
}

bool CLocatorAPI::can_modify_file(pcstr fname)
{
    FILE* hf = fopen(fname, "r+b");
    if (hf)
    {
        fclose(hf);
        return true;
    }
    else
    {
        return false;
    }
}

bool CLocatorAPI::can_modify_file(pcstr path, pcstr name)
{
    string_path temp;
    update_path(temp, path, name);
    return can_modify_file(temp);
}

CLocatorAPI::archive_file_header::archive_file_header(IReader& reader)
{
    size = reader.r_u16();
    size_real = reader.r_u32();
    size_compr = reader.r_u32();
    crc = reader.r_u32();

    const size_t name_length = size - ELEMENTS_SIZE;
    VERIFY(name_length < sizeof(name));

    reader.r(&name, name_length);
    name[name_length] = 0;

    ptr = reader.r_u32();
}

CLocatorAPI::archive_file_header::archive_file_header(IWriter& writer,
    pcstr file_name, u32 real_size, u32 compressed_size, u32 crc_sum, u32 pointer
)
    : size_real(real_size),
      size_compr(compressed_size),
      crc(crc_sum),
      ptr(pointer)
{
    const size_t file_name_size = (xr_strlen(file_name) + 0) * sizeof(char);
    const size_t buffer_size = file_name_size + ELEMENTS_SIZE;
    VERIFY(buffer_size <= size_t(u16(-1)));
    size = u16(buffer_size);

    writer.w_u16(size);
    writer.w_u32(size_real);
    writer.w_u32(size_compr);
    writer.w_u32(crc);

    writer.w(file_name, file_name_size);
    xr_strcpy(name, file_name);

    writer.w_u32(ptr);
}
