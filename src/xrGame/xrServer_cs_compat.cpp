#include "StdAfx.h"

#if defined(XR_PLATFORM_ANDROID)
// Сервер на Android и клиенты оригинального Clear Sky 1.5.10 (exe GSC).
//
// Клиент оригинала узнаётся по хешу сверки файлов (xrServer::OnBuildVersionRespond).
// Всё, что уходит ему, переводится в формат 1.5.10 (xrServer::SendTo_LL ->
// cs_translate_out), всё, что приходит от него, -- обратно (xrServer::OnMessage ->
// cs_translate_in). Форматы -- те же, что понимает клиент на Android на
// серверах оригинала (Level_network_messages.cpp, game_base.cpp): восстановлены
// по дампам пакетов.
#include "xrServer.h"
#include "xrMessages.h"
#include "xrServerEntities/game_base_space.h"

// Клиент оригинала: во время разбора его сообщений и записи обновлений для него
// -- формат 1.5.10 (actor_mp_state: углы камеры float).
thread_local bool g_net_cs_io = false;

// Номера игровых сообщений (GAME_EVENT_*): у оригинала нет одного из наших
// между 14 и 39 -- его 39 это наш 40 (SERVER_STRING_MESSAGE, дамп сервера ЧН).
// Какого именно -- консоль net_cs_gm_gap (наш номер, которого у ЧН нет).
int g_net_cs_gm_gap = 36;

u16 net_cs_event_in(u16 id); // Level_network_messages.cpp
u16 net_cs_event_out(u16 id);
void net_cs_remap_event(u8* data, u32 size, bool incoming);

namespace
{
// Наш номер игрового сообщения -> номер ЧН; u32(-1) -- у ЧН такого нет.
u32 gm_to_cs(u32 id)
{
    if (id < u32(g_net_cs_gm_gap))
        return id;
    if (id == u32(g_net_cs_gm_gap))
        return u32(-1);
    if (id > GAME_EVENT_SERVER_DIALOG_MESSAGE) // PLAYER_STARTED, MAKE_DATA, логотип... -- из ЗП
        return u32(-1);
    return id - 1;
}
u32 gm_from_cs(u32 id) { return id < u32(g_net_cs_gm_gap) ? id : id + 1; }

// Игрок: наш формат (game_PlayerState::net_Export) -> формат 1.5.10.
bool player_to_cs(NET_Packet& in, NET_Packet& out)
{
    if (in.r_elapsed() < 25)
        return false;
    const u8 full = in.r_u8();
    const u8 team = in.r_u8();
    s16 kills[4];
    for (s16& k : kills)
        k = in.r_s16();
    const s32 money = in.r_s32();
    const u8 rank = in.r_u8();
    std::ignore = in.r_u8(); // af_count
    const u16 flags = in.r_u16(), ping = in.r_u16(), game_id = in.r_u16();
    const s8 skin = in.r_s8();
    const u8 vote = in.r_u8();
    const u32 death = in.r_u32();
    string256 name{};
    if (full)
    {
        std::ignore = in.r_u32(); // профиль GameSpy
        in.r_stringZ_s(name);
        string256 clan;
        in.r_stringZ_s(clan);
        std::ignore = in.r_u8();
        std::ignore = in.r_u8();
        const u16 awards = in.r_u16();
        in.r_advance(4 * awards);
    }
    out.w_u8(full);
    if (full)
        out.w_stringZ(name);
    out.w_u8(team);
    for (s16 k : kills)
        out.w_s16(k);
    out.w_s32(money);
    out.w_s16(0); // опыт
    out.w_u8(rank);
    out.w_u16(flags);
    out.w_u16(ping);
    out.w_u16(game_id);
    out.w_s8(skin);
    out.w_u8(vote);
    out.w_u32(death);
    return true;
}

void copy_rest(NET_Packet& in, NET_Packet& out)
{
    const u32 n = in.r_elapsed();
    if (n)
        out.w(in.B.data + in.r_tell(), n);
    in.r_advance(n);
}

// Состояние игры (M_SV_CONFIG_GAME): игроки и команды -- в формате ЧН.
bool game_state_to_cs(NET_Packet& in, NET_Packet& out)
{
    out.w(in.B.data + in.r_tell(), 4 + 4 + 2 + 4 + 4 + 3); // клиент, тип, фаза, раунд, старт, флаги
    in.r_advance(4);
    const u32 type = in.r_u32();
    in.r_advance(2 + 4 + 4 + 3);
    const u16 count = in.r_u16();
    out.w_u16(count);
    for (u16 i = 0; i < count; ++i)
    {
        out.w_u32(in.r_u32()); // ClientID
        if (!player_to_cs(in, out))
            return false;
    }
    out.w(in.B.data + in.r_tell(), 24); // время игры
    in.r_advance(24);
    const bool dm_based = type == eGameIDDeathmatch || type == eGameIDTeamDeathmatch || type == eGameIDArtefactHunt;
    if (!dm_based)
    {
        copy_rest(in, out);
        return true;
    }
    out.w_u8(in.r_u8()); // режимы наблюдателя
    out.w(in.B.data + in.r_tell(), 4 + 4 + 4 + 4 + 1); // лимиты, разминка, индикаторы
    in.r_advance(17);
    const u16 teams = in.r_u16();
    out.w_u16(teams);
    for (u16 t = 0; t < teams; ++t)
    {
        out.w_s32(in.r_s32()); // счёт
        out.w_u16(in.r_u16()); // цели
        in.r_advance(2); // выравнивание game_TeamState
    }
    copy_rest(in, out);
    return true;
}
} // namespace

