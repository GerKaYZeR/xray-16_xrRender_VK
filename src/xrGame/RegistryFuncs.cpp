#include "StdAfx.h"
#include "RegistryFuncs.h"
#include "xrGameSpy/xrGameSpy_MainDefs.h"

#define REGISTRY_BASE HKEY_LOCAL_MACHINE

bool ReadRegistryValue(LPCSTR rKeyName, DWORD rKeyType, void* value)
{
#ifdef XR_PLATFORM_WINDOWS
    HKEY hKey = 0;
    long res = RegOpenKeyEx(REGISTRY_BASE, REGISTRY_PATH, 0, KEY_READ, &hKey);

    if (res != ERROR_SUCCESS)
    {
        Msg("! Unable to find %s in registry", REGISTRY_PATH);
        return false;
    }

    if (!hKey)
    {
        Msg("! Unable to find %s entry in registry", REGISTRY_PATH);
        return false;
    }

    string64 rBuf;
    DWORD KeyValueSize = 0;
    switch (rKeyType)
    {
    case REG_DWORD: { KeyValueSize = 4;
    }
    break;
    case REG_SZ: { KeyValueSize = 64;
    }
    break;
    default:
    {
        Msg("! Unknown registry data type.");
        return false;
    }
    break;
    };

    res = RegQueryValueEx(hKey, rKeyName, NULL, &rKeyType, (LPBYTE)rBuf, &KeyValueSize);
    if (hKey != 0)
        RegCloseKey(hKey);

    if (res != ERROR_SUCCESS)
    {
        Msg("! Unable to find %s entry in registry", rKeyName);
        return false;
    }

    memcpy(value, rBuf, KeyValueSize);
    return true;
#else
    return true;
#endif
};

bool WriteRegistryValue(LPCSTR rKeyName, DWORD rKeyType, const void* value)
{
#ifdef XR_PLATFORM_WINDOWS
    HKEY hKey = nullptr;

    long res = RegOpenKeyEx(REGISTRY_BASE, REGISTRY_PATH, 0, KEY_WRITE, &hKey);

    if (res != ERROR_SUCCESS)
    {
        Msg("! Unable to find %s in registry", REGISTRY_PATH);
        return false;
    }

    if (!hKey)
    {
        Msg("! Unable to find %s entry in registry", REGISTRY_PATH);
        return false;
    }

    u32 KeyValueSize = 0;
    switch (rKeyType)
    {
    case REG_DWORD: { KeyValueSize = 4;
    }
    break;
    case REG_SZ: { KeyValueSize = 64;
    }
    break;
    default:
    {
        Msg("! Unknown registry data type.");
        RegCloseKey(hKey);
        return false;
    }
    break;
    };

    res = RegSetValueEx(hKey, rKeyName, NULL, rKeyType, (LPBYTE)value, KeyValueSize);

    RegCloseKey(hKey);
    return true;
#else
    return true;
#endif
};

#if defined(XR_PLATFORM_ANDROID)
// Реестра на Android нет. Прежде чтение возвращало «успех», ничего не записав,
// и имя игрока в сетевой игре показывало мусор из стека, а введённое имя
// не сохранялось. Строки лежат в mp_registry.txt рядом с user.ltx, по строке
// «ключ=значение». Пишется обычным fopen: через FS файл не создавался
// (Permission denied), а CInifile к тому же валил игру, если FS помнил
// файл, которого нет на диске.
namespace
{
void android_registry_path(string_path& path)
{
    FS.update_path(path, "$app_data_root$", "mp_registry.txt");
    for (char* c = path; *c; ++c)
        if (*c == '\\')
            *c = '/';
}

xr_map<xr_string, xr_string> android_registry_read()
{
    xr_map<xr_string, xr_string> values;
    string_path path;
    android_registry_path(path);
    FILE* f = fopen(path, "rb");
    if (!f)
        return values;
    char line[512];
    while (fgets(line, sizeof line, f))
    {
        char* eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        char* value = eq + 1;
        value[strcspn(value, "\r\n")] = 0;
        values[line] = value;
    }
    fclose(f);
    return values;
}
} // namespace
#endif

bool ReadRegistry_StrValue(LPCSTR rKeyName, char* value)
{
#ifdef XR_PLATFORM_WINDOWS
    return ReadRegistryValue(rKeyName, REG_SZ, value);
#elif defined(XR_PLATFORM_ANDROID)
    value[0] = 0;
    const auto values = android_registry_read();
    const auto it = values.find(rKeyName);
    if (it == values.end())
        return false;
    xr_strcpy(value, 64, it->second.c_str());
    return true;
#else
    return true;
#endif
}
void WriteRegistry_StrValue(LPCSTR rKeyName, const char* value)
{
#ifdef XR_PLATFORM_WINDOWS
    WriteRegistryValue(rKeyName, REG_SZ, value);
#elif defined(XR_PLATFORM_ANDROID)
    auto values = android_registry_read();
    values[rKeyName] = value;
    string_path path;
    android_registry_path(path);
    FILE* f = fopen(path, "wb");
    if (!f)
    {
        Msg("! mp_registry.txt: не записать %s (%s)", path, strerror(errno));
        return;
    }
    for (const auto& [key, val] : values)
        fprintf(f, "%s=%s\n", key.c_str(), val.c_str());
    fclose(f);
#endif
}
void ReadRegistry_DWValue(LPCSTR rKeyName, DWORD& value)
{
#ifdef XR_PLATFORM_WINDOWS
    ReadRegistryValue(rKeyName, REG_DWORD, &value);
#endif
}
void WriteRegistry_DWValue(LPCSTR rKeyName, const DWORD& value)
{
#ifdef XR_PLATFORM_WINDOWS
    WriteRegistryValue(rKeyName, REG_DWORD, &value);
#endif
}
u32 ReadRegistry_BinaryValue(LPCSTR rKeyName, u8* buffer_dest, u32 const buffer_size)
{
#ifdef XR_PLATFORM_WINDOWS
    HKEY hKey = 0;
    long res = RegOpenKeyEx(REGISTRY_BASE, REGISTRY_PATH, 0, KEY_READ, &hKey);

    if (res != ERROR_SUCCESS)
    {
        Msg("! Unable to find %s in registry", REGISTRY_PATH);
        return 0;
    }
    if (!hKey)
    {
        Msg("! Unable to find %s entry in registry", REGISTRY_PATH);
        return 0;
    }

    DWORD value_type = REG_BINARY;
    DWORD tmp_buffer_size = buffer_size;

    res = RegQueryValueEx(hKey, rKeyName, NULL, &value_type, buffer_dest, &tmp_buffer_size);

    if (res != ERROR_SUCCESS)
    {
        Msg("! Unable to find %s entry in registry", rKeyName);
        return 0;
    }

    return static_cast<u32>(tmp_buffer_size);
#else
    return u32(0);
#endif
}

void WriteRegistry_BinaryValue(LPCSTR rKeyName, u8 const* buffer_src, u32 const buffer_size)
{
#ifdef XR_PLATFORM_WINDOWS
    HKEY hKey;

    long res = RegOpenKeyEx(REGISTRY_BASE, REGISTRY_PATH, 0, KEY_WRITE, &hKey);

    if (res != ERROR_SUCCESS)
    {
        Msg("! Unable to find %s in registry", REGISTRY_PATH);
        return;
    }

    if (!hKey)
    {
        Msg("! Unable to find %s entry in registry", REGISTRY_PATH);
        return;
    }

    res = RegSetValueEx(hKey, rKeyName, NULL, REG_BINARY, buffer_src, buffer_size);

    RegCloseKey(hKey);
#endif
}
