////////////////////////////////////////////////////////////////////////////
//	Module 		: saved_game_wrapper.cpp
//	Created 	: 21.02.2006
//  Modified 	: 21.02.2006
//	Author		: Dmitriy Iassenev
//	Description : saved game wrapper class
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "saved_game_wrapper.h"
#include "legacy_save.h"
#include "alife_time_manager.h"
#include "alife_object_registry.h"
#include "xrServer_Objects_ALife_Monsters.h"
#include "ai_space.h"
#include "xrAICore/Navigation/game_graph.h"
#include "alife_simulator_header.h"
#include "alife_simulator.h"
#include "alife_spawn_registry.h"

extern LPCSTR alife_section;

pcstr CSavedGameWrapper::saved_game_full_name(pcstr saved_game_name, string_path& result, pcstr extension)
{
    string_path temp;
    strconcat(sizeof(temp), temp, saved_game_name, extension);
    FS.update_path(result, "$game_saves$", temp);
    return (result);
}

void alife_finish_pending_save();

bool CSavedGameWrapper::saved_game_exist(LPCSTR saved_game_name)
{
    alife_finish_pending_save();
    string_path file_name;
    if (FS.exist(saved_game_full_name(saved_game_name, file_name, SAVE_EXTENSION)))
        return true;
    return FS.exist(saved_game_full_name(saved_game_name, file_name, SAVE_EXTENSION_LEGACY));
}

bool CSavedGameWrapper::valid_saved_game(IReader& stream)
{
    if (stream.length() < 8)
        return (false);

    if (stream.r_u32() != u32(-1))
        return (false);

    if (stream.r_u32() < legacy_save::min_alife_version())
        return (false);

    return (true);
}

#if defined(XR_PLATFORM_ANDROID)
#include "alife_spawn_registry_header.h"
// Сохранение, сделанное с другим game.spawn (другая версия данных или мод), раньше доходило до «Saved game doesn't
// correspond to the spawn : DELETE SAVED GAME!» посреди создания уровня -- R_ASSERT и вылет (Poco X4 GT, 5.11, ТЧ).
// Сверяем GUID заранее, пока игра ещё не выгружена: загрузка просто не начинается.
static bool android_save_spawn_matches(pcstr file_name)
{
    IReader* stream = FS.r_open(file_name);
    if (!stream)
        return true;
    bool ok = true;
    void* data = nullptr;
    do
    {
        if (stream->length() < 12 || stream->r_u32() != u32(-1))
            break;
        stream->r_u32();
        const u32 count = stream->r_u32();
        constexpr u32 MAX_SAVE_BYTES = 512u * 1024u * 1024u;
        if (count < 64 || count > MAX_SAVE_BYTES || stream->length() <= 3 * sizeof(u32))
            break;
        data = xr_malloc(count);
        if (rtc_decompress(data, count, stream->pointer(), stream->length() - 3 * sizeof(u32)) != count)
            break;
        IReader reader(data, count);
        IReader* chunk = reader.open_chunk(SPAWN_CHUNK_DATA);
        if (!chunk)
            break;
        string_path spawn_name{};
        xrGUID guid{};
        bool have = false;
        if (IReader* sub = chunk->open_chunk(0))
        {
            sub->r_stringZ(spawn_name, sizeof(spawn_name));
            sub->r(&guid, sizeof(guid));
            sub->close();
            have = true;
        }
        chunk->close();
        string_path spawn_path;
        if (!have || !FS.exist(spawn_path, "$game_spawn$", spawn_name, ".spawn"))
            break;
        if (IReader* spawn = FS.r_open(spawn_path))
        {
            if (IReader* h = spawn->open_chunk(0))
            {
                CALifeSpawnHeader header;
                header.load(*h);
                h->close();
                if (!(header.guid() == guid))
                {
                    Msg("! Сохранение сделано с другим game.spawn (%s), чем в игре: [%s]", spawn_name, file_name);
                    ok = false;
                }
            }
            FS.r_close(spawn);
        }
    } while (false);
    if (data)
        xr_free(data);
    FS.r_close(stream);
    return ok;
}
#endif


bool CSavedGameWrapper::valid_saved_game(LPCSTR saved_game_name)
{
    string_path file_name;
    if (!FS.exist(saved_game_full_name(saved_game_name, file_name, SAVE_EXTENSION)))
        if (!FS.exist(saved_game_full_name(saved_game_name, file_name, SAVE_EXTENSION_LEGACY)))
            return false;

    IReader* stream = FS.r_open(file_name);
    if (!stream)
    {
        // Файл есть в списке, но не открывается (права, имя файла): раньше SIGSEGV по адресу 0x20 при запуске игры
        // (Xiaomi 23043RP34G, 18.11, список сохранений в главном меню). Сохранение считается недоступным.
        Msg("! Сохранение не открывается: сохранение [%s]", file_name);
        return false;
    }
    bool result = valid_saved_game(*stream);
    FS.r_close(stream);
#if defined(XR_PLATFORM_ANDROID)
    if (result)
        result = android_save_spawn_matches(file_name);
#endif
    return (result);
}