// Сообщение клиенту оригинала. false -- не отправлять.
u16 net_cs_hit_type_out(u16 ours); // Hit.cpp
u16 net_cs_hit_type_in(u16 cs);

// Событие-попадание (наш формат) -> 1.5.10: 4 байта после силы, тип -- по
// его таблице. ev -- событие целиком (заголовок 10 байт), cs -- куда, n -- размер.
static bool hit_to_cs(const u8* ev, u32 n, u8* cs, u32& cs_n, u32 cs_cap)
{
    constexpr u32 head = 10, before = 2 + 2 + 2 + 4; // кто, чем, направление, сила
    constexpr u32 type_at = before + 2 + 12 + 4; // кость, точка, импульс
    if (n < head + type_at + 2 || n + 4 > cs_cap)
        return false;
    std::memcpy(cs, ev, head + before);
    std::memset(cs + head + before, 0, 4);
    std::memcpy(cs + head + before + 4, ev + head + before, n - head - before);
    u16 type;
    std::memcpy(&type, cs + head + 4 + type_at, sizeof(type));
    type = net_cs_hit_type_out(type);
    std::memcpy(cs + head + 4 + type_at, &type, sizeof(type));
    cs_n = n + 4;
    return true;
}

// Обратно: попадание 1.5.10 -> наш формат, на месте. Возвращает новый размер.
static u32 hit_from_cs(u8* ev, u32 n)
{
    constexpr u32 head = 10, before = 2 + 2 + 2 + 4;
    constexpr u32 type_at = before + 2 + 12 + 4;
    if (n < head + 4 + type_at + 2)
        return n;
    std::memmove(ev + head + before, ev + head + before + 4, n - head - before - 4);
    n -= 4;
    u16 type;
    std::memcpy(&type, ev + head + type_at, sizeof(type));
    type = net_cs_hit_type_in(type);
    std::memcpy(ev + head + type_at, &type, sizeof(type));
    return n;
}

static bool is_hit_event(const u8* ev, u32 n)
{
    if (n < 8)
        return false;
    u16 id;
    std::memcpy(&id, ev + 6, sizeof(id));
    return id == GE_HIT || id == GE_HIT_STATISTIC;
}

