#include "stdafx.h"
#pragma hdrstop

#include "LocatorAPI_defs.h"

#if defined(XR_PLATFORM_WINDOWS)
#include <io.h>
#include <direct.h>
#include <sys/stat.h>
#endif
#include <fcntl.h>

//////////////////////////////////////////////////////////////////////
// FS_File
//////////////////////////////////////////////////////////////////////
FS_File::FS_File(const xr_string& nm, long sz, time_t modif, unsigned attr) { set(nm, sz, modif, attr); }
FS_File::FS_File(const xr_string& nm) { set(nm, 0, 0, 0); }
FS_File::FS_File(const _FINDDATA_T& f) { set(f.name, f.size, f.time_write, (f.attrib & _A_SUBDIR) ? flSubDir : 0); }
FS_File::FS_File(const xr_string& nm, const _FINDDATA_T& f)
{
    set(nm, f.size, f.time_write, (f.attrib & _A_SUBDIR) ? flSubDir : 0);
}

void FS_File::set(const xr_string& nm, long sz, time_t modif, unsigned attr)
{
    name = nm;
    xr_fs_strlwr(name);
    size = sz;
    time_write = modif;
    attrib = attr;
}

//////////////////////////////////////////////////////////////////////
// FS_Path
//////////////////////////////////////////////////////////////////////
FS_Path::FS_Path(pcstr _Root, pcstr _Add, pcstr _DefExt, pcstr _FilterCaption, u32 flags)
{
    // VERIFY (_Root&&_Root[0]);
    string_path temp;
    xr_strcpy(temp, sizeof(temp), _Root);
    if (_Add)
        xr_strcat(temp, _Add);
    if (temp[0] && temp[xr_strlen(temp) - 1] != _DELIMITER && temp[xr_strlen(temp) - 1] != '/')
        xr_strcat(temp, DELIMITER);
    restore_path_separators(temp);
    m_Path = xr_fs_strlwr(xr_strdup(temp));
    m_DefExt = _DefExt ? xr_fs_strlwr(xr_strdup(_DefExt)) : 0;
    m_FilterCaption = _FilterCaption ? xr_fs_strlwr(xr_strdup(_FilterCaption)) : 0;
    m_Add = _Add ? xr_fs_strlwr(xr_strdup(_Add)) : 0;
    m_Root = _Root ? xr_fs_strlwr(xr_strdup(_Root)) : 0;
    m_Flags.assign(flags);
#ifdef _EDITOR
    // Editor(s)/User(s) wants pathes already created in "real" file system :)
    VerifyPath(m_Path);
#endif
}

FS_Path::~FS_Path()
{
    xr_free(m_Root);
    xr_free(m_Path);
    xr_free(m_Add);
    xr_free(m_DefExt);
    xr_free(m_FilterCaption);
}

void FS_Path::_set(pcstr add)
{
    // m_Add
    R_ASSERT(add);
    xr_free(m_Add);
    m_Add = xr_fs_strlwr(xr_strdup(add));

    // m_Path
    string_path temp;
    strconcat(sizeof(temp), temp, m_Root, m_Add);
    if (temp[xr_strlen(temp) - 1] != _DELIMITER)
        xr_strcat(temp, DELIMITER);
    xr_free(m_Path);
    m_Path = xr_fs_strlwr(xr_strdup(temp));
}

void FS_Path::_set_root(pcstr root)
{
    string_path temp;
    xr_strcpy(temp, root);
    if (*temp && temp[xr_strlen(temp) - 1] != _DELIMITER)
        xr_strcat(temp, DELIMITER);
    xr_free(m_Root);
    m_Root = xr_fs_strlwr(xr_strdup(temp));

    // m_Path
    strconcat(sizeof(temp), temp, m_Root, m_Add ? m_Add : "");
    if (*temp && temp[xr_strlen(temp) - 1] != _DELIMITER)
        xr_strcat(temp, DELIMITER);
    xr_free(m_Path);
    m_Path = xr_fs_strlwr(xr_strdup(temp));
}

