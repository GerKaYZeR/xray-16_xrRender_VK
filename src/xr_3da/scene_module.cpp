// Своя сцена без игры: параметр запуска «-scene имя». Грузит уровень, собранный в SDK (levels/имя), и даёт по нему летать.
// Ни одного файла Сталкера не нужно. Камера, лампы и солнце -- из level.ltx, погода -- из своей папки уровня.
#include "stdafx.h"
#include "scene_module.h"

#include "xrCDB/xrCDB.h"
#include "xrEngine/CameraManager.h"
#include "xrEngine/CustomHUD.h"
#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Level.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/ILoadingScreen.h"
#include "xrEngine/IRenderable.h"
#include "xrEngine/Render.h"
#include "Include/xrRender/Kinematics.h"
#include "xrCDB/ISpatial.h"
#include "xrMaterialSystem/GameMtlLib.h"
#include "xrEngine/StringTable/StringTable.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_input.h"

namespace
{
class SceneHud final : public CCustomHUD
{
public:
    void OnEvent(EVENT, u64, u64) override {}
    void OnUIReset() override {}
    void Render_First(u32) override {}
    void Render_Last(u32) override {}
    void OnFrame() override {}
    void Load() override {}
    void OnDisconnected() override {}
    void OnConnected() override {}
    void RenderActiveItemUI() override {}
    bool RenderActiveItemUIQuery() override { return false; }
    void net_Relcase(IGameObject*) override {}
};

class SceneMenu final : public IMainMenu
{
public:
    void Activate(bool) override {}
    bool IsActive() const override { return false; }
    bool CanSkipSceneRendering() override { return false; }
    void DestroyInternal(bool) override {}
};

class SceneLoading final : public ILoadingScreen
{
public:
    void Initialize() override {}
    bool IsShown() const override { return shown; }
    void Show(bool show) override { shown = show; }
    void Update(int, int) override {}
    void Draw() override {}
    void SetLevelLogo(const char*) override {}
    void SetStageTitle(const char*) override {}
    void SetStageTip(const char*, const char*, const char*) override {}

private:
    bool shown{};
};

// Живой предмет сцены: ходит по кругу или вертится на месте.
class SceneMover final : public SpatialBase, public RenderableBase
{
public:
    SceneMover(const CInifile& scene, pcstr section) : SpatialBase(g_pGamePersistent->SpatialSpace),
        center(scene.r_fvector3(section, "position")), spin(deg2rad(scene.r_float(section, "spin"))), orbit(scene.r_float(section, "orbit"))
    {
        spatial.type = STYPE_RENDERABLE;
        renderable.visual = GEnv.Render->model_Create(scene.r_string(section, "visual"));
        update();
        spatial_register();
    }
    ~SceneMover() override { spatial_unregister(); }

    void update()
    {
        const float turn = spin * Device.fTimeGlobal;
        renderable.xform.rotateY(-turn);
        renderable.xform.c.set(center.x + orbit * _cos(turn), center.y, center.z + orbit * _sin(turn));
        const Fsphere& ball = renderable.visual->getVisData().sphere;
        renderable.xform.transform_tiny(spatial.sphere.P, ball.P);
        spatial.sphere.R = ball.R;
        if (spatial.node_ptr)
            spatial_move();
    }

    IRenderable* dcast_Renderable() override { return this; }
    bool renderable_ShadowGenerate() override { return true; }
    bool renderable_ShadowReceive() override { return true; }
    void renderable_Render(u32 context_id, IRenderable* root) override
    {
        if (IKinematics* bones = renderable.visual->dcast_PKinematics())
            bones->CalculateBones(TRUE);
        GEnv.Render->add_Visual(context_id, root, renderable.visual, renderable.xform);
    }

private:
    Fvector center;
    float spin, orbit;
};

class SceneLevel final : public IGame_Level
{
public:
    SceneLevel() { pHUD = xr_new<SceneHud>(); }
    ~SceneLevel() override
    {
        lights.clear();
        for (SceneMover*& mover : movers)
            xr_delete(mover);
        xr_delete(pHUD);
    }

    shared_str name() const override { return level; }
    void GetLevelInfo(CServerInfo*) override {}
    void OnEvent(EVENT, u64, u64) override {}

    bool net_Start(const char* server, const char*) override
    {
        string256 folder;
        _GetItem(server, 0, folder, '/');
        level = folder;
        const int id = g_pGamePersistent->Level_ID(folder, "1.0", true);
        R_ASSERT3(id >= 0, "Нет такой сцены в папке levels", folder);
        Load(u32(id));

        const auto& scene = *pLevel;
        position = scene.r_fvector3("scene", "camera_position");
        scene.r_fvector3("scene", "camera_direction").getHP(yaw, pitch);
        fov = scene.r_float("scene", "fov");
        const u32 count = scene.r_u32("scene", "lights");
        for (u32 i = 0; i < count; ++i)
        {
            string64 section;
            xr_sprintf(section, "light_%u", i);
            const Fvector c = scene.r_fvector3(section, "color");
            ref_light l = GEnv.Render->light_create();
            l->set_type(IRender_Light::POINT);
            l->set_shadow(true);
            l->set_position(scene.r_fvector3(section, "position"));
            l->set_range(scene.r_float(section, "range"));
            l->set_color(c.x, c.y, c.z);
            l->set_active(true);
            lights.push_back(l);
        }
        for (u32 i = 0; i < scene.r_u32("scene", "movers"); ++i)
        {
            string64 section;
            xr_sprintf(section, "mover_%u", i);
            movers.push_back(xr_new<SceneMover>(scene, section));
        }
        g_pGamePersistent->Environment().SetWeather("default", true);
        if (scene.line_exist("scene", "wet") && scene.r_bool("scene", "wet"))
            Console->Execute("r1p_wet 2");
        camera();
        GEnv.Render->ResourcesDeferredUpload();
        Msg("* Сцена %s: ламп %u", folder, count);
        return true;
    }

