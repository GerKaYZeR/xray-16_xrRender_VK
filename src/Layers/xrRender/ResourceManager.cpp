// TextureManager.cpp: implementation of the CResourceManager class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#pragma hdrstop

#include "xrCore/Threading/ParallelForEach.hpp"

#include "ResourceManager.h"
#include "ModelPool.h"
#include "tss.h"
#include "Blender.h"
#include "Blender_Recorder.h"
#if defined(USE_VK) && defined(XR_PLATFORM_ANDROID)
#include "Layers/xrRenderVK/vkTexturePrep.h"
extern ENGINE_API bool android_fast_load();
#endif

namespace xray::render::RENDER_NAMESPACE
{
//	Already defined in Texture.cpp
void fix_texture_name(pstr fn);
/*
void fix_texture_name(LPSTR fn)
{
    LPSTR _ext = strext(fn);
    if (_ext &&
        (0==xr_stricmp(_ext, ".tga") ||
        0==xr_stricmp(_ext, ".dds") ||
        0==xr_stricmp(_ext, ".bmp") ||
        0==xr_stricmp(_ext, ".ogm")))
        *_ext = 0;
}
*/

//--------------------------------------------------------------------------------------------------------------
IBlender* CResourceManager::_GetBlender(LPCSTR Name)
{
    R_ASSERT(Name && Name[0]);

    pstr N = pstr(Name);
    map_Blender::iterator I = m_blenders.find(N);

    if (I == m_blenders.end())
    {
        // Gunslinger (OXR): линза оптики models\zoom_lerp рисует второй вид (render-to-texture, HLSL) -- здесь его нет.
        // Подменяем обычной полупрозрачной линзой, иначе на месте стекла прицела чёрное пятно.
        if (strstr(Name, "zoom_lerp") || strstr(Name, "zoomnight_lerp"))
        {
            static const char* const fallbacks[] = { "models\\lenses", "models\\transparent", "models\\zoom" };
            for (const char* fb : fallbacks)
            {
                auto J = m_blenders.find(pstr(fb));
                if (J != m_blenders.end())
                {
                    static bool reported = false;
                    if (!reported)
                    {
                        reported = true;
                        Msg("* Шейдер '%s' (линза с вторым видом) не поддерживается -- подставлен '%s'", Name, fb);
                    }
                    return J->second;
                }
            }
        }
        Msg("! Shader '%s' not found in library.", Name);
        return nullptr;
    }

    return I->second;
}

IBlender* CResourceManager::_FindBlender(LPCSTR Name)
{
    if (!(Name && Name[0]))
        return nullptr;

    pstr N = pstr(Name);
    map_Blender::iterator I = m_blenders.find(N);
    if (I == m_blenders.end())
        return nullptr;
    else
        return I->second;
}

void CResourceManager::ED_UpdateBlender(LPCSTR Name, IBlender* data)
{
    pstr N = pstr(Name);
    map_Blender::iterator I = m_blenders.find(N);
    if (I != m_blenders.end())
    {
        R_ASSERT(data->getDescription().CLS == I->second->getDescription().CLS);
        xr_delete(I->second);
        I->second = data;
    }
    else
    {
        m_blenders.emplace(xr_strdup(Name), data);
    }
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
void CResourceManager::_ParseList(sh_list& dest, LPCSTR names)
{
    if (nullptr == names || 0 == names[0])
        names = "$null";

    dest.clear();
    char* P = (char*)names;
    svector<char, 128> N;

    while (*P)
    {
        if (*P == ',')
        {
            // flush
            N.push_back(0);
            xr_strlwr(N.begin());

            fix_texture_name(N.begin());
            //. andy			if (strext(N.begin())) *strext(N.begin())=0;
            dest.push_back(N.begin());
            N.clear();
        }
        else
        {
            N.push_back(*P);
        }
        P++;
    }
    if (N.size())
    {
        // flush
        N.push_back(0);
        xr_strlwr(N.begin());

        fix_texture_name(N.begin());
        //. andy		if (strext(N.begin())) *strext(N.begin())=0;
        dest.push_back(N.begin());
    }
}

ShaderElement* CResourceManager::_CreateElement(ShaderElement&& S)
{
    if (S.passes.empty())
        return nullptr;

    // Search equal in shaders array
    for (ShaderElement* elem : v_elements)
        if (S.equal(*elem))
            return elem;

    // Create _new_ entry
    ShaderElement* N = v_elements.emplace_back(xr_new<ShaderElement>(std::move(S)));
    N->dwFlags |= xr_resource_flagged::RF_REGISTERED;
    return N;
}

void CResourceManager::_DeleteElement(const ShaderElement* S)
{
    if (0 == (S->dwFlags & xr_resource_flagged::RF_REGISTERED))
        return;
    if (reclaim(v_elements, S))
        return;
    Msg("! ERROR: Failed to find compiled 'shader-element'");
}

Shader* CResourceManager::_cpp_Create(
    IBlender* B, LPCSTR s_shader, LPCSTR s_textures, LPCSTR s_constants, LPCSTR s_matrices)
{
    CBlender_Compile C;
    Shader S;

    //.
    // if (strstr(s_shader,"transparent"))	__asm int 3;

    // Access to template
    C.BT = B;
    C.bFFP = RImplementation.o.ffp;
    C.bDetail = FALSE;
#ifdef _EDITOR
    if (!C.BT)
    {
        ELog.Msg(mtError, "Can't find shader '%s'", s_shader);
        return 0;
    }
    C.bFFP = true;
#else
    UNUSED(s_shader);
#endif

    // Parse names
    _ParseList(C.L_textures, s_textures);
    _ParseList(C.L_constants, s_constants);
    _ParseList(C.L_matrices, s_matrices);

    // Compile element	(LOD0 - HQ)
    {
        C.iElement = SE_R1_NORMAL_HQ;
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_NORMAL_HQ] = _CreateElement(std::move(E));
    }

    // Compile element	(LOD1)
    {
        C.iElement = SE_R1_NORMAL_LQ;
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_NORMAL_LQ] = _CreateElement(std::move(E));
    }

