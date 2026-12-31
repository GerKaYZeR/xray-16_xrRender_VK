#include "stdafx.h"
#include "FileCRC32.h"

void getFileCrc32(IReader* F, pcstr filePath, u32& outCrc, bool parseIncludes)
{
    outCrc = crc32(F->pointer(), F->length(), outCrc);
    string4096 str;
    if (parseIncludes)
    {
        while (!F->eof())
        {
            F->r_string(str, sizeof str);
            _Trim(str);
            if (str[0] && _Trim(str)[0] == '#' && strstr(str, "#include")) // handle includes
            {
                string_path inc_name;
                R_ASSERT(filePath && filePath[0]);
                if (_GetItem(str, 1, inc_name, '"'))
                {
                    xr_strlwr(inc_name);
                    string_path fn;
                    strconcat(sizeof fn, fn, filePath, inc_name);
                    IReader* I = FS.r_open(fn);
                    // Сборка шейдера ищет вложения от корня папки шейдеров, а сюда пришла папка самого файла.
                    for (xr_string dir = filePath; !I && dir.size() > 1;)
                    {
                        const size_t slash = dir.find_last_of("\\/", dir.size() - 2);
                        if (slash == xr_string::npos)
                            break;
                        dir.resize(slash + 1);
                        strconcat(sizeof fn, fn, dir.c_str(), inc_name);
                        I = FS.r_open(fn);
                    }
                    R_ASSERT3(I, "Can't find include file:", inc_name);
                    const xr_string inc_path = EFS_Utils::ExtractFilePath(fn);
                    addFileCrc32(I, inc_path.c_str(), outCrc, true);
                    FS.r_close(I);
                }
            }
        }
    }
}

void addFileCrc32(IReader* F, pcstr filePath, u32& outCrc, bool parseIncludes)
{
    u32 fileCrc = 0;
    getFileCrc32(F, filePath, fileCrc, parseIncludes);
    outCrc += fileCrc;
}