    void net_Load(const char*) override {}
    void net_Save(const char*) override {}
    void net_Update() override {}
    void Load_GameSpecific_CFORM(CDB::TRI*, u32) override {}
    void Load_GameSpecific_CFORM_Serialize(IWriter&) override {}
    bool Load_GameSpecific_CFORM_Deserialize(IReader&) override { return true; }
    void Load_GameSpecific_CFORM_SetMaterials(CDB::TRI*, u32, xr_map<u16, shared_str>&) override {}
    shared_str OpenDemoFile(const char*) override { return ""; }
    void net_StartPlayDemo() override {}

    u64 GetEnvironmentGameTime() const override { return u64(GetEnvironmentGameDayTimeSec() * 1000.f); }
    float GetEnvironmentTimeFactor() const override { return 1.f; }
    void SetEnvironmentTimeFactor(float) override {}
    void SetEnvironmentGameTimeFactor(u64 const&, float const&) override {}
    float GetEnvironmentGameDayTimeSec() const override { return 12.f * 3600.f; }

    void OnFrame() override
    {
        const auto key = [&](int dik) { return IR_GetKeyState(dik) ? 1.f : 0.f; };
        Fvector forward, right, move;
        forward.setHP(yaw, pitch);
        right.crossproduct(Fvector{ 0.f, 1.f, 0.f }, forward).normalize_safe();
        move.mul(forward, key(SDL_SCANCODE_W) - key(SDL_SCANCODE_S));
        move.mad(right, key(SDL_SCANCODE_D) - key(SDL_SCANCODE_A));
        move.y += key(SDL_SCANCODE_E) - key(SDL_SCANCODE_Q);
        position.mad(move, Device.fTimeDelta * (key(SDL_SCANCODE_LSHIFT) > 0.f ? 12.f : 4.f));
        for (SceneMover* mover : movers)
            mover->update();
        g_pGamePersistent->Environment().SetGameTime(GetEnvironmentGameDayTimeSec(), 1.f);
        camera();
        IGame_Level::OnFrame();
    }

    void IR_OnMouseMove(int dx, int dy) override
    {
        const float k = 0.0025f * psMouseSens / 0.12f;
        yaw -= float(dx) * k;
        pitch = clampr(pitch - float(dy) * k, -1.5f, 1.5f);
    }

    void IR_OnKeyboardPress(int dik) override
    {
        if (dik == SDL_SCANCODE_ESCAPE)
            Console->Execute("quit");
        else if (dik == SDL_SCANCODE_GRAVE)
            Console->Show();
    }

private:
    void camera()
    {
        Fvector forward, right, up;
        forward.setHP(yaw, pitch);
        right.crossproduct(Fvector{ 0.f, 1.f, 0.f }, forward).normalize_safe();
        up.crossproduct(forward, right).normalize_safe();
        Cameras().Update(position, forward, up, fov, 1.f, g_pGamePersistent->Environment().CurrentEnv.far_plane, 0);
    }

    shared_str level;
    Fvector position{};
    float yaw{}, pitch{}, fov{ 67.f };
    xr_vector<ref_light> lights;
    xr_vector<SceneMover*> movers;
};

class ScenePersistent final : public IGame_Persistent
{
public:
    ScenePersistent()
    {
        m_pMainMenu = xr_new<SceneMenu>();
        m_pLoadingScreen = xr_new<SceneLoading>();
    }
    ~ScenePersistent() override
    {
        xr_delete(m_pMainMenu);
        xr_delete(m_pLoadingScreen);
    }
    IGame_Level* CreateLevel() override { return xr_new<SceneLevel>(); }
    void DestroyLevel(IGame_Level*& level) override { xr_delete(level); }
    void OnFrame() override
    {
        if (!g_pGameLevel || !g_pGameLevel->bReady)
            return;
        Environment().OnFrame();
    }
};
} // namespace

void SceneModule::initialize(Factory_Create*&, Factory_Destroy*&) 
{
    StringTable().Init();
    GMLib.Load();
}
void SceneModule::finalize() 
{
    GMLib.Unload();
    StringTable().Destroy();
}
IGame_Persistent* SceneModule::create_persistent() { return xr_new<ScenePersistent>(); }
void SceneModule::destroy_persistent(IGame_Persistent*& persistent) { xr_delete(persistent); }

SceneModule sceneModule;