    // Compile element
    {
        C.iElement = SE_R1_LPOINT;
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_LPOINT] = _CreateElement(std::move(E));
    }

    // Compile element
    {
        C.iElement = SE_R1_LSPOT;
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_LSPOT] = _CreateElement(std::move(E));
    }

    // Compile element
    {
        C.iElement = SE_R1_LMODELS;
        C.bDetail = TRUE; //.$$$ HACK :)
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_LMODELS] = _CreateElement(std::move(E));
    }

    // Compile element
    {
        C.iElement = 5;
#if RENDER == R_R1
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
#else
        C.bDetail = FALSE;
#endif
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[5] = _CreateElement(std::move(E));
    }
#if defined(USE_VK) && RENDER == R_R1
    if (!ps_r1p) // у R1P свет фонаря попиксельный, с тенями, -- своим проходом
    {
        C.iElement = SE_R1_NORMAL_SPOT;
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_NORMAL_SPOT] = _CreateElement(std::move(E));
    }
    if (!ps_r1p)
    {
        C.iElement = SE_R1_NORMAL_SPOT_LQ;
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_NORMAL_SPOT_LQ] = _CreateElement(std::move(E));
    }
#endif

    // Search equal in shaders array
    for (u32 it = 0; it < v_shaders.size(); it++)
        if (S.equal(v_shaders[it]))
            return v_shaders[it];

    // Create _new_ entry
    Shader* N = v_shaders.emplace_back(xr_new<Shader>(std::move(S)));
    N->dwFlags |= xr_resource_flagged::RF_REGISTERED;
    return N;
}

Shader* CResourceManager::_cpp_Create(LPCSTR s_shader, LPCSTR s_textures, LPCSTR s_constants, LPCSTR s_matrices)
{
    if (!GEnv.isDedicatedServer)
    {
        IBlender* pBlender = _GetBlender(s_shader ? s_shader : "null");
        if (!pBlender)
            return nullptr;
        return _cpp_Create(pBlender, s_shader, s_textures, s_constants, s_matrices);
    }
    return nullptr;
}