bool xrServer::cs_translate_out(const void* data, u32 size, NET_Packet& out)
{
    if (size < 2)
        return false;
    NET_Packet in;
    in.B.count = std::min<u32>(size, NET_PacketSizeLimit);
    std::memcpy(in.B.data, data, in.B.count);
    in.r_pos = 0;
    u16 type;
    in.r_begin(type);
    out.w_begin(type);

    switch (type)
    {
    case M_UPDATE_OBJECTS:
    case M_COMPRESSED_UPDATE_OBJECTS:
    case M_CREATE_PLAYER_STATE:
        return false; // объекты ЧН получает внутри M_UPDATE (SendGameUpdateTo)
    case M_SECURE_MESSAGE:
    case M_SECURE_KEY_SYNC:
        copy_rest(in, out);
        return true;
    case M_EVENT:
    {
        if (is_hit_event(in.B.data, in.B.count))
        {
            u8 cs[NET_PacketSizeLimit];
            u32 cs_n;
            if (!hit_to_cs(in.B.data, in.B.count, cs, cs_n, sizeof(cs)))
                return false;
            out.B.count = 0;
            out.w(cs, cs_n);
        }
        else
            copy_rest(in, out);
        net_cs_remap_event(out.B.data, out.B.count, false);
        u16 id;
        std::memcpy(&id, out.B.data + 6, sizeof(id));
        return id != u16(-1);
    }
    case M_EVENT_PACK:
    {
        while (!in.r_eof())
        {
            u32 n = in.r_u8();
            u8 ev[256 + 4];
            if (in.r_elapsed() < n)
                break;
            in.r(ev, n);
            if (is_hit_event(ev, n))
            {
                u8 cs[256 + 4];
                u32 cs_n;
                if (!hit_to_cs(ev, n, cs, cs_n, sizeof(cs)) || cs_n > 255)
                    continue;
                std::memcpy(ev, cs, cs_n);
                n = cs_n;
            }
            net_cs_remap_event(ev, n, false);
            u16 id;
            std::memcpy(&id, ev + 6, sizeof(id));
            if (id == u16(-1))
                continue;
            out.w_u8(u8(n));
            out.w(ev, n);
        }
        return out.B.count > 2;
    }
    case M_SV_CONFIG_GAME: return game_state_to_cs(in, out);
    case M_UPDATE:
    {
        out.w_u32(in.r_u32()); // ClientID
        if (!player_to_cs(in, out))
            return false;
        copy_rest(in, out); // время игры и объекты (SendGameUpdateTo)
        return true;
    }
    case M_GAMEMESSAGE:
    {
        const u32 id = in.r_u32();
        const u32 cs_id = gm_to_cs(id);
        if (cs_id == u32(-1))
            return false;
        out.w_u32(cs_id);
        if (id == GAME_EVENT_PLAYER_CONNECTED)
        {
            out.w_u32(in.r_u32()); // ClientID
            if (!player_to_cs(in, out))
                return false;
        }
        copy_rest(in, out);
        return true;
    }
    default: copy_rest(in, out); return true;
    }
}

// Сообщение от клиента оригинала -- в наш формат (на месте).
void xrServer::cs_translate_in(NET_Packet& P)
{
    if (P.B.count < 2)
        return;
    u16 type;
    std::memcpy(&type, P.B.data, sizeof(type));
    const auto game_event = [](u8* ev, u32 n) {
        u16 id;
        std::memcpy(&id, ev + 6, sizeof(id));
        if (id == GE_GAME_EVENT && n >= 12)
        {
            u16 gm;
            std::memcpy(&gm, ev + 10, sizeof(gm));
            gm = u16(gm_from_cs(gm));
            std::memcpy(ev + 10, &gm, sizeof(gm));
        }
    };
    if (type == M_EVENT)
    {
        net_cs_remap_event(P.B.data, P.B.count, true);
        game_event(P.B.data, P.B.count);
        if (is_hit_event(P.B.data, P.B.count))
            P.B.count = hit_from_cs(P.B.data, P.B.count);
    }
    else if (type == M_EVENT_PACK)
    {
        for (u32 pos = 2; pos < P.B.count;)
        {
            u32 n = P.B.data[pos];
            if (pos + 1 + n > P.B.count)
                break;
            u8* ev = P.B.data + pos + 1;
            net_cs_remap_event(ev, n, true);
            game_event(ev, n);
            if (is_hit_event(ev, n))
            {
                const u32 m = hit_from_cs(ev, n);
                if (m != n) // событие короче: хвост пакета -- ближе
                {
                    std::memmove(ev + m, ev + n, P.B.count - (pos + 1 + n));
                    P.B.count -= n - m;
                    P.B.data[pos] = u8(m);
                    n = m;
                }
            }
            pos += 1 + n;
        }
    }
}

// Обновления объектов в формате ЧН -- по требованию SendGameUpdateTo, раз в такт обновлений.
void xrServer::cs_make_objects()
{
    g_net_cs_io = true;
    m_cs_objects.B.count = 0;
    NET_Packet tmp;
    for (auto& [id, entity] : entities)
    {
        CSE_Abstract& Test = *entity;
        if (!Test.owner || !Test.net_Ready || Test.s_flags.is(M_SPAWN_OBJECT_PHANTOM) || !Test.Net_Relevant())
            continue;
        tmp.B.count = 0;
        u32 position;
        tmp.w_u16(Test.ID);
        tmp.w_chunk_open8(position);
        Test.UPDATE_Write(tmp);
        const u32 size = u32(tmp.w_tell() - position) - sizeof(u8);
        tmp.w_chunk_close8(position);
        if (!size)
            continue;
        if (m_cs_objects.B.count + tmp.B.count > NET_PacketSizeLimit - 512)
            break;
        m_cs_objects.w(tmp.B.data, tmp.B.count);
    }
    g_net_cs_io = false;
}
#endif