pcstr FS_Path::_update(string_path& dest, pcstr src) const
{
    R_ASSERT(dest);
    R_ASSERT(src);
    string_path temp;
    xr_strcpy(temp, sizeof(temp), src);

#if !defined(XR_PLATFORM_WINDOWS) // XXX: replace with runtime check for case-sensitivity
    string_path fullPath;
    strconcat(fullPath, m_Path, temp);
    // Сначала реестр в памяти: проверка настоящей файловой системы (stat) на общей памяти Android стоит
    // десятки микросекунд, и раньше она шла перед каждым разбором пути.
    if (FS.exist(fullPath, FSType::Virtual))
    {
        xr_strcpy(dest, fullPath);
        return dest;
    }
#if defined(XR_PLATFORM_ANDROID)
    // Реестр игровых данных полон (замер на загрузке уровня: ни одного файла из gamedata, который нашёлся бы
    // только на диске, и около двадцати тысяч промахов с лишним stat -- пробы несуществующих вариантов звуков и
    // текстур). Диск дополнительно проверяется только вне gamedata: сохранения, журналы, пользовательские файлы.
    static FS_Path* game_data = nullptr;
    if (!game_data)
        FS.get_path("$game_data$", &game_data);
    const bool in_game_data = game_data && game_data->m_Path &&
        0 == strncmp(fullPath, game_data->m_Path, xr_strlen(game_data->m_Path));
    if (!in_game_data && FS.exist(fullPath, FSType::External))
#else
    if (FS.exist(fullPath, FSType::External))
#endif
    {
        xr_strcpy(dest, fullPath);
        return dest;
    }
#endif

#if defined(XR_PLATFORM_ANDROID)
    // Имена сохранений -- как их назвали (в списке «POCO Pad M1 - quicksave», а
    // не «poco pad m1 - quicksave»); остальные пути, как прежде, -- в нижнем
    // регистре (решение пользователя 2.10).
    if (this == FS.get_path("$game_saves$"))
    {
        strconcat(sizeof(dest), dest, m_Path, temp);
        if (!FS.exist(dest, FSType::Virtual) && !FS.exist(dest, FSType::External))
        {
            // Сохранения, сделанные раньше, лежат в нижнем регистре.
            string_path lowered;
            xr_strcpy(lowered, temp);
            xr_strlwr(lowered);
            string_path lowered_full;
            strconcat(sizeof(lowered_full), lowered_full, m_Path, lowered);
            if (FS.exist(lowered_full, FSType::Virtual) || FS.exist(lowered_full, FSType::External))
                xr_strcpy(dest, lowered_full);
            else if (pcstr real = FS.find_nocase(dest))
                xr_strcpy(dest, real); // имя в другом регистре («Последнее сохранение»)
        }
        return dest;
    }
#endif
    xr_strlwr(temp);
    strconcat(sizeof(dest), dest, m_Path, temp);
    return xr_fs_strlwr(dest);
}
/*
void FS_Path::_update(xr_string& dest, pcstr src)const
{
R_ASSERT(src);
dest = xr_string(m_Path)+src;
xr_strlwr (dest);
}*/
void FS_Path::rescan_path_cb()
{
    m_Flags.set(flNeedRescan, TRUE);
    FS.m_Flags.set(CLocatorAPI::flNeedRescan, TRUE);
}

bool XRCORE_API PatternMatch(pcstr s, pcstr mask)
{
    pcstr cp = 0;
    pcstr mp = 0;
    for (; *s && *mask != '*'; mask++, s++)
        if (*mask != *s && *mask != '?')
            return false;
    for (;;)
    {
        if (!*s)
        {
            while (*mask == '*')
                mask++;
            return !*mask;
        }
        if (*mask == '*')
        {
            if (!*++mask)
                return true;
            mp = mask;
            cp = s + 1;
            continue;
        }
        if (*mask == *s || *mask == '?')
        {
            mask++, s++;
            continue;
        }
        mask = mp;
        s = cp++;
    }
}
