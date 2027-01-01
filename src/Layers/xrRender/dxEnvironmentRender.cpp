#include "stdafx.h"

#include "dxEnvironmentRender.h"

#include "Blender.h"
#include "ResourceManager.h"
#include "ParticleEffect.h"

#include "xrEngine/Environment.h"
#include "xrEngine/xr_efflensflare.h"
#if defined(USE_VK)
#include "Layers/xrRenderVK/vkBackend.h"
#endif

namespace xray::render::RENDER_NAMESPACE
{
//////////////////////////////////////////////////////////////////////////
// half box def
static Fvector3 hbox_verts[24] =
{
    {-1.f,   -1.f, -1.f}, { -1.f, -1.01f, -1.f}, // down
    { 1.f,   -1.f, -1.f}, {  1.f, -1.01f, -1.f}, // down
    {-1.f,   -1.f,  1.f}, { -1.f, -1.01f,  1.f}, // down
    { 1.f,   -1.f,  1.f}, {  1.f, -1.01f,  1.f}, // down
    {-1.f,    1.f, -1.f}, { -1.f,  1.f,   -1.f},
    { 1.f,    1.f, -1.f}, {  1.f,  1.f,   -1.f},
    {-1.f,    1.f,  1.f}, { -1.f,  1.f,    1.f},
    { 1.f,    1.f,  1.f}, {  1.f,  1.f,    1.f},
    {-1.f, -0.01f, -1.f}, { -1.f, -1.f,   -1.f}, // half
    { 1.f, -0.01f, -1.f}, {  1.f, -1.f,   -1.f}, // half
    { 1.f, -0.01f,  1.f}, {  1.f, -1.f,    1.f}, // half
    {-1.f, -0.01f,  1.f}, { -1.f, -1.f,    1.f}  // half
};

static u16 hbox_faces[20 * 3] =
{
    0,   2,  3,
    3,   1,  0,
    4,   5,  7,
    7,   6,  4,
    0,   1,  9,
    9,   8,  0,
    8,   9,  5,
    5,   4,  8,
    1,   3, 10,
    10,  9,  1,
    9,  10,  7,
    7,   5,  9,
    3,   2, 11,
    11, 10,  3,
    10, 11,  6,
    6,   7, 10,
    2,   0,  8,
    8,  11,  2,
    11,  8,  4,
    4,   6, 11
};

#pragma pack(push, 1)
struct v_skybox
{
    Fvector3 p;
    u32 color;
    Fvector3 uv[2];

    void set(Fvector3& _p, u32 _c, Fvector3& _tc)
    {
        p = _p;
        color = _c;
        uv[0] = _tc;
        uv[1] = _tc;
    }
};
constexpr u32 v_skybox_fvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX2 | D3DFVF_TEXCOORDSIZE3(0) | D3DFVF_TEXCOORDSIZE3(1);
struct v_clouds
{
    Fvector3 p;
    u32 color;
    u32 intensity;
    void set(Fvector3& _p, u32 _c, u32 _i)
    {
        p = _p;
        color = _c;
        intensity = _i;
    }
};
const u32 v_clouds_fvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR;
#pragma pack(pop)

class CBlender_skybox : public IBlender
{
public:
    pcstr getComment() override { return "INTERNAL: combiner"; }
    BOOL canBeDetailed() override { return FALSE; }
    BOOL canBeLMAPped() override { return FALSE; }