CSavedGameWrapper::CSavedGameWrapper(LPCSTR saved_game_name)
{
    string_path file_name;
    saved_game_full_name(saved_game_name, file_name, SAVE_EXTENSION);
    if (!FS.exist(file_name))
        saved_game_full_name(saved_game_name, file_name, SAVE_EXTENSION_LEGACY);

    R_ASSERT3(FS.exist(file_name), "There is no saved game ", saved_game_name);

    IReader* stream = FS.r_open(file_name);
    if (!stream)
    {
        Msg("! Сохранение не открывается: заголовок [%s]", file_name);
        CALifeTimeManager time_manager(alife_section);
        m_game_time = time_manager.game_time();
        m_actor_health = 1.f;
        m_level_id = _LEVEL_ID(-1);
        m_level_name = "";
        return;
    }
    if (!valid_saved_game(*stream))
    {
        FS.r_close(stream);
        CALifeTimeManager time_manager(alife_section);
        m_game_time = time_manager.game_time();
        m_actor_health = 1.f;
        m_level_id = _LEVEL_ID(-1);
        m_level_name = "";
        return;
    }

    u32 source_count = stream->r_u32();
#if defined(XR_PLATFORM_ANDROID)
    // Список сохранений читает заголовок каждого файла: оборванный или испорченный файл не должен ронять меню.
    constexpr u32 MAX_SAVE_BYTES = 512u * 1024u * 1024u;
    if (stream->length() <= 3 * sizeof(u32) || source_count < 64 || source_count > MAX_SAVE_BYTES)
    {
        FS.r_close(stream);
        CALifeTimeManager time_manager(alife_section);
        m_game_time = time_manager.game_time();
        m_actor_health = 1.f;
        m_level_id = _LEVEL_ID(-1);
        m_level_name = "";
        return;
    }
    void* source_data = xr_malloc(source_count);
    bool readable =
        rtc_decompress(source_data, source_count, stream->pointer(), stream->length() - 3 * sizeof(u32)) == source_count;
    if (readable)
    {
        IReader probe(source_data, source_count);
        readable = probe.find_chunk(OBJECT_CHUNK_DATA) && probe.r_u32() > 0;
    }
    if (!readable)
    {
        xr_free(source_data);
        FS.r_close(stream);
        CALifeTimeManager time_manager(alife_section);
        m_game_time = time_manager.game_time();
        m_actor_health = 1.f;
        m_level_id = _LEVEL_ID(-1);
        m_level_name = "";
        return;
    }
#else
    void* source_data = xr_malloc(source_count);
    rtc_decompress(source_data, source_count, stream->pointer(), stream->length() - 3 * sizeof(u32));
#endif
    FS.r_close(stream);

    IReader reader(source_data, source_count);

    {
        CALifeTimeManager time_manager(alife_section);
        time_manager.load(reader);
        m_game_time = time_manager.game_time();
    }

    {
        R_ASSERT2(reader.find_chunk(OBJECT_CHUNK_DATA), "Can't find chunk OBJECT_CHUNK_DATA!");
        [[maybe_unused]] u32 count = reader.r_u32();
        VERIFY(count > 0);
        CSE_ALifeDynamicObject* object = CALifeObjectRegistry::get_object(reader);
        VERIFY(object->ID == 0);
        CSE_ALifeCreatureActor* actor = smart_cast<CSE_ALifeCreatureActor*>(object);
        VERIFY(actor);

        m_actor_health = actor->get_health();

        IReader* chunk = reader.open_chunk(SPAWN_CHUNK_DATA);
        R_ASSERT2(chunk, "Spawn version mismatch - REBUILD SPAWN!");

        string_path spawn_file_name;
        {
            IReader* sub_chunk = chunk->open_chunk(0);
            if (!sub_chunk)
            {
                chunk->close();
                F_entity_Destroy(object);
                m_level_id = _LEVEL_ID(-1);
                m_level_name = "";
                return;
            }
            sub_chunk->r_stringZ(spawn_file_name, sizeof(spawn_file_name));
            sub_chunk->close();
        }

        chunk->close();

        if (!FS.exist(file_name, "$game_spawn$", spawn_file_name, ".spawn"))
        {
            F_entity_Destroy(object);
            m_level_id = _LEVEL_ID(-1);
            m_level_name = "";
            return;
        }

        IReader* spawn = NULL;
        bool b_destroy_spawn = true;
        if (ai().get_alife() && ai().alife().spawns().get_spawn_name() == spawn_file_name)
        {
            spawn = ai().alife().spawns().get_spawn_file();
            b_destroy_spawn = false;
        }
        else
            spawn = FS.r_open(file_name);

        if (!spawn)
        {
            F_entity_Destroy(object);
            m_level_id = _LEVEL_ID(-1);
            m_level_name = "";
            return;
        }

        chunk = spawn->open_chunk(4);
        if (!chunk) // Shadow of Chernobyl
        {
            string_path graph_path;
            FS.update_path(graph_path, "$game_data$", GRAPH_NAME);
            chunk = FS.r_open(graph_path);
        }

        if (!chunk)
        {
            F_entity_Destroy(object);
            if (b_destroy_spawn)
                FS.r_close(spawn);
            m_level_id = _LEVEL_ID(-1);
            m_level_name = "";
            return;
        }

        {
            CGameGraph graph(*chunk);
            m_level_id = graph.vertex(object->m_tGraphID)->level_id();
            if (graph.header().level_exist(m_level_id))
                m_level_name = graph.header().level(m_level_id).name();
            else
                m_level_name = StringTable().translate("ui_st_error");
        }

        chunk->close();
        if (b_destroy_spawn)
            FS.r_close(spawn);
        F_entity_Destroy(object);
    }

    xr_free(source_data);
}
