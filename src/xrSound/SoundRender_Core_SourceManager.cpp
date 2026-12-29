#include "stdafx.h"

#include "SoundRender_Core.h"
#include "SoundRender_Source.h"

CSoundRender_Source* CSoundRender_Core::i_create_source(pcstr name)
{
    // Search
    string256 id;
    xr_strcpy(id, name);
    xr_strlwr(id);
    sound_name_strip(id);

    {
        ScopeLock scope(&s_sources_lock);
        const auto it = s_sources.find(id);
        if (it != s_sources.end())
        {
            return it->second;
        }
    }

    // Load a _new one
    CSoundRender_Source source;
    // Имена файлов на Android и Linux различают регистр: у чужой музыки в них бывают заглавные буквы.
    string_path given;
    xr_strcpy(given, name);
    sound_name_strip(given);
    string_path found;
    const bool as_given = 0 != xr_strcmp(given, id) && !sound_file_find(found, id) && sound_file_find(found, given);
    if (source.load(as_given ? given : id))
    {
        ScopeLock scope(&s_sources_lock);
        CSoundRender_Source* S = xr_new<CSoundRender_Source>(std::move(source));
        s_sources.emplace(id, S);
        return S;
    }

    return nullptr;
}

void CSoundRender_Core::i_destroy_source(CSoundRender_Source* S)
{
    // No actual destroy at all
}