    void Compile(CBlender_Compile& C) override
    {
        C.r_Pass("sky2", "sky2", FALSE, TRUE, FALSE);
#if defined(USE_DX11)
        // C.r_Sampler_clf		("s_sky0",		"$null"			);
        // C.r_Sampler_clf		("s_sky1",		"$null"			);
        C.r_dx11Texture("s_sky0", "$null");
        C.r_dx11Texture("s_sky1", "$null");
        C.r_dx11Sampler("smp_rtlinear");
        // C.r_Sampler_rtf		("s_tonemap",	"$user$tonemap"	);	//. hack
        C.r_dx11Texture("s_tonemap", "$user$tonemap"); //. hack
        C.PassSET_ZB(FALSE, FALSE);
#elif defined(USE_OGL)
        C.r_Sampler_clf("s_sky0", "$null");
        C.r_Sampler_clf("s_sky1", "$null");
        C.r_Sampler_rtf("s_tonemap", "$user$tonemap"); //. hack
#if RENDER != R_R1
        // r2+ дорисовывают небо по маске трафарета, глубина не нужна. r1 рисует
        // небо после мира и, как в DX9, отсекается по глубине (r_Pass: ztest).
        C.PassSET_ZB(FALSE, FALSE);
#endif
#else
#   error No graphics API selected or enabled!
#endif
        C.r_End();
    }
};

void dxEnvDescriptorRender::Copy(IEnvDescriptorRender& _in) { *this = *(dxEnvDescriptorRender*)&_in; }
void dxEnvironmentRender::Copy(IEnvironmentRender& _in) { *this = *(dxEnvironmentRender*)&_in; }

particles_systems::library_interface const& dxEnvironmentRender::particles_systems_library()
{
    return (RImplementation.PSLibrary);
}

void dxEnvDescriptorRender::OnDeviceCreate(CEnvDescriptor& owner)
{
    if (owner.sky_texture_name.size())
        sky_texture.create(owner.sky_texture_name.c_str());

    if (owner.sky_texture_env_name.size())
        sky_texture_env.create(owner.sky_texture_env_name.c_str());

    if (owner.clouds_texture_name.size())
        clouds_texture.create(owner.clouds_texture_name.c_str());
}

void dxEnvDescriptorRender::OnDeviceDestroy()
{
    sky_texture.destroy();
    sky_texture_env.destroy();
    clouds_texture.destroy();
}

dxEnvironmentRender::dxEnvironmentRender()
{
    tsky0.create(r2_T_sky0);
    tsky1.create(r2_T_sky1);
    t_envmap_0.create(r2_T_envs0);
    t_envmap_1.create(r2_T_envs1);
    tonemap.create(r2_RT_luminance_cur);
}

void dxEnvironmentRender::Clear()
{
    std::pair<u32, ref_texture> zero = std::make_pair(u32(0), ref_texture(nullptr));
    sky_r_textures.clear();
    sky_r_textures.push_back(zero);
    sky_r_textures.push_back(zero);
    sky_r_textures.push_back(zero);

    clouds_r_textures.clear();
    clouds_r_textures.push_back(zero);
    clouds_r_textures.push_back(zero);
    clouds_r_textures.push_back(zero);
}

#if RENDER == R_R1
// Азимут солнца на картине неба (openxray.ltx, sky_glow; у «Тени Чернобыля» многие картины зеркальные -- свой список).
static float sky_glow(const ref_texture& sky)
{
    if (!sky || !ps_r1p || !pSettingsOpenXRay)
        return -1.f;
    pcstr name = sky->cName.c_str();
    if (pcstr slash = strrchr(name, '\\'))
        name = slash + 1;
    return pSettingsOpenXRay->read_if_exists<float>(ShadowOfChernobylMode ? "sky_glow_soc" : "sky_glow", name, -1.f);
}

// Ночи «Тени Чернобыля». Свет неба в её погоде ночью -- две трети дневного: R2 умножает его на картинку ночного неба и
// получает темноту, а статическое освещение берёт как есть, и ночи выходили белыми. Образец -- погода «Чистого неба» и
// «Зова Припяти» (ночью они одинаковы): свет неба, общий свет, туман и само небо гаснут по часам до их уровня.
static void soc_night(CEnvDescriptorMixer& env)
{
    auto& world = g_pGamePersistent->Environment();
    PS::CParticleEffect::s_HazeLight = 1.f;
    pcstr weather = world.CurrentWeatherName.c_str();
    if (!weather || strstr(weather, "indoor") || strstr(weather, "sarkofag") || ps_r1_soc_night <= 0.f)
        return; // под землёй суток нет
    // Доля от погоды «Тени Чернобыля» по часам, 0:00 -- 23:00; с 9 до 18 всё как есть.
    static constexpr float light[24] = { .11f, .22f, .11f, .18f, .31f, .30f, .45f, .65f, .85f, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, .80f, .35f, .31f, .12f, .14f };
    static constexpr float sky[24] = { .20f, .60f, .31f, .54f, .55f, .73f, .90f, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, .90f, .65f, .72f, 1, .25f };
    const float hour = world.GetGameTime() / 3600.f;
    const u32 h = u32(iFloor(hour)) % 24, n = (h + 1) % 24;
    const float f = clampr(hour - floorf(hour), 0.f, 1.f);
    const float k = 1.f + (light[h] + (light[n] - light[h]) * f - 1.f) * ps_r1_soc_night;
    const float s = 1.f + (sky[h] + (sky[n] - sky[h]) * f - 1.f) * ps_r1_soc_night;
    PS::CParticleEffect::s_HazeLight = k;
    env.hemi_color.mul(k);
    env.ambient.mul(k);
    env.fog_color.mul(_sqrt(k * s)); // дымка -- между светом земли и цветом неба
    env.sky_color.mul(s);
    for (Fvector4* c : { &env.clouds_color, &env.env_color }) // альфа -- не цвет
        c->mul(s, s, s);
}

// Цвет солнца в погоде подобран под высоту, с которой оно светило при расчёте карт света (около 30 градусов). В полдень
// земля ловит свет почти отвесно, вдвое больше, и асфальт выгорает добела. Выше той высоты солнце слабеет.
static void soften_high_sun(CEnvDescriptorMixer& env)
{
    const light* sun = RImplementation.is_sun_static() ? nullptr : (const light*)RImplementation.Lights.sun._get();
    if (!sun || !env.use_dynamic_sun_dir)
        return;
    Fvector baked;
    baked.set(sun->ldata.direction).normalize_safe();
    env.sun_color.mul(std::min(1.f, 1.3f * std::max(-baked.y, 0.4f) / std::max(-env.sun_dir.y, 0.1f)));
}
#endif

void dxEnvironmentRender::lerp(CEnvDescriptorMixer& currentEnv, IEnvDescriptorRender* inA, IEnvDescriptorRender* inB)
{
    dxEnvDescriptorRender* pA = static_cast<dxEnvDescriptorRender*>(inA);
    dxEnvDescriptorRender* pB = static_cast<dxEnvDescriptorRender*>(inB);

    sky_r_textures.clear();
    sky_r_textures.emplace_back(tsky0_tstage, pA->sky_texture);
    sky_r_textures.emplace_back(tsky1_tstage, pB->sky_texture);
#if RENDER == R_R1
    RImplementation.r1p_sky_glow[0] = sky_glow(pA->sky_texture);
    RImplementation.r1p_sky_glow[1] = sky_glow(pB->sky_texture);
    if (ShadowOfChernobylMode)
        soc_night(currentEnv);
    soften_high_sun(currentEnv);
#endif
    if (tonemap_tstage_2sky != u32(-1))
        sky_r_textures.emplace_back(tonemap_tstage_2sky, tonemap);

    clouds_r_textures.clear();
    clouds_r_textures.emplace_back(tclouds0_tstage, pA->clouds_texture);
    clouds_r_textures.emplace_back(tclouds1_tstage, pB->clouds_texture);
    if (tonemap_tstage_clouds != u32(-1))
        clouds_r_textures.emplace_back(tonemap_tstage_clouds, tonemap);

#if defined(USE_VK) && defined(XR_PLATFORM_ANDROID)
    // Ленивые текстуры (Mali и прочие без BC): текстура грузится при первой привязке, а небо и кубы окружения
    // берутся здесь через surface_get -- без привязки они так и оставались пустыми. Динамическое освещение без
    // куба окружения пересвечивало мир, оружие и пятно фонаря (21.10, Pixel 7, Redmi Note 15 Pro).
    for (CTexture* t : { sky_r_textures[0].second._get(), sky_r_textures[1].second._get(),
             pA->sky_texture_env._get(), pB->sky_texture_env._get() })
    {
        if (t && !t->flags.bLoaded)
            t->Load();
    }
#endif
#if defined(USE_VK)
    g_vk_sky_one = pA->sky_texture == pB->sky_texture;
    g_vk_clouds_one = pA->clouds_texture == pB->clouds_texture;
#endif
    //. Setup skybox textures, somewhat ugly
    auto e0 = sky_r_textures[0].second->surface_get();
    auto e1 = sky_r_textures[1].second->surface_get();
#ifdef USE_OGL
    tsky0->surface_set(GL_TEXTURE_CUBE_MAP, e0);
    tsky1->surface_set(GL_TEXTURE_CUBE_MAP, e1);
#else // USE_OGL
    tsky0->surface_set(e0);
    _RELEASE(e0);
    tsky1->surface_set(e1);
    _RELEASE(e1);
#endif // USE_OGL

    const bool menu_pp = g_pGamePersistent->OnRenderPPUI_query();
    e0 = menu_pp ? 0 : pA->sky_texture_env->surface_get();
    e1 = menu_pp ? 0 : pB->sky_texture_env->surface_get();
#if defined(USE_VK) && RENDER != R_R1
    // 16.2: один кубмап вместо двух. Вес тот же, что уходит в шейдер (env_color.w).
    g_vk_env_single = false;
    if (g_vk_env_blend && e0 && e1)
    {
        const shared_str &na = pA->sky_texture_env->cName, &nb = pB->sky_texture_env->cName;
        const GLuint one = na == nb || e0 == e1 ? GLuint(e0) : vk_env_blend(na, nb, clampr(currentEnv.weight, 0.f, 1.f));
        if (one)
        {
            e0 = one;
            e1 = one;
            g_vk_env_single = true;
        }
    }
#endif
#   ifdef USE_OGL
    t_envmap_0->surface_set(GL_TEXTURE_CUBE_MAP, e0);
    t_envmap_1->surface_set(GL_TEXTURE_CUBE_MAP, e1);
#   else // USE_OGL
    t_envmap_0->surface_set(e0);
    _RELEASE(e0);
    t_envmap_1->surface_set(e1);
    _RELEASE(e1);
#   endif // USE_OGL

    // ******************** Environment params (setting)
#if defined(USE_DX9)
#   if RENDER == R_R1
    Fvector3 fog_color = currentEnv.fog_color;
    fog_color.mul(ps_r1_fog_luminance);
#   else
    Fvector3& fog_color = currentEnv.fog_color;
#   endif
    CHK_DX(HW.pDevice->SetRenderState(D3DRS_FOGCOLOR, color_rgba_f(fog_color.x, fog_color.y, fog_color.z, 0)));
    CHK_DX(HW.pDevice->SetRenderState(D3DRS_FOGSTART, *(u32*)(&currentEnv.fog_near)));
    CHK_DX(HW.pDevice->SetRenderState(D3DRS_FOGEND, *(u32*)(&currentEnv.fog_far)));
#else
    //	TODO: DX11: Implement environment parameters setting for DX11 (if necessary)
#endif
}

void dxEnvironmentRender::RenderSky(CEnvironment& env)
{
    RImplementation.rmFar(RCache);

    // draw sky box
    Fmatrix mSky;
#if RENDER == R_R1
    mSky.rotateY(ps_r1p ? 0.f : env.CurrentEnv.sky_rotation); // R1P: каждую картину поворачивает sky2.ps (r1p_sky_rot)
#else
    mSky.rotateY(env.CurrentEnv.sky_rotation);
#endif
    mSky.translate_over(Device.vCameraPosition);

    u32 i_offset, v_offset;
    u32 C = color_rgba(iFloor(env.CurrentEnv.sky_color.x * 255.f), iFloor(env.CurrentEnv.sky_color.y * 255.f),
        iFloor(env.CurrentEnv.sky_color.z * 255.f), iFloor(env.CurrentEnv.weight * 255.f));

    // Fill index buffer
    u16* pib = RImplementation.Index.Lock(20 * 3, i_offset);
    CopyMemory(pib, hbox_faces, 20 * 3 * 2);
    RImplementation.Index.Unlock(20 * 3);

    // Fill vertex buffer
    v_skybox* pv = (v_skybox*)RImplementation.Vertex.Lock(12, sh_2geom.stride(), v_offset);
    for (u32 v = 0; v < 12; v++)
        pv[v].set(hbox_verts[v * 2], C, hbox_verts[v * 2 + 1]);
    RImplementation.Vertex.Unlock(12, sh_2geom.stride());

    // Render
    RCache.set_xform_world(mSky);
    RCache.set_Geometry(sh_2geom);
    RCache.set_Shader(sh_2sky);
#if defined(USE_DX11)
    RCache.set_Textures(&sky_r_textures);
#elif defined(USE_OGL)
    // Текстуры неба привязываются всегда, как в DX11.
    //
    // The GL path only binds them when vertex texture fetch is on, because
    // without it the cubes reach the shader through the pass's own list, which
    // lerp() keeps up to date with surface_set. The Vulkan backend builds its
    // descriptor set from the list it is given, so the list has to be the one
    // holding this frame's cubes -- otherwise the sky comes out flat grey.
    RCache.set_Textures(&sky_r_textures);
#else
#   error No graphics API selected or enabled!
#endif
    RCache.Render(D3DPT_TRIANGLELIST, v_offset, 0, 12, i_offset, 20);

#if defined(USE_OGL) && RENDER != R_R1
    // Глубина сцены (rt_MSAADepth), а не экранная: при «Разрешении рендеринга» меньше 100 % цели сцены меньше
    // экрана, и кадровый буфер из целей разного размера Vulkan не собирал -- мир пропадал, оставалось небо (22.10).
    // При 100 % rt_MSAADepth и есть rt_Base_Depth.
    // Sun must be rendered to generic0 only as it is done in DX
    if (!RImplementation.o.msaa)
        RImplementation.Target->u_setrt(RCache, RImplementation.Target->rt_Generic_0, nullptr, nullptr, RImplementation.Target->rt_MSAADepth);
    else
        RImplementation.Target->u_setrt(RCache, RImplementation.Target->rt_Generic_0_r, nullptr, nullptr, RImplementation.Target->rt_MSAADepth);
#endif // USE_OGL

    // Sun
    RImplementation.rmNormal(RCache);
#if RENDER != R_R1
    //
    // This hack is done to make sure that the state is set for sure:
    // The state may be not set by RCache if the state is changed using API SetRenderState() function before
    // and the RCache flag will remain unchanged to it's old value.
    //
    RCache.set_Z(FALSE);
    RCache.set_Z(TRUE);
    env.eff_LensFlare->Render(TRUE, FALSE, FALSE);
    RCache.set_Z(FALSE);
#else // RENDER != R_R1
    env.eff_LensFlare->Render(TRUE, FALSE, FALSE);
#endif // RENDER != R_R1

#if defined(USE_OGL) && RENDER != R_R1
    // set low/hi RTs for clouds
    if (!RImplementation.o.msaa)
        RImplementation.Target->u_setrt(RCache, RImplementation.Target->rt_Generic_0, RImplementation.Target->rt_Generic_1, nullptr, RImplementation.Target->rt_MSAADepth);
    else
        RImplementation.Target->u_setrt(RCache, RImplementation.Target->rt_Generic_0_r, RImplementation.Target->rt_Generic_1_r, nullptr, RImplementation.Target->rt_MSAADepth);
#endif // USE_OGL
}

void dxEnvironmentRender::RenderClouds(CEnvironment& env)
{
    if (!clouds_sh)
        return;

    RImplementation.rmFar(RCache);

    Fmatrix mXFORM, mScale;
    mScale.scale(10, 0.4f, 10);
    mXFORM.rotateY(env.CurrentEnv.clouds_rotation);
    mXFORM.mulB_43(mScale);
    mXFORM.translate_over(Device.vCameraPosition);

    Fvector wd0, wd1;
    Fvector4 wind_dir;
    wd0.setHP(PI_DIV_4, 0);
    wd1.setHP(PI_DIV_4 + PI_DIV_8, 0);
    wind_dir.set(wd0.x, wd0.z, wd1.x, wd1.z).mul(0.5f).add(0.5f).mul(255.f);
    u32 i_offset, v_offset;
    u32 C0 = color_rgba(iFloor(wind_dir.x), iFloor(wind_dir.y), iFloor(wind_dir.w), iFloor(wind_dir.z));
    u32 C1 = color_rgba(iFloor(env.CurrentEnv.clouds_color.x * 255.f), iFloor(env.CurrentEnv.clouds_color.y * 255.f),
        iFloor(env.CurrentEnv.clouds_color.z * 255.f), iFloor(env.CurrentEnv.clouds_color.w * 255.f));

    // Fill index buffer
    u16* pib = RImplementation.Index.Lock(env.CloudsIndices.size(), i_offset);
    CopyMemory(pib, &env.CloudsIndices.front(), env.CloudsIndices.size() * sizeof(u16));
    RImplementation.Index.Unlock(env.CloudsIndices.size());

    // Fill vertex buffer
    v_clouds* pv = (v_clouds*)RImplementation.Vertex.Lock(env.CloudsVerts.size(), clouds_geom.stride(), v_offset);
    for (auto it = env.CloudsVerts.begin(); it != env.CloudsVerts.end(); ++it, pv++)
        pv->set(*it, C0, C1);
    RImplementation.Vertex.Unlock(env.CloudsVerts.size(), clouds_geom.stride());

    // Render
    RCache.set_xform_world(mXFORM);
    RCache.set_Geometry(clouds_geom);
    RCache.set_Shader(clouds_sh);
    RCache.set_Textures(&clouds_r_textures);
    RCache.Render(D3DPT_TRIANGLELIST, v_offset, 0, env.CloudsVerts.size(), i_offset, env.CloudsIndices.size() / 3);

    RImplementation.rmNormal(RCache);
}

void dxEnvironmentRender::OnDeviceCreate()
{
    if (GEnv.isDedicatedServer)
        return;

    if (RImplementation.o.ffp)
    {
        // XXX: We need better blender with multitexturing
        // to properly blend two textures.
        // Currently, it just suddenly changes.
        sh_2sky.create("sky\\skydome", "skybox_2t");
    }
    else
    {
        CBlender_skybox b_skybox;
        sh_2sky.create(&b_skybox, "skybox_2t");
    }
    sh_2geom.create(v_skybox_fvf, RImplementation.Vertex.Buffer(), RImplementation.Index.Buffer());
    clouds_sh.create("clouds", "null");
    clouds_geom.create(v_clouds_fvf, RImplementation.Vertex.Buffer(), RImplementation.Index.Buffer());

    const auto& sky2_constants = sh_2sky->E[0]->passes[0]->constants;
    const auto& clouds_constants = clouds_sh->E[0]->passes[0]->constants;

    // Just let texture stages be 0 if constants are missing
    if (sky2_constants)
    {
        if (const auto C = sky2_constants->get(c_ssky0)._get())
            tsky0_tstage = C->samp.index;

        if (const auto C = sky2_constants->get(c_ssky1)._get())
            tsky1_tstage = C->samp.index;
    }
    if (clouds_constants)
    {
        if (const auto C = clouds_constants->get(c_sclouds0)._get())
            tclouds0_tstage = C->samp.index;

        if (const auto C = clouds_constants->get(c_sclouds1)._get())
            tclouds1_tstage = C->samp.index;
    }

    const bool r2 = RImplementation.GenerationIsR2OrHigher();
    tonemap_tstage_2sky = sh_2sky->E[0]->passes[0]->T->find_texture_stage(r2_RT_luminance_cur, r2);
    tonemap_tstage_clouds = clouds_sh->E[0]->passes[0]->T->find_texture_stage(r2_RT_luminance_cur, r2);
}

void dxEnvironmentRender::OnDeviceDestroy()
{
    sky_r_textures.clear();
    clouds_r_textures.clear();

#if defined(USE_DX11)
    tsky0->surface_set(nullptr);
    tsky1->surface_set(nullptr);
    t_envmap_0->surface_set(nullptr);
    t_envmap_1->surface_set(nullptr);
    tonemap->surface_set(nullptr);
#elif defined(USE_OGL)
    tsky0->surface_set(GL_TEXTURE_CUBE_MAP, 0);
    tsky1->surface_set(GL_TEXTURE_CUBE_MAP, 0);
    t_envmap_0->surface_set(GL_TEXTURE_CUBE_MAP, 0);
    t_envmap_1->surface_set(GL_TEXTURE_CUBE_MAP, 0);
#if defined(USE_VK)
    g_vk_env_single = false;
    vk_env_blend_reset();
#endif
    tonemap->surface_set(GL_TEXTURE_CUBE_MAP, 0);
#else
#   error No graphics API slected or defined!
#endif

    sh_2sky.destroy();
    sh_2geom.destroy();
    clouds_sh.destroy();
    clouds_geom.destroy();

    tsky0_tstage = 0;
    tsky1_tstage = 0;
    tclouds0_tstage = 0;
    tclouds1_tstage = 0;
    tonemap_tstage_2sky = u32(-1);
    tonemap_tstage_clouds = u32(-1);
}
} // namespace xray::render::RENDER_NAMESPACE