IReader* open_shader(pcstr shader)
{
    string_path shaderPath;

    FS.update_path(shaderPath, "$game_shaders$", RImplementation.getShaderPath());
    xr_strcat(shaderPath, shader);

    return FS.r_open(shaderPath);
}

void CResourceManager::CompatibilityCheck()
{
    ZoneScoped;

    // Check Shoker HQ Geometry Fix support
    {
        IReader* skinh = open_shader("skin.h");
        R_ASSERT3(skinh, "Can't open shader", "skin.h");
        xr_string str(static_cast<pcstr>(skinh->pointer()), skinh->length());

        bool hq_skinning = true;
        // search for (12.f / 32768.f)
        const auto check = [&](cpcstr searchBegin, cpcstr searchEnd) -> bool
        {
            cpcstr begin = strstr(str.c_str(), searchBegin);
            if (!begin)
                return false;

            cpcstr end = strstr(begin, searchEnd);
            if (!end)
                return false;

            str.assign(begin, end);
            pcstr ptr = str.data();

            if ((ptr = strstr(ptr, "12.")))     // 12.f or 12.0
            {
                if ((ptr = strstr(ptr, "/")))   // /
                    if (strstr(ptr, "32768."))  // 32768.f or 32768.0
                    {
                        hq_skinning = false;    // found
                        return true;
                    }
            }
            return false;
        };
        if (!check("u_position", "sbones_array"))
        {
            check("skinning_pos", "skinning_0");
        }
        RImplementation.m_hq_skinning = hq_skinning;
        FS.r_close(skinh);
    }
}

Shader* CResourceManager::Create(IBlender* B, LPCSTR s_shader, LPCSTR s_textures, LPCSTR s_constants, LPCSTR s_matrices)
{
    if (GEnv.isDedicatedServer)
        return nullptr;

    return _cpp_Create(B, s_shader, s_textures, s_constants, s_matrices);
}

Shader* CResourceManager::Create(LPCSTR s_shader, LPCSTR s_textures, LPCSTR s_constants, LPCSTR s_matrices)
{
    if (!GEnv.isDedicatedServer)
    {
#if defined(USE_DX9)
        const bool useCppBlender = RImplementation.o.ffp && _GetBlender(s_shader);
        if (!useCppBlender && _lua_HasShader(s_shader))
            return _lua_Create(s_shader, s_textures);
        return _cpp_Create(s_shader, s_textures, s_constants, s_matrices);
#else // TODO: DX11: When all shaders are ready switch to common path
        if (_lua_HasShader(s_shader))
            return _lua_Create(s_shader, s_textures);
        else
        {
            Shader* pShader = _cpp_Create(s_shader, s_textures, s_constants, s_matrices);
            if (pShader)
                return pShader;
            else
            {
                // Мод принёс шейдеры своего уровня (levels\xxx), которых нет в нашей библиотеке: без них земля рисовалась
                // прозрачной заглушкой. Рисуем уровень обычным непрозрачным «default» (14.11).
                if (s_shader && (!strncmp(s_shader, "levels\\", 7) || !strncmp(s_shader, "levels/", 7)) && _FindBlender("default"))
                {
                    if (Shader* pDefault = _cpp_Create("default", s_textures, s_constants, s_matrices))
                        return pDefault;
                }
                if (_lua_HasShader("stub_default"))
                    return _lua_Create("stub_default", s_textures);
                else
                {
                    FATAL("Can't find stub_default.s");
                    return 0;
                }
            }
        }
#endif
    }
    return nullptr;
}

void CResourceManager::Delete(const Shader* S)
{
    if (0 == (S->dwFlags & xr_resource_flagged::RF_REGISTERED))
        return;
    if (reclaim(v_shaders, S))
        return;
    Msg("! ERROR: Failed to find complete shader");
}

#if defined(USE_VK)
bool CResourceManager::lazy_textures() const
{
    return g_vk_lazy_textures == 1 || (g_vk_lazy_textures == 2 && (!HW.hasTextureBC || g_vk_bc_decode == 1));
}
#endif

void CResourceManager::DeferredUpload()
{
    if (!Device.b_is_Ready)
        return;

    ZoneScoped;

#if defined(USE_VK)
    // Здесь грузились все зарегистрированные текстуры: и уровня, и моделей из списков prefetch на всю игру. На чипах
    // без BC (Mali) они распаковываются в RGBA8 -- 3,5 ГБ на Кордоне у Infinix Hot 50, и система закрывала игру.
    // Без предзагрузки текстура грузится при первом использовании (CTexture::apply_load) -- та же текстура, полная,
    // но только та, что рисуется (решение пользователя 20.10: память без потери качества).
    if (lazy_textures())
    {
        Msg("* Текстуры: без предзагрузки (%u зарегистрировано), прогрев грузит ближние (%d м), остальные -- при первом использовании",
            u32(m_textures.size()), g_vk_precache_far);
        g_precache_far = float(g_vk_precache_far);
        return;
    }
    g_precache_far = 0.f;
#endif

#if defined(USE_VK) && defined(XR_PLATFORM_ANDROID)
    // Чипы с BC (все текстуры предзагружаются): до уровня не грузим ничего -- всё равно грузится вместе с ним; а при
    // загрузке уровня пропускаем то, что нужно только подготовленным моделям (prefetch на всю игру), которых на уровне нет.
    // Появится такая модель -- данные готовятся на рабочем потоке, а текстура загрузится полной до первой отрисовки.
    if (!g_pGameLevel)
    {
        Msg("* Текстуры: заранее не грузим (%u зарегистрировано), нужные загрузятся вместе с уровнем", u32(m_textures.size()));
        return;
    }
    xr_set<CTexture*> idle_only;
    RImplementation.Models->CollectIdleTextures(RImplementation.Visuals, idle_only);
    u32 skipped = 0;
    xr_vector<CTexture*> wanted;
    wanted.reserve(m_textures.size());
    for (auto& texture : m_textures)
    {
        // Только персонажи и мутанты (act\\): они появляются спавном, обычно вдали, и подготовка успевает. Оружие в руках и
        // предметы достаются мгновенно -- их загрузка в кадре давала бы рывок, поэтому они, как раньше, заранее.
        const pcstr name = texture.second->cName.c_str();
        if (!texture.second->flags.bLoaded && name && !strncasecmp(name, "act\\", 4) && idle_only.count(texture.second))
        {
            ++skipped;
            continue;
        }
        wanted.push_back(texture.second);
    }
    Msg("* Текстуры: пропущено %u из %u -- их модели на уровне отсутствуют", skipped, u32(m_textures.size()));

    // Чтение файла и разбор идут на рабочих потоках с опережением в несколько десятков текстур, поток кадра по порядку
    // забирает готовое и пишет в видеопамять (30.12). Окно ограничено: готовые данные лежат в оперативной памяти.
    CTimer upload_timer;
    upload_timer.Start();
    u64 waited = 0;
    u32 from_workers = 0;
    const bool parallel = android_fast_load() && g_vk_tex_async;
    constexpr size_t ahead = 48;
    const auto plain_dds = [](const CTexture* t)
    {
        const pcstr name = t->cName.c_str();
        if (!name || !name[0] || name[0] == '$' || t->flags.bLoaded)
            return false;
        string_path fn;
        return !FS.exist(fn, "$game_textures$", name, ".mp4") && !FS.exist(fn, "$game_textures$", name, ".ogm") &&
            !FS.exist(fn, "$game_textures$", name, ".seq");
    };
    xr_vector<u8> ordered(wanted.size(), 0);
    size_t next = 0;
    for (size_t i = 0; i < wanted.size(); ++i)
    {
        for (; parallel && next < wanted.size() && next < i + ahead; ++next)
            ordered[next] = plain_dds(wanted[next]) && vk_texture_prefetch(wanted[next]->cName.c_str(), false);
        if (ordered[i])
        {
            const u64 wait_started = CPU::QPC();
            vk_texture_prefetch_wait(wanted[i]->cName.c_str());
            waited += CPU::QPC() - wait_started;
            ++from_workers;
        }
        wanted[i]->Load();
    }
    Msg("* Загрузка: текстуры %u шт. за %d мс (рабочими потоками %u, ожидание их %d мс)", u32(wanted.size()),
        int(upload_timer.GetElapsed_ms()), from_workers, int(waited * 1000 / CPU::qpc_freq));
    return;
#endif

#if defined(USE_DX11)
    xr_parallel_for_each(m_textures, [&](auto m_tex) { m_tex.second->Load(); });
#elif defined(USE_OGL) // XXX: OGL: Set additional contexts for all worker threads?
    for (auto& texture : m_textures)
        texture.second->Load();
#else
#   error No graphics API selected or enabled!
#endif
}

void CResourceManager::DeferredUnload()
{
    if (!Device.b_is_Ready)
        return;

    ZoneScoped;

#if defined(USE_DX11)
    xr_parallel_for_each(m_textures, [&](auto m_tex) { m_tex.second->Unload(); });
#elif defined(USE_OGL) // XXX: OGL: Set additional contexts for all worker threads?
    for (auto& texture : m_textures)
        texture.second->Unload();
#else
#   error No graphics API selected or enabled!
#endif
}

#ifdef _EDITOR
void CResourceManager::ED_UpdateTextures(AStringVec* names)
{
    // 1. Unload
    if (names)
    {
        for (u32 nid = 0; nid < names->size(); nid++)
        {
            map_TextureIt I = m_textures.find((*names)[nid].c_str());
            if (I != m_textures.end())
                I->second->Unload();
        }
    }
    else
    {
        for (map_TextureIt t = m_textures.begin(); t != m_textures.end(); t++)
            t->second->Unload();
    }

    // 2. Load
    // DeferredUpload	();
}
#endif

void CResourceManager::_GetMemoryUsage(u32& m_base, u32& c_base, u32& m_lmaps, u32& c_lmaps)
{
    m_base = c_base = m_lmaps = c_lmaps = 0;

    map_Texture::iterator I = m_textures.begin();
    map_Texture::iterator E = m_textures.end();
    for (; I != E; ++I)
    {
        u32 m = I->second->flags.MemoryUsage;
        if (strstr(I->first, "lmap"))
        {
            c_lmaps++;
            m_lmaps += m;
        }
        else
        {
            c_base++;
            m_base += m;
        }
    }
}
void CResourceManager::_DumpMemoryUsage()
{
    xr_multimap<u32, std::pair<u32, shared_str>> mtex;

    // sort
    {
        map_Texture::iterator I = m_textures.begin();
        map_Texture::iterator E = m_textures.end();
        for (; I != E; ++I)
        {
            u32 m = I->second->flags.MemoryUsage;
            shared_str n = I->second->cName;
            mtex.emplace(m, std::make_pair(I->second->ref_count.load(), n));
        }
    }

    // dump
    {
        xr_multimap<u32, std::pair<u32, shared_str>>::iterator I = mtex.begin();
        xr_multimap<u32, std::pair<u32, shared_str>>::iterator E = mtex.end();
        for (; I != E; ++I)
            Msg("* %4.1f : [%4d] %s", float(I->first) / 1024.f, I->second.first, I->second.second.c_str());
    }
}

void CResourceManager::Evict()
{
    // TODO: DX11: check if we really need this method
}
/*
BOOL	CResourceManager::_GetDetailTexture(LPCSTR Name,LPCSTR& T, R_constant_setup* &CS)
{
    LPSTR N = LPSTR(Name);
    map_TD::iterator I = m_td.find	(N);
    if (I!=m_td.end())
    {
        T	= I->second.T;
        CS	= I->second.cs;
        return TRUE;
    } else {
        return FALSE;
    }
}*/
} // namespace xray::render::RENDER_NAMESPACE
