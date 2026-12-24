#include "StdAfx.h"
#include "game_cl_mp.h"
#include "UIMainIngameWnd.h"
#include "weaponBM16.h"
#include "xrEngine/touch_ui_xform.h"
#include "UIMessagesWindow.h"
#include "UIChatWnd.h"
#include "UIGameCustom.h"
#include "UIZoneMap.h"
#include "Actor.h"
#include "ActorCondition.h"
#include "EntityCondition.h"
#include "CustomOutfit.h"
#include "ActorHelmet.h"
#include "PDA.h"
#include "xrServerEntities/character_info.h"
#include "Inventory.h"
#include "UIGameSP.h"
#include "WeaponMagazined.h"
#include "WeaponCustomPistol.h"
#include "WeaponMagazinedWGrenade.h"
#include "CustomDetector.h"
#include "Missile.h"
#include "Grenade.h"
#include "xrServerEntities/xrServer_Objects_ALife.h"
#include "alife_simulator.h"
#include "alife_object_registry.h"
#include "game_cl_base.h"
#include "Level.h"
#include "seniority_hierarchy_holder.h"
#include "date_time.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"
#include "xrEngine/LightAnimLibrary.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/xr_input.h"
#include "Torch.h"
#include "Car.h"
#include "CharacterPhysicsSupport.h"
#include "PHMovementControl.h"
#include "xrPhysics/IPHCapture.h"
#endif
#include "UIInventoryUtilities.h"
#include "UIHelper.h"
#include "UIMotionIcon.h"
#include "UIXmlInit.h"
#include "UIPdaMsgListItem.h"
#include "UIPdaWnd.h"
#include "alife_registry_wrappers.h"
#ifdef DEBUG
#include "attachable_item.h"
#include "xrEngine/xr_input.h"
#endif
#include "xrUICore/ScrollView/UIScrollView.h"
#include "map_hint.h"
#include "game_news.h"
#include "static_cast_checked.hpp"
#include "game_cl_capture_the_artefact.h"
#include "UIHudStatesWnd.h"
#include "UIActorMenu.h"
#include "xrUICore/ProgressBar/UIProgressShape.h"
#include "UIArtefactPanel.h"
#include "eatable_item.h"
#include "xrServerEntities/clsid_game.h"

#include "Include/xrRender/Kinematics.h"
#include "xrScriptEngine/script_engine.hpp"
#include "ai/stalker/ai_stalker.h"
#include "ai/monsters/basemonster/base_monster.h"
#include "UIGameTutorial.h"

using namespace InventoryUtilities;

// BOOL		g_old_style_ui_hud			= FALSE;

static constexpr pcstr MAININGAME_XML = "maingame.xml";
extern bool g_xrmpe_mode;

CUIMainIngameWnd::CUIMainIngameWnd()
    : CUIWindow(CUIMainIngameWnd::GetDebugType()), UIZoneMap(xr_new<CUIZoneMap>()) {}

extern CUIProgressShape* g_MissileForceShape;

CUIMainIngameWnd::~CUIMainIngameWnd()
{
    DestroyFlashingIcons();
    xr_delete(UIZoneMap);
    HUD_SOUND_ITEM::DestroySound(m_contactSnd);
    xr_delete(g_MissileForceShape);
    xr_delete(UIWeaponJammedIcon);
    xr_delete(UIInvincibleIcon);
    xr_delete(UIArtefactIcon);
    xr_delete(UIArtefactPanel);
}

void CUIMainIngameWnd::Init()
{
    ZoneScoped;

    CUIXml uiXml;
#if defined(XR_PLATFORM_ANDROID)
    // xrMPE: худ как на ПК -- разметка мода (maingame.xml, а не maingame_16.xml игры) в пикселях экрана 1080p.
    m_xrmpe_hud = g_xrmpe_mode && !IsGameTypeSingle() &&
        uiXml.Load(CONFIG_PATH, "ui" DELIMITER "maingame.xml", false);
    if (m_xrmpe_hud)
    {
        uiXml.m_pixel_layout = true;
        Msg("* xrMPE: худ мода: maingame.xml в пикселях 1080p");
    }
    else
#endif
        uiXml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, MAININGAME_XML);

    CUIXmlInit::InitWindow(uiXml, "main", 0, this);

    Enable(false);

    //	AttachChild					(&UIStaticHealth);	xml_init.InitStatic			(uiXml, "static_health", 0,
    //&UIStaticHealth);
    //	AttachChild					(&UIStaticArmor);	xml_init.InitStatic			(uiXml, "static_armor", 0,
    //&UIStaticArmor);
    //	AttachChild					(&UIWeaponBack);
    //	xml_init.InitStatic			(uiXml, "static_weapon", 0, &UIWeaponBack);

    /*	UIWeaponBack.AttachChild	(&UIWeaponSignAmmo);
	xml_init.InitStatic			(uiXml, "static_ammo", 0, &UIWeaponSignAmmo);
	UIWeaponSignAmmo.SetEllipsis	(CUIStatic::eepEnd, 2);

	UIWeaponBack.AttachChild	(&UIWeaponIcon);
	xml_init.InitStatic			(uiXml, "static_wpn_icon", 0, &UIWeaponIcon);
	UIWeaponIcon.SetShader		(GetEquipmentIconsShader());
	UIWeaponIcon_rect			= UIWeaponIcon.GetWndRect();
*/ //---------------------------------------------------------
    UIPickUpItemIcon = UIHelper::CreateStatic(uiXml, "pick_up_item", this);
    UIPickUpItemIcon->SetShader(GetEquipmentIconsShader());

    m_iPickUpItemIconWidth = UIPickUpItemIcon->GetWidth();
    m_iPickUpItemIconHeight = UIPickUpItemIcon->GetHeight();
    m_iPickUpItemIconX = UIPickUpItemIcon->GetWndRect().left;
    m_iPickUpItemIconY = UIPickUpItemIcon->GetWndRect().top;
    //---------------------------------------------------------

    // Подсказки, которые возникают при наведении прицела на объект
    UIStaticQuickHelp = UIHelper::CreateStatic(uiXml, "quick_info", this);

    uiXml.SetLocalRoot(uiXml.GetRoot());

    m_UIIcons = UIHelper::CreateScrollView(uiXml, "icons_scroll_view", this);

    m_ind_bleeding = UIHelper::CreateStatic(uiXml, "indicator_bleeding", this, false);
    m_ind_radiation = UIHelper::CreateStatic(uiXml, "indicator_radiation", this, false);
    m_ind_starvation = UIHelper::CreateStatic(uiXml, "indicator_starvation", this, false);
    m_ind_weapon_broken = UIHelper::CreateStatic(uiXml, "indicator_weapon_broken", this, false);
    m_ind_helmet_broken = UIHelper::CreateStatic(uiXml, "indicator_helmet_broken", this, false);
    m_ind_outfit_broken = UIHelper::CreateStatic(uiXml, "indicator_outfit_broken", this, false);
    m_ind_overweight = UIHelper::CreateStatic(uiXml, "indicator_overweight", this, false);

    if ((m_ind_boost_psy = UIHelper::CreateStatic(uiXml, "indicator_booster_psy", this, false)))
        m_ind_boost_psy->Show(false);

    if ((m_ind_boost_radia = UIHelper::CreateStatic(uiXml, "indicator_booster_radia", this, false)))
        m_ind_boost_radia->Show(false);

    if ((m_ind_boost_chem = UIHelper::CreateStatic(uiXml, "indicator_booster_chem", this, false)))
        m_ind_boost_chem->Show(false);

    if ((m_ind_boost_wound = UIHelper::CreateStatic(uiXml, "indicator_booster_wound", this, false)))
        m_ind_boost_wound->Show(false);

    if ((m_ind_boost_weight = UIHelper::CreateStatic(uiXml, "indicator_booster_weight", this, false)))
        m_ind_boost_weight->Show(false);

    if ((m_ind_boost_health = UIHelper::CreateStatic(uiXml, "indicator_booster_health", this, false)))
        m_ind_boost_health->Show(false);

    if ((m_ind_boost_power = UIHelper::CreateStatic(uiXml, "indicator_booster_power", this, false)))
        m_ind_boost_power->Show(false);

    if ((m_ind_boost_rad = UIHelper::CreateStatic(uiXml, "indicator_booster_rad", this, false)))
        m_ind_boost_rad->Show(false);

    // Загружаем иконки
    /*	if ( IsGameTypeSingle() )
        {
            xml_init.InitStatic		(uiXml, "starvation_static", 0, &UIStarvationIcon);
            UIStarvationIcon.Show	(false);

    //		xml_init.InitStatic		(uiXml, "psy_health_static", 0, &UIPsyHealthIcon);
    //		UIPsyHealthIcon.Show	(false);
        }
    */
    UIWeaponJammedIcon = UIHelper::CreateStatic(uiXml, "weapon_jammed_static", NULL);
    UIWeaponJammedIcon->Show(false);

    //	xml_init.InitStatic			(uiXml, "radiation_static", 0, &UIRadiaitionIcon);
    //	UIRadiaitionIcon.Show		(false);

    //	xml_init.InitStatic			(uiXml, "wound_static", 0, &UIWoundIcon);
    //	UIWoundIcon.Show			(false);

    UIInvincibleIcon = UIHelper::CreateStatic(uiXml, "invincible_static", NULL);
    UIInvincibleIcon->Show(false);

    if ((GameID() == eGameIDArtefactHunt) || (GameID() == eGameIDCaptureTheArtefact))
    {
        UIArtefactIcon = UIHelper::CreateStatic(uiXml, "artefact_static", NULL);
        UIArtefactIcon->Show(false);
    }

    const static shared_str warningStrings[7] = {"jammed", "radiation", "wounds", "starvation", "fatigue",
        "invincible", "artefact"};

    // Загружаем пороговые значения для индикаторов
    EWarningIcons j = ewiWeaponJammed;
    while (j < ewiInvincible)
    {
        // Читаем данные порогов для каждого индикатора
        shared_str cfgRecord =
            pSettings->r_string("main_ingame_indicators_thresholds", warningStrings[static_cast<int>(j) - 1].c_str());
        u32 count = _GetItemCount(cfgRecord.c_str());

        char singleThreshold[8];
        float f = 0;
        for (u32 k = 0; k < count; ++k)
        {
            _GetItem(cfgRecord.c_str(), k, singleThreshold);
            sscanf(singleThreshold, "%f", &f);

            m_Thresholds[j].push_back(f);
        }

        j = static_cast<EWarningIcons>(j + 1);
    }

    // Flashing icons initialize
    uiXml.SetLocalRoot(uiXml.NavigateToNode("flashing_icons"));
    InitFlashingIcons(&uiXml);

    uiXml.SetLocalRoot(uiXml.GetRoot());

    UIMotionIcon = xr_new<CUIMotionIcon>();
    UIMotionIcon->SetAutoDelete(true);
    bool attachedToMinimap = UIMotionIcon->Init();
#if defined(XR_PLATFORM_ANDROID)
    if (m_xrmpe_hud)
        attachedToMinimap = false; // прямоугольная мини-карта мода без кольца шума
#endif

    //индикаторы
    UIZoneMap->Init(attachedToMinimap);

    if (attachedToMinimap)
    {
        UIZoneMap->MapFrame().AttachChild(UIMotionIcon);
        UIMotionIcon->AttachToMinimap(UIZoneMap->MapFrame().GetWndRect());
    }
    else
    {
        AttachChild(UIMotionIcon);
#if defined(XR_PLATFORM_ANDROID)
        if (m_xrmpe_hud)
            UIMotionIcon->Show(false);
#endif
    }

    UIStaticDiskIO = UIHelper::CreateStatic(uiXml, "disk_io", this);

    if (IsGameTypeSingle() && uiXml.NavigateToNode("artefact_panel", 0))
    {
        UIArtefactPanel = xr_new<CUIArtefactPanel>();
        UIArtefactPanel->InitFromXML(uiXml, "artefact_panel", 0);
        this->AttachChild(UIArtefactPanel);
    }

    m_ui_hud_states = xr_new<CUIHudStatesWnd>();
    m_ui_hud_states->SetAutoDelete(true);
    AttachChild(m_ui_hud_states);
    m_ui_hud_states->InitFromXml(uiXml, "hud_states");

    int i = 0;
    while (true)
    {
        string32 path;
        xr_sprintf(path, m_xrmpe_hud ? "quick_slot_%d" : "quick_slot%d", i);

        CUIStatic* slot = UIHelper::CreateStatic(uiXml, path, this, false);
        if (!slot)
            break;

        xr_strcat(path, ":counter");
        CUIStatic* counter_static = UIHelper::CreateStatic(uiXml, path, slot);
        m_quick_slots_counters.push_back(counter_static);

        m_quick_slots_icons.push_back(slot);

        if (m_xrmpe_hud)
        {
            xr_sprintf(path, "quick_slot_%d:icon", i);
            m_quick_slots_item_icons.push_back(UIHelper::CreateStatic(uiXml, path, slot, false));
        }

        if (!m_xrmpe_hud)
        {
            xr_sprintf(path, "quick_slot%d_text", i);
            m_quick_slots_texts.emplace_back(UIHelper::CreateStatic(uiXml, path, this));
        }

        i++;
    }

#if defined(XR_PLATFORM_ANDROID)
    if (m_xrmpe_hud)
    {
        // Быстрые слоты как у мода: аптечка, бинт, антирад, еда -- пока игрок не назначил свои
        static const pcstr defaults[4] = { "medkit", "bandage", "antirad", "conserva" };
        for (int q = 0; q < 4; ++q)
            if (!ACTOR_DEFS::g_quick_use_slots[q][0] && pSettings->section_exist(defaults[q]))
                xr_strcpy(ACTOR_DEFS::g_quick_use_slots[q], defaults[q]);
    }
#endif

    HUD_SOUND_ITEM::LoadSound("maingame_ui", "snd_new_contact", m_contactSnd, SOUND_TYPE_IDLE);
}

float UIStaticDiskIO_start_time = 0.0f;
void CUIMainIngameWnd::Draw()
{
    ZoneScoped;

    CActor* pActor = smart_cast<CActor*>(Level().CurrentViewEntity());

    // show IO icon
    bool IOActive = (FS.dwOpenCounter > 0);
    if (IOActive)
        UIStaticDiskIO_start_time = Device.fTimeGlobal;

    if ((UIStaticDiskIO_start_time + 1.0f) < Device.fTimeGlobal)
        UIStaticDiskIO->Show(false);
    else
    {
        u32 alpha = clampr(iFloor(255.f * (1.f - (Device.fTimeGlobal - UIStaticDiskIO_start_time) / 1.f)), 0, 255);
        UIStaticDiskIO->Show(true);
        UIStaticDiskIO->SetTextureColor(color_rgba(255, 255, 255, alpha));
    }
    FS.dwOpenCounter = 0;
#if defined(XR_PLATFORM_ANDROID)
    // Дискета обращения к диску: при худе наверху её нет совсем, при худе внизу -- как была (решение пользователя 4.10).
    if (UIStaticDiskIO && TouchHudUpT() > 0.5f)
        UIStaticDiskIO->Show(false);
#endif

    if (!IsGameTypeSingle())
    {
        float luminocity = smart_cast<CGameObject*>(Level().CurrentEntity())->ROS()->get_luminocity();
        float power = log(luminocity > .001f ? luminocity : .001f) * (1.f /*luminocity_factor*/);
        luminocity = exp(power);

        static float cur_lum = luminocity;
        cur_lum = luminocity * 0.01f + cur_lum * 0.99f;
        UIMotionIcon->SetLuminosity((s16)iFloor(cur_lum * 100.0f));
    }
    if (!pActor || !pActor->g_Alive())
        return;

    UIMotionIcon->SetNoise((s16)(0xffff & iFloor(pActor->m_snd_noise * 100.0f)));

#if defined(XR_PLATFORM_ANDROID)
    // Привязанные к миникарте шкалы шума и заметности рисует сама миникарта (дочернее окно рамки) -- с её размером
    // из редактора. Отдельный рисунок здесь шёл без масштаба: при уменьшенной миникарте рядом с кольцом висела
    // вторая, крупная дуга шума (21.10, Poco F5).
    if (UIMotionIcon->GetParent() == this)
        UIMotionIcon->Draw();
#else
    UIMotionIcon->Draw();
#endif

    UIZoneMap->visible = true;
#if defined(XR_PLATFORM_ANDROID)
    if (m_xrmpe_hud)
        UIZoneMap->Render();
    else
        DrawZoneMap();
    // Худ справа внизу рисуется отдельно -- со своим размером и прозрачностью.
    const bool hud_states = !m_xrmpe_hud && m_ui_hud_states && m_ui_hud_states->IsShown();
    if (hud_states)
        m_ui_hud_states->Show(false);
#else
    UIZoneMap->Render();
#endif

    bool tmp = UIMotionIcon->IsShown();
    UIMotionIcon->Show(false);
    CUIWindow::Draw();
    UIMotionIcon->Show(tmp);
#if defined(XR_PLATFORM_ANDROID)
    if (hud_states)
    {
        m_ui_hud_states->Show(true);
        DrawHudStates();
    }
#endif

    RenderQuickInfos();
}

void CUIMainIngameWnd::SetMPChatLog(CUIWindow* pChat, CUIWindow* pLog)
{
    m_pMPChatWnd = pChat;
    m_pMPLogWnd = pLog;
}

#if defined(XR_PLATFORM_ANDROID)
// Тип патрона по имени секции -- для значка на кнопке "ОГОНЬ". Калибр в
// имени секции держится со времён SoC (ammo_<калибр>_<вариант>), поэтому
// достаточно найти подстроку, не разбирая имя целиком.
//
// Та же функция берёт и патрон подствольника: пока он в режиме гранатомёта,
// CWeaponMagazinedWGrenade меняет местами m_ammoTypes и m_ammoTypes2
// (WeaponMagazinedWGrenade.cpp, GrenadeMode), и m_ammoTypes[m_ammoType] сам
// собой начинает называть не патрон, а гранату -- разбирать это отдельно
// не пришлось.
extern ENGINE_API int g_touch_log;

// Кнопки «Аптечка», «Бинт», «Антирад», «Еда» (решение пользователя 24.10). Предмет используется тем же путём,
// что «Использовать» в инвентаре (событие и звук), с надписью «Использован предмет» как у быстрых слотов.
// Антирад: сначала антирад, нет -- водка, нет ни того, ни другого -- ничего. Еда: на сколько проголодался --
// столько и ест: самая слабая еда, которой хватит утолить голод (хорошую не тратит зря); не хватит никакой --
// самая сытная. Сыт -- ничего.
static float touch_item_float(PIItem it, pcstr key)
{
    const shared_str& sect = it->object().cNameSect();
    return pSettings->line_exist(sect, key) ? pSettings->r_float(sect, key) : 0.f;
}

static bool touch_section_has(PIItem it, pcstr part) { return strstr(it->object().cNameSect().c_str(), part) != nullptr; }

static void TouchQuickUse(CActor* actor, EGameActions command)
{
    CInventory& inv = actor->inventory();
    PIItem pick = nullptr;
    if (command == kUSE_MEDKIT || command == kUSE_BANDAGE)
    {
        pick = inv.item(command == kUSE_BANDAGE ? CLSID_IITEM_BANDAGE : CLSID_IITEM_MEDKIT);
        // Не у всякой игры или мода аптечка -- класс II_MEDKI: тогда ищем по имени секции
        // (medkit, medkit_army, bandage...), как для антирада и еды ниже.
        if (!pick)
        {
            pcstr part = command == kUSE_BANDAGE ? "bandage" : "medkit";
            for (PIItem it : inv.m_all)
                if (it && smart_cast<CEatableItem*>(it) && it->Useful() && touch_section_has(it, part))
                {
                    pick = it;
                    break;
                }
        }
    }
    else if (command == kCUSTOM14)
    {
        PIItem vodka = nullptr;
        for (PIItem it : inv.m_all)
        {
            if (!it || !smart_cast<CEatableItem*>(it))
                continue;
            if (it->object().CLS_ID == CLSID_IITEM_ANTIRAD || touch_section_has(it, "antirad"))
            {
                pick = it;
                break;
            }
            if (!vodka && touch_section_has(it, "vodka"))
                vodka = it;
        }
        if (!pick)
            pick = vodka;
    }
    else if (command == kCUSTOM15)
    {
        const float need = 1.f - actor->conditions().GetSatiety();
        if (need > 0.01f)
        {
            PIItem enough = nullptr, best = nullptr;
            float enough_v = flt_max, best_v = 0.f;
            for (PIItem it : inv.m_all)
            {
                if (!it || !smart_cast<CEatableItem*>(it))
                    continue;
                // Еда -- то, что утоляет голод; не водка, не энергетик и не лекарства.
                if (it->object().CLS_ID == CLSID_IITEM_MEDKIT || it->object().CLS_ID == CLSID_IITEM_BANDAGE ||
                    it->object().CLS_ID == CLSID_IITEM_ANTIRAD || touch_section_has(it, "vodka") ||
                    touch_section_has(it, "energy") || touch_section_has(it, "antirad"))
                    continue;
                const float v = touch_item_float(it, "eat_satiety");
                if (v <= 0.f)
                    continue;
                if (v >= need && v < enough_v)
                {
                    enough = it;
                    enough_v = v;
                }
                if (v > best_v)
                {
                    best = it;
                    best_v = v;
                }
            }
            pick = enough ? enough : best;
        }
    }
    if (!pick)
        return;
    if (IsGameTypeSingle())
        CurrentGameUI()->GetActorMenu().UseItemLikeInventory(pick, actor->ID());
    else
        inv.ClientEat(pick);
    const bool compat = ClearSkyMode || ShadowOfChernobylMode;
    StaticDrawableWrapper* s = CurrentGameUI()->AddCustomStatic("item_used", true, compat ? 3.0f : -1.0f);
    string1024 str;
    strconcat(sizeof(str), str, StringTable().translate("st_item_used").c_str(), ": ", pick->NameItem());
    s->wnd()->SetText(str);
}

static CInput::TouchFireIcon touch_fire_icon_from_ammo_section(const shared_str& sect)
{
    if (sect.size() == 0)
        return CInput::TouchFireIcon::None;

    LPCSTR s = sect.c_str();
    // Своих картинок у части калибров нет, они берут ближайшую по виду:
    // 5.56x45 и .223 (ИЛ86, ГП37 и пр.) -- 5.45, 11.43x23 (Кора, Чёрный ястреб)
    // -- 9x19, лента ПКМ -- 7.62x54, гаусс -- 9x18. Имена секций сверены
    // с ammo_class в configs\weapons\w_*.ltx Clear Sky.
    if (strstr(s, "5.45") || strstr(s, "5.56") || strstr(s, "_223_"))
        return CInput::TouchFireIcon::C545;
    if (strstr(s, "7.62") || strstr(s, "pkm"))  return CInput::TouchFireIcon::C762x54;
    if (strstr(s, "9x39"))  return CInput::TouchFireIcon::C9x39;
    if (strstr(s, "9x19") || strstr(s, "11.43"))  return CInput::TouchFireIcon::C9x19;
    if (strstr(s, "9x18") || strstr(s, "gauss"))  return CInput::TouchFireIcon::C9x18;
    if (strstr(s, "12x70") || strstr(s, "12x76")) return CInput::TouchFireIcon::C1270;
    // Выстрел РПГ-7 в конфигах -- ammo_og-7b, а картинка у него та же, что у
    // гранаты ОГ-7В. Подствольные: ammo_vog-25, ammo_vog-25p, ammo_m209.
    if (strstr(s, "og-7") || strstr(s, "og_7") || strstr(s, "og7"))
        return CInput::TouchFireIcon::GrenadeOG7V;
    if (strstr(s, "vog25r") || strstr(s, "vog_25r") || strstr(s, "vog-25r") || strstr(s, "vog-25p"))
        return CInput::TouchFireIcon::GrenadeVOG25R;
    if (strstr(s, "vog25") || strstr(s, "vog_25") || strstr(s, "vog-25"))
        return CInput::TouchFireIcon::GrenadeVOG25;
    if (strstr(s, "m203") || strstr(s, "m209"))
        return CInput::TouchFireIcon::GrenadeM203;
    return CInput::TouchFireIcon::None;
}

// То же самое для гранаты, которую держат в руке (не патрон -- сам предмет
// в GRENADE_SLOT). В Clear Sky это grenade_f1, grenade_rgd5 и дымовая
// grenade_gd-05 -- у последней своей картинки нет, она берёт РГД-5.
static CInput::TouchFireIcon touch_fire_icon_from_grenade_section(const shared_str& sect)
{
    if (sect.size() == 0)
        return CInput::TouchFireIcon::None;

    LPCSTR s = sect.c_str();
    if (strstr(s, "rgd5") || strstr(s, "rgd_5") || strstr(s, "rgd-5")
        || strstr(s, "gd-05") || strstr(s, "gd5") || strstr(s, "smoke"))
        return CInput::TouchFireIcon::GrenadeRGD5;
    if (strstr(s, "og7v") || strstr(s, "og_7v") || strstr(s, "og-7v"))
        return CInput::TouchFireIcon::GrenadeOG7V;
    if (strstr(s, "f1"))
        return CInput::TouchFireIcon::GrenadeF1;
    return CInput::TouchFireIcon::None;
}
#endif

extern CUISequencer* g_tutorial;
extern CUISequencer* g_tutorial2;

#if defined(XR_PLATFORM_ANDROID)
bool CUIMainIngameWnd::TouchMapFrameRect(Frect& out)
{
    if (!UIZoneMap)
        return false;
    UIZoneMap->MapFrame().GetAbsoluteRect(out);
    return out.width() > 1.f && out.height() > 1.f;
}
#endif

void CUIMainIngameWnd::Update()
{
    ZoneScoped;

    CUIWindow::Update();
    CActor* pActor = smart_cast<CActor*>(Level().CurrentViewEntity());

    if (m_pMPChatWnd)
        m_pMPChatWnd->Update();

    if (m_pMPLogWnd)
        m_pMPLogWnd->Update();

#if defined(XR_PLATFORM_ANDROID)
    // Сетевая игра -- и без живого персонажа: наблюдателю нужны магазин,
    // команда, чат (решение пользователя). Раньше всё это ставилось ниже,
    // после выхода при отсутствии актёра, и у наблюдателя ряд был пуст.
    if (pInput)
    {
        game_cl_mp* mp = g_pGameLevel && !IsGameTypeSingle() ? smart_cast<game_cl_mp*>(&Game()) : nullptr;
        pInput->TouchSetMpAbilities(mp ? mp->TouchMpAbilities() : 0);
        pInput->TouchSetSpectator(mp && (!pActor || !pActor->g_Alive()));
        CUIGameCustom* game_ui = CurrentGameUI();
        CUIChatWnd* chat = game_ui && game_ui->m_pMessagesWnd ? game_ui->m_pMessagesWnd->GetChatWnd() : nullptr;
        pInput->TouchSetChatOpen(chat && chat->IsShown());
        if (!pActor)
        {
            pInput->TouchClearHints();
            pInput->TouchSetWheelAbilities(false, false, false, false, false, false);
            pInput->TouchSetHandsAbilities(false, false);
            pInput->TouchSetFireRepeat(false);
            pInput->TouchSetFireIcon(CInput::TouchFireIcon::None);
            pInput->TouchSetUseIcon(CInput::TouchUseIcon::None);
            pInput->TouchSetVehicle(false);
            for (int i = 0; i < 8; ++i)
                pInput->TouchSetWheelIcon(i, false, Frect());
        }
    }
#endif

    if (!pActor)
        return;

    UIZoneMap->Update();

    //	UIHealthBar.SetProgressPos	(m_pActor->GetfHealth()*100.0f);
    UIMotionIcon->SetPower(pActor->conditions().GetPower() * 100.0f);

#if defined(XR_PLATFORM_ANDROID)
    // Список зон пересобирается каждый кадр: то, что было видно секунду
    // назад, нажимать уже нельзя.
    if (pInput)
    {
        pInput->TouchClearHints();

        // Кнопка, которой нечего делать, на экране только мешает: фонарь
        // есть не у всякого, ночное зрение живёт в шлеме или комбинезоне, а
        // тип патрона и режим огня -- свойства того, что сейчас в руках.
        bool torch = false, drop = false, night = false, ammo = false, firemode = false;
        bool fire_ready = true, launcher = false, can_fire = false, can_aim = false, fire_repeat = false, fire_single = false, fire_combo = false;
        float fire_interval = 0.f;
        bool throwable = false, binoculars = false, knife = false;
        bool torch_on = false, night_on = false;
        u16 active_id = u16(-1);
        CInput::TouchFireIcon fire_icon = CInput::TouchFireIcon::None;
        CInput::TouchUseIcon use_icon = CInput::TouchUseIcon::None;
        bool in_vehicle = false;
        if (CActor* actor = smart_cast<CActor*>(Level().CurrentViewEntity()))
        {
            CInventory& inv = actor->inventory();

            // Кнопка «использовать»: за рулём (и за станковым пулемётом) --
            // рука, ею выходят. Пешком -- облачко у живого собеседника, рука
            // у всего прочего, что можно взять, обыскать или открыть.
            // Собеседник: живой, разговор разрешён -- как у F (ActorUse ->
            // TryToTalk). Подсказку NPC ставят скрипты, у сидящих у костра она
            // пустая, и по ней одной кнопки не было вовсе.
            CInventoryOwner* person = actor->PersonWeLookingAt();
            const CEntityAlive* person_alive =
                person ? smart_cast<const CEntityAlive*>(actor->ObjectWeLookingAt()) : nullptr;
            // Живой мутант (и любое живое существо без разговора): у него действия «использовать» нет,
            // кнопка с рукой на нём только вводила в заблуждение (у трупа -- обыск, там она нужна).
            const CEntityAlive* looked_alive = smart_cast<const CEntityAlive*>(actor->ObjectWeLookingAt());
            // В сетевой игре разговора нет -- кнопки «Поговорить» тоже (решение пользователя 4.10).
            // Рядовой член отряда говорить не хочет и отсылает к лидеру -- но это тоже часть игры (F даёт
            // реплику «поговорите с лидером»), и без кнопки игрок её не услышит. Поэтому «Поговорить» --
            // у всякого живого человека, который нам не враг, а не только у того, с кем разговор открыт.
            const bool friendly_person = person_alive && person_alive->g_Alive() &&
                smart_cast<const CAI_Stalker*>(person_alive) &&
                !smart_cast<const CAI_Stalker*>(person_alive)->is_relation_enemy(actor);
            const bool talk = IsGameTypeSingle() && person && person_alive && person_alive->g_Alive() &&
                (person->IsTalkEnabled() || friendly_person);
            // У трупа мутанта -- ни «Обыскать», ни «Взять»: в Зове Припяти обыска мутантов нет.
            CEntityAlive* looked = smart_cast<CEntityAlive*>(actor->ObjectWeLookingAt());
            const bool dead_monster = looked && !looked->g_Alive() && smart_cast<CBaseMonster*>(looked);
            if (actor->Holder())
                use_icon = CInput::TouchUseIcon::Hand;
            // Тащит труп (или предмет): той же кнопкой его бросают, как F на ПК.
            else if (actor->character_physics_support() && actor->character_physics_support()->movement() &&
                actor->character_physics_support()->movement()->PHCapture() &&
                actor->character_physics_support()->movement()->PHCapture()->Holding())
                use_icon = CInput::TouchUseIcon::Hand;
            else if (talk)
                use_icon = CInput::TouchUseIcon::Talk;
            // Живой, но говорить сейчас нельзя (оружие в руках, враг, занят):
            // F с ним ничего не сделает, хотя подсказка действия у него стоит.
            else if (dead_monster)
                use_icon = CInput::TouchUseIcon::None;
            else if (actor->GetDefaultActionForObject() && !(person_alive && person_alive->g_Alive()) &&
                !(looked_alive && looked_alive->g_Alive()))
                use_icon = CInput::TouchUseIcon::Hand;
            else if (m_pPickUpItem)
                use_icon = CInput::TouchUseIcon::Hand;
            // Подсказка-туториал, которую закрывает «использовать» (место сна, осмотр вертолёта, Запорожец):
            // кнопка на экране и нажимаемая надпись. У места сна -- картинка кровати, у прочих -- рука.
            if (use_icon == CInput::TouchUseIcon::None)
            {
                Frect tip;
                bool tutorial_use = false;
                for (CUISequencer* t : { g_tutorial, g_tutorial2 })
                    if (t && t->TouchUseHint(tip))
                    {
                        tutorial_use = true;
                        break;
                    }
                if (tutorial_use)
                {
                    // Зона чуть больше самой надписи -- палец шире строки.
                    const float pad = 0.25f * (tip.bottom - tip.top);
                    tip.set(tip.left, tip.top - pad, tip.right, tip.bottom + pad);
                    use_icon = g_touch_sleep_tutorial ? CInput::TouchUseIcon::Sleep : CInput::TouchUseIcon::Hand;
                    pInput->TouchAddHint(tip, kUSE, false, false);
                }
                else if (g_touch_sleep_tutorial)
                {
                    use_icon = CInput::TouchUseIcon::Sleep;
                    // Запасная зона, если у подсказки нет надписи (game_tutorials.xml: x 512, y 660, 300 x 60, по центру).
                    const float w = float(Device.dwWidth) / 1024.f, h = float(Device.dwHeight) / 768.f;
                    tip.set(362.f * w, 625.f * h, 662.f * w, 700.f * h);
                    pInput->TouchAddHint(tip, kUSE, false, false);
                }
            }

            // Кнопки машины подают команды, а не клавиши (см. TouchButton::command):
            // передачи висят на клавишах пешего хода, ключ и камеры -- ни на чём.
            CCar* car = smart_cast<CCar*>(actor->Holder());
            in_vehicle = car != nullptr;
            EGameActions command;
            while (pInput->TouchTakeCommand(command))
            {
                // Кнопки быстрого использования (24.10) -- и пешком, и в машине.
                if (command == kUSE_MEDKIT || command == kUSE_BANDAGE || command == kCUSTOM14 || command == kCUSTOM15)
                {
                    TouchQuickUse(actor, command);
                    continue;
                }
                // «Приблизить» / «Отдалить»: небольшой прокрут колеса мыши (как щипок двумя пальцами: колесо вниз приближает).
                if (command == kWPN_ZOOM_INC || command == kWPN_ZOOM_DEC)
                {
                    actor->IR_OnMouseWheel(0.f, command == kWPN_ZOOM_INC ? -1.f : 1.f);
                    continue;
                }
                if (!car)
                {
                    // Пешком: виды от 1-го/2-го/3-го лица. Кнопки шлют действие
                    // игре, а не клавишу -- работают и без назначенных клавиш.
                    if (command == kCAM_1 || command == kCAM_2 || command == kCAM_3)
                        actor->IR_OnKeyboardPress(command);
                    continue;
                }
                if (command == kCAM_1)
                {
                    // Одна кнопка на три камеры -- по кругу: из кабины,
                    // сзади, свободная (CCar::ECarCamType, 0..2, закрыт).
                    const int next = car->Camera() ? (car->Camera()->tag + 1) % 3 : 0;
                    command = next == 0 ? kCAM_1 : next == 1 ? kCAM_2 : kCAM_3;
                }
                car->OnKeyboardPress(command);
                if (g_touch_log)
                    Msg("* Касание: машине команда %d -- двигатель %s, топливо %.1f, передача %u", command,
                        car->isActiveEngine() ? "заведён" : "заглушен", car->GetfFuel(), u32(car->CurrentTransmission()));
            }

            // Сектор «убрать оружие» на колесе. Клавиши для этого в игре нет,
            // поэтому колесо просит, а слот переключаем здесь.
            if (pInput->TouchTakeHolsterRequest())
                inv.Activate(NO_ACTIVE_SLOT);

            // Быстрые слоты вокруг «Снаряжения» -- как клавиши F1..F4 в ЗП.
            for (int q = pInput->TouchTakeQuickUse(); q >= 0; q = pInput->TouchTakeQuickUse())
                actor->IR_OnKeyboardPress(kQUICK_USE_1 + q);

            torch = inv.ItemFromSlot(TORCH_SLOT) != nullptr;
            if (CTorch* t = smart_cast<CTorch*>(inv.ItemFromSlot(TORCH_SLOT)))
            {
                torch_on = t->torch_active();
                night_on = t->GetNightVisionStatus();
                // После смерти и загрузки флаг ПНВ фонаря оставался «включён», а эффекта не было: кнопка горела,
                // и первое нажатие ничего не меняло (бетатестер ЧН 21.10). Флаг без эффекта дольше полсекунды --
                // сбрасываем без звука: кнопка гаснет, следующее нажатие включает ПНВ.
                {
                    static u32 stale_since = 0;
                    CNightVisionEffector* nv = t->GetNightVision();
                    if (night_on && !(nv && nv->IsActive()))
                    {
                        if (!stale_since)
                            stale_since = Device.dwTimeGlobal;
                        else if (Device.dwTimeGlobal - stale_since > 500)
                        {
                            t->SwitchNightVision(false, false);
                            night_on = false;
                            stale_since = 0;
                        }
                    }
                    else
                        stale_since = 0;
                }
            }

            if (const CCustomOutfit* outfit = actor->GetOutfit())
                night = outfit->m_NightVisionSect.size() != 0;
            if (!night)
            {
                if (const CHelmet* helmet = smart_cast<const CHelmet*>(inv.ItemFromSlot(HELMET_SLOT)))
                    night = helmet->m_NightVisionSect.size() != 0;
            }

            // Значки предметов по секторам колеса. Порядок тот же, что в
            // движке, и взят из разметки Enhanced Edition: справа граната,
            // дальше по часовой стрелке нож, основное оружие, пистолет,
            // «убрать», болт, детектор, бинокль.
            static const u16 wheel_slots[8] =
            {
                GRENADE_SLOT, KNIFE_SLOT, INV_SLOT_3, INV_SLOT_2,
                NO_ACTIVE_SLOT, BOLT_SLOT, DETECTOR_SLOT, BINOCULAR_SLOT
            };

            // Какой сектор занят тем, что сейчас в руках -- он горит оранжевым.
            {
                // Детектор держат отдельно от оружия, и ActiveItem его не
                // показывает -- смотрим и на его собственный слот.
                // Слот, в котором предмет лежит сейчас, а не «родной»: в ЗП дробовик кладут и в первый оружейный слот,
                // и горел соседний сектор (23.10).
                const u16 active_slot = inv.ActiveItem() ? inv.GetActiveSlot() : NO_ACTIVE_SLOT;

                // Детектор занимает свой сектор независимо от оружия: держат
                // их вместе, и гореть должны оба.
                u16 detector_slot = NO_ACTIVE_SLOT;
                if (CCustomDetector* det =
                        smart_cast<CCustomDetector*>(inv.ItemFromSlot(DETECTOR_SLOT)))
                {
                    if (det->IsWorking())
                        detector_slot = DETECTOR_SLOT;
                }

                u32 equipped = 0;
                for (int i = 0; i < 8; ++i)
                {
                    if (wheel_slots[i] == NO_ACTIVE_SLOT)
                        continue;
                    if (wheel_slots[i] == active_slot || wheel_slots[i] == detector_slot)
                        equipped |= 1u << i;
                }
                pInput->TouchSetWheelEquipped(equipped);
            }

            for (int i = 0; i < 8; ++i)
            {
                const u16 slot = wheel_slots[i];
                PIItem item = slot == NO_ACTIVE_SLOT ? nullptr : inv.ItemFromSlot(slot);
                if (!item)
                {
                    pInput->TouchSetWheelIcon(i, false, Frect());
                    continue;
                }

                // Сетка может быть не задана -- тогда рисовать нечего, иначе
                // из атласа возьмётся случайный кусок чужой картинки.
                const shared_str sect = item->object().cNameSect();
                const u32 gxc = READ_IF_EXISTS(pSettings, r_u32, sect, "inv_grid_x", 0xffffffff);
                const u32 gyc = READ_IF_EXISTS(pSettings, r_u32, sect, "inv_grid_y", 0xffffffff);
                const u32 gwc = READ_IF_EXISTS(pSettings, r_u32, sect, "inv_grid_width", 0);
                const u32 ghc = READ_IF_EXISTS(pSettings, r_u32, sect, "inv_grid_height", 0);
                if (gxc == 0xffffffff || gyc == 0xffffffff || gwc == 0 || ghc == 0)
                {
                    pInput->TouchSetWheelIcon(i, false, Frect());
                    continue;
                }

                const float gx = float(gxc * INV_GRID_WIDTH);
                const float gy = float(gyc * INV_GRID_HEIGHT);
                const float gw = float(gwc * INV_GRID_WIDTH);
                const float gh = float(ghc * INV_GRID_HEIGHT);

                Frect px;
                px.set(gx, gy, gx + gw, gy + gh);
                pInput->TouchSetWheelIcon(i, true, px);
            }

            if (PIItem active = inv.ActiveItem())
            {
                const u16 slot = active->BaseSlot();
                active_id = active->object().ID();
                throwable = smart_cast<CMissile*>(active) != nullptr;
                binoculars = slot == BINOCULAR_SLOT;
                knife = slot == KNIFE_SLOT;
                // Нож, бинокль и болт не выбрасывают -- их и не предлагаем.
                drop = slot != KNIFE_SLOT && slot != BINOCULAR_SLOT && slot != BOLT_SLOT;

                switch (slot)
                {
                case KNIFE_SLOT:     can_fire = true;  can_aim = true;  break; // прицел ножа -- сильный удар
                case BINOCULAR_SLOT: can_fire = true;  can_aim = false; break;
                case BOLT_SLOT:      can_fire = true;  can_aim = true;  break;
                case DETECTOR_SLOT:
                case PDA_SLOT:       can_fire = false; can_aim = false; break;
                default:             can_fire = true;  can_aim = true;  break;
                }

                if (CWeaponMagazined* wpn = smart_cast<CWeaponMagazined*>(active))
                {
                    firemode = wpn->HasFireModes();
                    {
                        static u16 logged_id = u16(-1);
                        if (logged_id != active_id)
                        {
                            logged_id = active_id;
                            Msg("* Оружие %s: время выстрела=%.3f режимы=%d очередь=%d пистолет=%d дробовик=%d", wpn->cNameSect().c_str(), wpn->OneShotTime(), int(firemode),
                                wpn->GetQueueSize(), int(smart_cast<CWeaponCustomPistol*>(wpn) != nullptr),
                                int(smart_cast<CWeaponBM16*>(wpn) != nullptr));
                        }
                    }
                    // Оружие без переключения режимов -- удержание огня станет
                    // повторными нажатиями. Пистолеты, дробовики и снайперские
                    // винтовки (CWeaponCustomPistol) стреляют одиночными сами,
                    // при бесконечной очереди. Оружие с режимами (автомат) --
                    // просто удержание: очередь в автоматическом режиме,
                    // выстрел на нажатие в одиночном.
                    // «Автоматический огонь» у оружия без автоматического режима -- настройка
                    // кнопки «Огонь» (touch_fire_auto, по умолчанию включена): выключена --
                    // стреляют одиночными нажатиями.
                    extern ENGINE_API int g_touch_fire_auto;
                    fire_repeat = g_touch_fire_auto && !firemode &&
                        (wpn->GetQueueSize() != WEAPON_ININITE_QUEUE || smart_cast<CWeaponCustomPistol*>(wpn) != nullptr);
                    // Автоогонь выключен: оружие, которое иначе повторялось бы,
                    // стреляет один раз за касание, сколько бы кнопку ни держали.
                    fire_single = !g_touch_fire_auto && !firemode &&
                        (wpn->GetQueueSize() != WEAPON_ININITE_QUEUE || smart_cast<CWeaponCustomPistol*>(wpn) != nullptr);
                    // Между повторными нажатиями -- время между выстрелами
                    // оружия и ещё столько же: стрельба на 100% реже (20%, 40% и 60%
                    // обрезу не хватило: короткое касание давало два выстрела).
                    fire_interval = wpn->OneShotTime() * 2.0f;
                    // Гаусс-пушка: выстрел раз в 2,4 с, двойная пауза делала автоогонь
                    // неотличимым от его отсутствия (повтор раз в 4,8 с) -- повторяем, когда оружие вернулось в покой.
                    if (wpn->OneShotTime() > 1.0f)
                    {
                        fire_interval = 0.f;
                        fire_ready = wpn->GetState() == CHUDState::eIdle;
                    }
                    // ТОЗ-34 и обрез (WP_BM16): ещё на 50% медленнее (решение пользователя 3.10).
                    if (smart_cast<CWeaponBM16*>(wpn))
                        fire_interval *= 2.0f;

                    if (wpn->m_ammoType < wpn->m_ammoTypes.size())
                        fire_icon = touch_fire_icon_from_ammo_section(wpn->m_ammoTypes[wpn->m_ammoType]);
                    // Тип патрона ещё не выбран (оружие только взяли в руки, до первой перезарядки) или патрон не опознан --
                    // берём первый опознаваемый из списка оружия; иначе у «Чейзера» после АК оставался значок 5.45 (ЧН, 25.10).
                    if (fire_icon == CInput::TouchFireIcon::None)
                        for (const auto& ammo_sect : wpn->m_ammoTypes)
                            if ((fire_icon = touch_fire_icon_from_ammo_section(ammo_sect)) != CInput::TouchFireIcon::None)
                                break;

                    // Уметь и мочь -- не одно и то же.
                    //
                    // An assault rifle knows two kinds of cartridge and takes a
                    // grenade launcher, and neither fact is worth a button when
                    // the other kind is not in the backpack and the launcher is
                    // not fitted. So the question is not what the weapon can
                    // do, but what it can do right now.
                    //
                    // При бесконечных патронах («Повелитель Зоны», g_unlimitedammo)
                    // сменить тип можно и без патронов другого типа в рюкзаке:
                    // игра при перезарядке берёт его из воздуха. Тогда кнопка
                    // есть, пока у оружия больше одного типа.
                    if (wpn->unlimited_ammo() && wpn->m_ammoTypes.size() > 1)
                        ammo = true;
                    else
                    {
                        for (u32 t = 0; t < wpn->m_ammoTypes.size(); ++t)
                        {
                            if (t == wpn->m_ammoType)
                                continue;
                            if (wpn->GetAmmoCount_forType(wpn->m_ammoTypes[t]) > 0)
                            {
                                ammo = true;
                                break;
                            }
                        }
                    }

                    launcher = wpn->IsGrenadeLauncherAttached();
                }
                else if (slot == KNIFE_SLOT)
                {
                    fire_icon = CInput::TouchFireIcon::Knife;
                    // Нож бьёт, пока держат кнопку: повторный удар -- когда
                    // кончился предыдущий (решение пользователя 1.10).
                    // Без задержки (решение пользователя 7.10): следующий удар просится сразу -- игра
                    // принимает его, как только кончился прежний.
                    // 5.11: обычная атака при удержании повторяет слабый удар, сильный -- кнопкой прицела (она тоже повторяется);
                    // оба повтора -- при включённом «Автоматическом огне» (touch_fire_auto), иначе один удар за касание.
                    extern ENGINE_API int g_touch_fire_auto;
                    fire_repeat = g_touch_fire_auto != 0;
                    fire_single = !g_touch_fire_auto;
                    fire_interval = 0.f;
                    fire_combo = false;
                }
                else if (slot == BOLT_SLOT)
                {
                    fire_icon = CInput::TouchFireIcon::Bolt;
                    // Болт при удержании кидается снова и снова, без задержки (решение пользователя 7.10).
                    fire_repeat = true;
                    fire_interval = 0.f;
                }
                else if (slot == GRENADE_SLOT)
                    fire_icon = touch_fire_icon_from_grenade_section(active->object().cNameSect());

                // Бинокль в игре -- тоже CWeaponMagazined, и ветка патронов
                // выше забирает его себе. Патронов, режимов огня и подствольника
                // у него нет.
                if (slot == BINOCULAR_SLOT)
                {
                    fire_icon = CInput::TouchFireIcon::Binoculars;
                    ammo = firemode = launcher = fire_repeat = fire_single = false;
                }
            }
        }
        pInput->TouchSetWheelAbilities(torch, drop, night, ammo, firemode, launcher);
        pInput->TouchSetHandsAbilities(can_fire, can_aim);
        pInput->TouchSetFireRepeat(fire_repeat, fire_interval, fire_combo);
        pInput->TouchSetFireSingle(fire_single);
        pInput->TouchSetFireReady(fire_ready);

        // Приказ «Атаковать»: ждут ли его отряды. Скрипт -- раз в полсекунды.
        {
            static u32 attack_checked = 0;
            static bool attack_ready = false;
            if (Device.dwTimeGlobal - attack_checked > 500)
            {
                attack_checked = Device.dwTimeGlobal;
                luabind::functor<bool> ready;
                attack_ready = GEnv.ScriptEngine->functor("mobile_adapt.attack_order_ready", ready) && ready();
            }
            pInput->TouchSetAttackOrderReady(attack_ready);
        }
        pInput->TouchSetFireIcon(fire_icon);
        pInput->TouchSetUseIcon(use_icon);
        pInput->TouchSetVehicle(in_vehicle);
        pInput->TouchSetDeviceStates(torch_on, night_on);
        pInput->TouchSetActiveItem(active_id);
        pInput->TouchSetHandsKind(throwable, binoculars, knife);
    }
#endif

    UpdatePickUpItem();

    if (Device.dwFrame % 10)
        return;

    game_PlayerState* lookat_player = Game().local_player;
    if (Level().IsDemoPlayStarted())
    {
        lookat_player = Game().lookat_player();
    }
    bool b_God = (GodMode() || (!lookat_player)) ? true : lookat_player->testFlag(GAME_PLAYER_FLAG_INVINCIBLE);
    if (b_God)
    {
        SetWarningIconColor(ewiInvincible, 0xffffffff);
    }
    else
    {
        SetWarningIconColor(ewiInvincible, 0x00ffffff);
    }

    UpdateMainIndicators();
    if (IsGameTypeSingle())
        return;

    // ewiArtefact
    if (GameID() == eGameIDArtefactHunt)
    {
        bool b_Artefact = !!(pActor->inventory().ItemFromSlot(ARTEFACT_SLOT));
        if (b_Artefact)
        {
            SetWarningIconColor(ewiArtefact, 0xffffff00);
        }
        else
        {
            SetWarningIconColor(ewiArtefact, 0x00ffffff);
        }
    }
    else if (GameID() == eGameIDCaptureTheArtefact)
    {
        // this is a bad style... It left for backward compatibility
        // need to move this logic into UIGameCTA class
        // bool b_Artefact = (NULL != m_pActor->inventory().ItemFromSlot(ARTEFACT_SLOT));
        game_cl_CaptureTheArtefact* cta_game = static_cast_checked<game_cl_CaptureTheArtefact*>(&Game());
        R_ASSERT(cta_game);
        R_ASSERT(lookat_player);

        if ((pActor->ID() == cta_game->GetGreenArtefactOwnerID()) ||
            (pActor->ID() == cta_game->GetBlueArtefactOwnerID()))
        {
            SetWarningIconColor(ewiArtefact, 0xffff0000);
        }
        else if (pActor->inventory().ItemFromSlot(ARTEFACT_SLOT)) // own artefact
        {
            SetWarningIconColor(ewiArtefact, 0xff00ff00);
        }
        else
        {
            SetWarningIconColor(ewiArtefact, 0x00ffffff);
        }
    }
} // update

#if defined(XR_PLATFORM_ANDROID)
// Прямоугольник окна -- в пиксели экрана, как их видит сенсорный слой.
static Frect touch_screen_rect(CUIWindow* w)
{
    Frect r;
    w->GetAbsoluteRect(r);

    Fvector2 lt, rb;
    UI().ClientToScreenScaled(lt, r.lt.x, r.lt.y);
    UI().ClientToScreenScaled(rb, r.rb.x, r.rb.y);

    Frect out;
    out.set(lt.x, lt.y, rb.x, rb.y);
    return out;
}

// Убрать подписи клавиш: «Поговорить (F)» -> «Поговорить».
//
// The key is named inside the localised line itself, so there is nothing to
// switch off -- the brackets have to come out of the text. Done per line: a
// corpse offers two of them, and each keeps its own.
static void touch_strip_keys(xr_string& text)
{
    xr_string out;
    size_t line_start = 0;
    while (line_start <= text.size())
    {
        size_t nl = text.find('\n', line_start);
        if (nl == xr_string::npos)
            nl = text.size();

        xr_string line = text.substr(line_start, nl - line_start);
        // Скобок в строке может быть несколько: у трупа два действия
        // подписаны подряд -- «Обыскать труп (F) Тащить труп (Shift + F)», --
        // и убрать надо обе.
        for (;;)
        {
            const size_t open = line.rfind('(');
            const size_t close = line.rfind(')');
            if (open == xr_string::npos || close == xr_string::npos || close < open)
                break;
            line.erase(open, close - open + 1);
        }
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t'))
            line.pop_back();

        if (!out.empty())
            out += '\n';
        out += line;

        if (nl == text.size())
            break;
        line_start = nl + 1;
    }
    text = out;
}
#endif

#if defined(XR_PLATFORM_ANDROID)
extern XRUICORE_API bool g_ui_text_verbatim;
#endif

void CUIMainIngameWnd::RenderQuickInfos()
{
    CActor* pActor = smart_cast<CActor*>(Level().CurrentViewEntity());
    if (!pActor)
        return;

    static CGameObject* pObject = NULL;
    LPCSTR actor_action = pActor->GetDefaultActionForObject();
    UIStaticQuickHelp->Show(NULL != actor_action);

#if defined(XR_PLATFORM_ANDROID)
    // Труп, который можно тащить: пальцем -- «Обыскать труп» и под ней «Тащить труп (Зажать)», без
    // клавиш (строка порта dead_character_use_or_drag_touch; решение пользователя 20.10).
    STRING_VALUE touch_corpse_text;
    if (actor_action && pInput && pInput->TouchIsPrimary() && !xr_strcmp(actor_action, "dead_character_use_or_drag"))
    {
        touch_corpse_text = StringTable().translate("dead_character_use_or_drag_touch");
        if (!xr_strcmp(touch_corpse_text.c_str(), "dead_character_use_or_drag_touch"))
            touch_corpse_text = nullptr;
    }
    const auto set_quick_help = [&](LPCSTR id) {
        if (touch_corpse_text.size())
        {
            g_ui_text_verbatim = true;
            UIStaticQuickHelp->SetText(touch_corpse_text.c_str());
            g_ui_text_verbatim = false;
        }
        else
            UIStaticQuickHelp->SetTextST(id);
    };
#else
    const auto set_quick_help = [&](LPCSTR id) { UIStaticQuickHelp->SetTextST(id); };
#endif

    if (NULL != actor_action)
    {
        if (xr_stricmp(actor_action, UIStaticQuickHelp->GetText()))
            set_quick_help(actor_action);
    }

    if (pObject != pActor->ObjectWeLookingAt())
    {
        set_quick_help(actor_action ? actor_action : " ");
        UIStaticQuickHelp->ResetColorAnimation();
        pObject = pActor->ObjectWeLookingAt();
    }

#if defined(XR_PLATFORM_ANDROID)
    if (!pInput || !actor_action || !UIStaticQuickHelp->IsShown())
        return;

    xr_string shown = UIStaticQuickHelp->GetText();
    const bool two_lines = shown.find('\n') != xr_string::npos;

    // У живого собеседника нет зоны по силуэту: касание рядом с человеком не
    // должно открывать разговор -- только текст «Говорить» и кнопка
    // (решение пользователя 30.09).
    const CInventoryOwner* hint_person = pActor->PersonWeLookingAt();
    const CEntityAlive* hint_alive =
        hint_person ? smart_cast<const CEntityAlive*>(pActor->ObjectWeLookingAt()) : nullptr;
    const bool talk_target = hint_alive && hint_alive->g_Alive();

    // Труп мутанта ни обыскать, ни взять: кнопки нет и у подсказки.
    if (const CEntityAlive* looked = smart_cast<const CEntityAlive*>(pActor->ObjectWeLookingAt());
        looked && !looked->g_Alive() && smart_cast<const CBaseMonster*>(looked))
        return;

    if (pInput->TouchIsPrimary())
    {
        // Скобки с клавишей снимает CUILines::SetTextST -- одинаково для
        // всякого текста интерфейса, а не только для этой строки.

        // У трупа два действия: касание обыскивает, удержание (строки, силуэта
        // или кнопки «Использовать») -- тащит (решение пользователя 20.10).
        const bool corpse = xr_strcmp(actor_action, "dead_character_use_or_drag") == 0;
        pInput->TouchAddHint(touch_screen_rect(UIStaticQuickHelp), kUSE, false, corpse);
        (void)two_lines;

        // Нажатие по самому силуэту, а не только по строке под ним.
        //
        // The prompt appears when the crosshair is on something within two
        // metres, so that something is near the middle of the screen and large
        // in it. Its own bounds, projected, make a zone the size of what the
        // player is looking at -- which is what a finger aims for.
        if (CGameObject* obj = talk_target ? nullptr : smart_cast<CGameObject*>(pActor->ObjectWeLookingAt()))
        {
            Fvector centre;
            obj->Center(centre);

            Fvector4 clip;
            Device.mFullTransform.transform(clip, Fvector4().set(centre.x, centre.y, centre.z, 1.f));
            if (clip.w > EPS)
            {
                const float sx = (clip.x / clip.w * 0.5f + 0.5f) * float(Device.dwWidth);
                const float sy = (0.5f - clip.y / clip.w * 0.5f) * float(Device.dwHeight);

                // Радиус в пикселях: тот же перенос, только для отрезка.
                const float half_fov = deg2rad(Device.fFOV) * 0.5f;
                const float dist = _max(clip.w, 0.1f);
                const float px = obj->Radius() / dist / tanf(half_fov) * 0.5f * float(Device.dwHeight);

                Frect body;
                body.set(sx - px, sy - px, sx + px, sy + px);
                pInput->TouchAddHint(body, kUSE, false, corpse);
            }
        }
    }
    else if (xr_stricmp(actor_action, UIStaticQuickHelp->GetText()))
    {
        // Вернулись к клавиатуре -- вернём и подписи.
        UIStaticQuickHelp->SetTextST(actor_action);
    }
#endif
}

void CUIMainIngameWnd::ReceiveNews(const GAME_NEWS_DATA* news)
{
    VERIFY(news->texture_name.size());

    CurrentGameUI()->m_pMessagesWnd->AddIconedPdaMessage(news);
    CurrentGameUI()->UpdatePda();
}

void CUIMainIngameWnd::SetWarningIconColorUI(CUIStatic* s, const u32 cl)
{
    int bOn = (cl >> 24);
    bool bIsShown = s->IsShown();

    if (bOn)
    {
        s->SetTextureColor(cl);
    }

    if (bOn && !bIsShown)
    {
        m_UIIcons->AddWindow(s, false);
        s->Show(true);
    }

    if (!bOn && bIsShown)
    {
        m_UIIcons->RemoveWindow(s);
        s->Show(false);
    }
}

void CUIMainIngameWnd::SetWarningIconColor(EWarningIcons icon, const u32 cl)
{
    bool bMagicFlag = true;

    // Задаем цвет требуемой иконки
    switch (icon)
    {
    case ewiAll:
        bMagicFlag = false;
        [[fallthrough]];

    case ewiWeaponJammed:
        SetWarningIconColorUI(UIWeaponJammedIcon, cl);
        if (bMagicFlag)
            break;
        [[fallthrough]];

    /*	case ewiRadiation:
            SetWarningIconColorUI	(&UIRadiaitionIcon, cl);
            if (bMagicFlag) break;
        case ewiWound:
            SetWarningIconColorUI	(&UIWoundIcon, cl);
            if (bMagicFlag) break;

        case ewiStarvation:
            SetWarningIconColorUI	(&UIStarvationIcon, cl);
            if (bMagicFlag) break;
        case ewiPsyHealth:
            SetWarningIconColorUI	(&UIPsyHealthIcon, cl);
            if (bMagicFlag) break;
    */
    case ewiInvincible:
        SetWarningIconColorUI(UIInvincibleIcon, cl);
        if (bMagicFlag)
            break;
        break;
    case ewiArtefact: SetWarningIconColorUI(UIArtefactIcon, cl); break;

    default: R_ASSERT(!"Unknown warning icon type");
    }
}

void CUIMainIngameWnd::TurnOffWarningIcon(EWarningIcons icon) { SetWarningIconColor(icon, 0x00ffffff); }
void CUIMainIngameWnd::SetFlashIconState_(EFlashingIcons type, bool enable)
{
    // Включаем анимацию требуемой иконки
    auto  icon = m_FlashingIcons.find(type);
    R_ASSERT2(icon != m_FlashingIcons.end(), "Flashing icon with this type not existed");
    icon->second->Show(enable);
}

void CUIMainIngameWnd::InitFlashingIcons(CUIXml* node)
{
    ZoneScoped;

    const char* const flashingIconNodeName = "flashing_icon";
    int staticsCount = node->GetNodesNum("", 0, flashingIconNodeName);

    CUIStatic* pIcon = NULL;
    // Пробегаемся по всем нодам и инициализируем из них статики
    for (int i = 0; i < staticsCount; ++i)
    {
        pIcon = xr_new<CUIStatic>(flashingIconNodeName);
        CUIXmlInit::InitStatic(*node, flashingIconNodeName, i, pIcon);
        shared_str iconType = node->ReadAttrib(flashingIconNodeName, i, "type", "none");

        // Теперь запоминаем иконку и ее тип
        EFlashingIcons type = efiPdaTask;

        if (iconType == "pda")
            type = efiPdaTask;
        else if (iconType == "mail")
            type = efiMail;
        else
            R_ASSERT(!"Unknown type of mainingame flashing icon");

        R_ASSERT2(m_FlashingIcons.find(type) == m_FlashingIcons.end(), "Flashing icon with this type already exists");

        CUIStatic*& val = m_FlashingIcons[type];
        val = pIcon;

        AttachChild(pIcon);
        pIcon->Show(false);
    }
}

void CUIMainIngameWnd::DestroyFlashingIcons()
{
    for (auto  it = m_FlashingIcons.begin(); it != m_FlashingIcons.end(); ++it)
    {
        DetachChild(it->second);
        xr_delete(it->second);
    }

    m_FlashingIcons.clear();
}

void CUIMainIngameWnd::UpdateFlashingIcons()
{
    for (auto  it = m_FlashingIcons.begin(); it != m_FlashingIcons.end(); ++it)
        it->second->Update();
}

void CUIMainIngameWnd::AnimateContacts(bool b_snd)
{
    UIZoneMap->Counter_ResetClrAnimation();

#if defined(XR_PLATFORM_ANDROID)
    // Пока открыто меню (инвентарь, КПК, пауза), мир идёт дальше -- при автобеге в него
    // входят новые контакты, и сигнал звучал поверх меню (решение пользователя 3.10).
    if (b_snd && (Device.Paused() || (CurrentGameUI() && CurrentGameUI()->TopInputReceiver())))
        b_snd = false;
#endif
    if (b_snd)
        HUD_SOUND_ITEM::PlaySound(m_contactSnd, Fvector().set(0, 0, 0), 0, true);
}

void CUIMainIngameWnd::SetPickUpItem(CInventoryItem* PickUpItem) { m_pPickUpItem = PickUpItem; };
void CUIMainIngameWnd::UpdatePickUpItem()
{
    if (!m_pPickUpItem || !Level().CurrentViewEntity() || !smart_cast<CActor*>(Level().CurrentViewEntity()))
    {
        UIPickUpItemIcon->Show(false);
        return;
    };

    shared_str sect_name = m_pPickUpItem->object().cNameSect();

    // properties used by inventory menu
    int m_iGridWidth = pSettings->r_u32(sect_name, "inv_grid_width");
    int m_iGridHeight = pSettings->r_u32(sect_name, "inv_grid_height");

    int m_iXPos = pSettings->r_u32(sect_name, "inv_grid_x");
    int m_iYPos = pSettings->r_u32(sect_name, "inv_grid_y");

    float scale_x = m_iPickUpItemIconWidth / float(m_iGridWidth * INV_GRID_WIDTH);

    float scale_y = m_iPickUpItemIconHeight / float(m_iGridHeight * INV_GRID_HEIGHT);

    scale_x = (scale_x > 1) ? 1.0f : scale_x;
    scale_y = (scale_y > 1) ? 1.0f : scale_y;

    float scale = scale_x < scale_y ? scale_x : scale_y;

    Frect texture_rect;
    texture_rect.lt.set(m_iXPos * INV_GRID_WIDTH, m_iYPos * INV_GRID_HEIGHT);
    texture_rect.rb.set(m_iGridWidth * INV_GRID_WIDTH, m_iGridHeight * INV_GRID_HEIGHT);
    texture_rect.rb.add(texture_rect.lt);
    UIPickUpItemIcon->GetStaticItem()->SetTextureRect(texture_rect);
    UIPickUpItemIcon->SetStretchTexture(true);

    UIPickUpItemIcon->SetWidth(m_iGridWidth * INV_GRID_WIDTH * scale * UI().get_current_kx());
    UIPickUpItemIcon->SetHeight(m_iGridHeight * INV_GRID_HEIGHT * scale);

    UIPickUpItemIcon->SetWndPos(
        Fvector2().set(m_iPickUpItemIconX + (m_iPickUpItemIconWidth - UIPickUpItemIcon->GetWidth()) / 2.0f,
            m_iPickUpItemIconY + (m_iPickUpItemIconHeight - UIPickUpItemIcon->GetHeight()) / 2.0f));

    UIPickUpItemIcon->SetTextureColor(color_rgba(255, 255, 255, 192));
    UIPickUpItemIcon->Show(true);

#if defined(XR_PLATFORM_ANDROID)
    // Значок поднимаемого предмета -- сам себе кнопка, и зона у него ровно по
    // рисунку: у автомата длинная, у пачки патронов маленькая. Размер тут и
    // считается, каждый кадр, из сетки инвентаря -- другого места, где он
    // известен, нет.
    if (pInput && pInput->TouchIsPrimary())
        pInput->TouchAddHint(touch_screen_rect(UIPickUpItemIcon), kUSE, false);
#endif
};

void CUIMainIngameWnd::OnConnected()
{
    ZoneScoped;
    UIZoneMap->SetupCurrentMap();
    if (m_ui_hud_states)
    {
        m_ui_hud_states->on_connected();
    }
}

void CUIMainIngameWnd::OnSectorChanged(IRender_Sector::sector_id_t sector) { UIZoneMap->OnSectorChanged(sector); }
void CUIMainIngameWnd::reset_ui()
{
    ZoneScoped;
    m_pPickUpItem = NULL;
    UIMotionIcon->ResetVisibility();
    if (m_ui_hud_states)
    {
        m_ui_hud_states->reset_ui();
    }
}

bool CUIMainIngameWnd::IsZoneMapShown() { return UIZoneMap->visible; }
void CUIMainIngameWnd::ShowZoneMap(bool status) { UIZoneMap->visible = status; }
void CUIMainIngameWnd::DrawZoneMap()
{
#if defined(XR_PLATFORM_ANDROID)
    // Размер и прозрачность миникарты -- из редактора сенсорного управления;
    // сжимается она к левому верхнему углу экрана.
    if (g_touch_map_alpha <= 0.f)
        return;
    m_touch_map_drawn = Device.dwTimeContinual;
    const TouchUiXformScope xform(0.f, 0.f, std::clamp(g_touch_map_size, TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX), g_touch_map_alpha);
    TouchUiSqueezeMap();
#endif
    UIZoneMap->Render();
}

#if defined(XR_PLATFORM_ANDROID)
void CUIMainIngameWnd::DrawHudStates()
{
    if (!m_ui_hud_states)
        return;
    // Худ внизу справа или (по умолчанию при управлении пальцем) вверху.
    const float up = TouchHudUpT();
    m_ui_hud_states->TouchLayout(up);
    m_ui_hud_states->TouchHideDetached();
    if (g_touch_hud_alpha > 0.f)
    {
        float ax, ay, ty;
        TouchHudPlace(up, ax, ay, ty);
        (void)ty;
        const TouchUiXformScope xform(ax, ay, std::clamp(g_touch_hud_size, TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX), g_touch_hud_alpha);
        TouchUiSqueezeHud();
        m_ui_hud_states->Draw();
    }
    m_ui_hud_states->TouchLayout(0.f); // инвентарь рисует значки зон по-старому
    // Call of Pripyat's zone icons sit under the minimap: its size and opacity.
    if (g_touch_map_alpha > 0.f)
    {
        const TouchUiXformScope xform(0.f, 0.f, std::clamp(g_touch_map_size, TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX), g_touch_map_alpha);
        TouchUiSqueezeMap();
        m_ui_hud_states->TouchDrawDetached(true);
    }
    else
        m_ui_hud_states->TouchDrawDetached(false); // only their shown state back
}
#endif
void CUIMainIngameWnd::UpdateZoneMap() { UIZoneMap->Update(); }
void CUIMainIngameWnd::UpdateMainIndicators()
{
    CActor* pActor = smart_cast<CActor*>(Level().CurrentViewEntity());
    if (!pActor)
        return;

    UpdateQuickSlots();
    if (IsGameTypeSingle())
        CurrentGameUI()->GetPdaMenu().UpdateRankingWnd();

    u8 flags = 0;
    flags |= LA_CYCLIC;
    flags |= LA_ONLYALPHA;
    flags |= LA_TEXTURECOLOR;
    // Bleeding icon
    if (m_ind_bleeding)
    {
        const float bleeding = pActor->conditions().BleedingSpeed();
        if (fis_zero(bleeding, EPS))
        {
            m_ind_bleeding->Show(false);
            m_ind_bleeding->ResetColorAnimation();
        }
        else
        {
            m_ind_bleeding->Show(true);
            if (bleeding < 0.35f)
            {
                m_ind_bleeding->InitTexture("ui_inGame2_circle_bloodloose_green");
                m_ind_bleeding->SetColorAnimation("ui_slow_blinking_alpha", flags);
            }
            else if (bleeding < 0.7f)
            {
                m_ind_bleeding->InitTexture("ui_inGame2_circle_bloodloose_yellow");
                m_ind_bleeding->SetColorAnimation("ui_medium_blinking_alpha", flags);
            }
            else
            {
                m_ind_bleeding->InitTexture("ui_inGame2_circle_bloodloose_red");
                m_ind_bleeding->SetColorAnimation("ui_fast_blinking_alpha", flags);
            }
        }
    }

    // Radiation icon
    if (m_ind_radiation)
    {
        const float radiation = pActor->conditions().GetRadiation();
        if (fis_zero(radiation, EPS))
        {
            m_ind_radiation->Show(false);
            m_ind_radiation->ResetColorAnimation();
        }
        else
        {
            m_ind_radiation->Show(true);
            if (radiation < 0.35f)
            {
                m_ind_radiation->InitTexture("ui_inGame2_circle_radiation_green");
                m_ind_radiation->SetColorAnimation("ui_slow_blinking_alpha", flags);
            }
            else if (radiation < 0.7f)
            {
                m_ind_radiation->InitTexture("ui_inGame2_circle_radiation_yellow");
                m_ind_radiation->SetColorAnimation("ui_medium_blinking_alpha", flags);
            }
            else
            {
                m_ind_radiation->InitTexture("ui_inGame2_circle_radiation_red");
                m_ind_radiation->SetColorAnimation("ui_fast_blinking_alpha", flags);
            }
        }
    }

    // Satiety icon
    if (m_ind_starvation)
    {
        const float satiety = pActor->conditions().GetSatiety();
        const float satiety_critical = pActor->conditions().SatietyCritical();
        const float satiety_koef =
            (satiety - satiety_critical) / (satiety >= satiety_critical ? 1 - satiety_critical : satiety_critical);
        if (satiety_koef > 0.5)
            m_ind_starvation->Show(false);
        else
        {
            m_ind_starvation->Show(true);
            if (satiety_koef > 0.0f)
                m_ind_starvation->InitTexture("ui_inGame2_circle_hunger_green");
            else if (satiety_koef > -0.5f)
                m_ind_starvation->InitTexture("ui_inGame2_circle_hunger_yellow");
            else
                m_ind_starvation->InitTexture("ui_inGame2_circle_hunger_red");
        }
    }

    // Armor broken icon
    if (m_ind_outfit_broken)
    {
        CCustomOutfit* outfit = smart_cast<CCustomOutfit*>(pActor->inventory().ItemFromSlot(OUTFIT_SLOT));
        m_ind_outfit_broken->Show(false);
        if (outfit)
        {
            const float condition = outfit->GetCondition();
            if (condition < 0.75f)
            {
                m_ind_outfit_broken->Show(true);
                if (condition > 0.5f)
                    m_ind_outfit_broken->InitTexture("ui_inGame2_circle_Armorbroken_green");
                else if (condition > 0.25f)
                    m_ind_outfit_broken->InitTexture("ui_inGame2_circle_Armorbroken_yellow");
                else
                    m_ind_outfit_broken->InitTexture("ui_inGame2_circle_Armorbroken_red");
            }
        }
    }
    // Helmet broken icon
    if (m_ind_helmet_broken)
    {
        CHelmet* helmet = smart_cast<CHelmet*>(pActor->inventory().ItemFromSlot(HELMET_SLOT));
        m_ind_helmet_broken->Show(false);
        if (helmet)
        {
            const float condition = helmet->GetCondition();
            if (condition < 0.75f)
            {
                m_ind_helmet_broken->Show(true);
                if (condition > 0.5f)
                    m_ind_helmet_broken->InitTexture("ui_inGame2_circle_Helmetbroken_green");
                else if (condition > 0.25f)
                    m_ind_helmet_broken->InitTexture("ui_inGame2_circle_Helmetbroken_yellow");
                else
                    m_ind_helmet_broken->InitTexture("ui_inGame2_circle_Helmetbroken_red");
            }
        }
    }

    // Weapon broken icon
    if (m_ind_weapon_broken)
    {
        u16 slot = pActor->inventory().GetActiveSlot();
        m_ind_weapon_broken->Show(false);
        if (slot == INV_SLOT_2 || slot == INV_SLOT_3)
        {
            CWeapon* weapon = smart_cast<CWeapon*>(pActor->inventory().ItemFromSlot(slot));
            if (weapon)
            {
                const float condition = weapon->GetCondition();
                const float start_misf_cond = weapon->GetMisfireStartCondition();
                const float end_misf_cond = weapon->GetMisfireEndCondition();
                if (condition < start_misf_cond)
                {
                    m_ind_weapon_broken->Show(true);
                    if (condition > (start_misf_cond + end_misf_cond) / 2)
                        m_ind_weapon_broken->InitTexture("ui_inGame2_circle_Gunbroken_green");
                    else if (condition > end_misf_cond)
                        m_ind_weapon_broken->InitTexture("ui_inGame2_circle_Gunbroken_yellow");
                    else
                        m_ind_weapon_broken->InitTexture("ui_inGame2_circle_Gunbroken_red");
                }
            }
        }
    }

    // Overweight icon
    if (m_ind_overweight)
    {
        const float cur_weight = pActor->inventory().TotalWeight();
        const float max_weight = pActor->MaxWalkWeight();
        m_ind_overweight->Show(false);
        if (cur_weight >= max_weight - 10.0f && IsGameTypeSingle())
        {
            m_ind_overweight->Show(true);
            if (cur_weight > max_weight)
                m_ind_overweight->InitTexture("ui_inGame2_circle_Overweight_red");
            // else if(cur_weight>max_weight-10.0f)
            //	m_ind_overweight->InitTexture("ui_inGame2_circle_Overweight_yellow");
            else
                m_ind_overweight->InitTexture("ui_inGame2_circle_Overweight_yellow");
        }
    }
}

void CUIMainIngameWnd::UpdateQuickSlots()
{
    int i = 1;
    string32 tmp;

#if defined(XR_PLATFORM_ANDROID)
    // Пальцем клавиш F1..F4 нет: подписи с клавишами убираем (вернутся с клавиатурой и мышью), а при
    // включённом «Скрыть панель быстрого доступа» не показываем и саму панель.
    const bool touch = pInput && pInput->TouchIsPrimary();
    // С геймпада вместо панели -- крестовина быстрого доступа, как в Enhanced Edition (UIPadHud.cpp).
    const bool bar_hidden = g_touch_hide_quickbar != 0 || (pInput && pInput->IsCurrentInputTypeController());
    for (const auto& slot : m_quick_slots_icons)
    {
        slot->Show(!bar_hidden);
        // Под значком -- рамка с клавишей (auto_frameline разметки): пальцем клавиши нет, рамку прячем.
        // Счётчик «x2» (counter) остаётся.
        CUIWindow* counter = slot->FindChild("counter");
        if (!m_xrmpe_hud)
            for (CUIWindow* child : slot->GetChildWndList())
                if (child != counter)
                    child->Show(!touch);
    }
#endif
    for (const auto& slot : m_quick_slots_texts)
    {
#if defined(XR_PLATFORM_ANDROID)
        slot->Show(!touch && !bar_hidden);
#endif
        xr_sprintf(tmp, "quick_use_str_%d", i);
        pcstr str = StringTable().translate(tmp).c_str();
        strncpy_s(tmp, sizeof(tmp), str, 3);
        if (tmp[2] == ',')
            tmp[2] = '\0';
        slot->SetTextST(tmp);
        ++i;
    }

    CActor* pActor = smart_cast<CActor*>(Level().CurrentViewEntity());
    if (!pActor)
        return;

    i = -1;
    for (const auto& slot : m_quick_slots_icons)
    {
        ++i;
        CUIStatic* wnd = smart_cast<CUIStatic*>(slot->FindChild("counter"));
        if (m_xrmpe_hud && i < int(m_quick_slots_counters.size()))
            wnd = m_quick_slots_counters[i]; // у мода окно счётчика не везде названо "counter"
        if (wnd)
        {
            shared_str item_name = g_quick_use_slots[i];
            if (item_name.size())
            {
                const u32 count = pActor->inventory().dwfGetSameItemCount(item_name.c_str(), true);
                string32 str;
                xr_sprintf(str, "x%d", count);
                wnd->TextItemControl()->SetText(str);
                wnd->Show(true);

                // xrMPE: плитка слота остаётся фоном, предмет -- в дочернем значке с сохранением пропорций
                CUIStatic* tgt = slot;
                if (m_xrmpe_hud && i < int(m_quick_slots_item_icons.size()) && m_quick_slots_item_icons[i])
                    tgt = m_quick_slots_item_icons[i];
                tgt->SetShader(InventoryUtilities::GetEquipmentIconsShader());
                Frect texture_rect;
                texture_rect.x1 = pSettings->r_float(item_name, "inv_grid_x") * INV_GRID_WIDTH;
                texture_rect.y1 = pSettings->r_float(item_name, "inv_grid_y") * INV_GRID_HEIGHT;
                texture_rect.x2 = pSettings->r_float(item_name, "inv_grid_width") * INV_GRID_WIDTH;
                texture_rect.y2 = pSettings->r_float(item_name, "inv_grid_height") * INV_GRID_HEIGHT;
                const float gw = texture_rect.x2, gh = texture_rect.y2;
                texture_rect.rb.add(texture_rect.lt);
                tgt->SetTextureRect(texture_rect);
                tgt->TextureOn();
                tgt->SetStretchTexture(true);
                if (tgt != slot)
                {
                    // вписать в квадрат 40x40 (в пикселях 1080p), по центру плитки
                    const float W = float(std::max<u32>(Device.dwWidth, 1)), H = float(std::max<u32>(Device.dwHeight, 1));
                    const float box = 40.f * H / 1080.f;
                    const float sc = box / std::max(gw, gh);
                    const float pw = gw * sc, ph = gh * sc;
                    const Fvector2 ss = slot->GetWndSize();
                    const float kx = UI_BASE_WIDTH / W, ky = UI_BASE_HEIGHT / H;
                    tgt->SetWndSize(Fvector2().set(pw * kx, ph * ky));
                    tgt->SetWndPos(Fvector2().set((ss.x - pw * kx) * 0.5f, (ss.y - ph * ky) * 0.5f));
                }
                if (!count && m_xrmpe_hud)
                {
                    wnd->TextItemControl()->SetTextColor(color_rgba(224, 64, 64, 255));
                    tgt->SetTextureColor(color_rgba(255, 255, 255, 255));
                }
                else if (!count)
                {
                    wnd->SetTextureColor(color_rgba(255, 255, 255, 0));
                    wnd->TextItemControl()->SetTextColor(color_rgba(255, 255, 255, 0));
                    slot->SetTextureColor(color_rgba(255, 255, 255, 100));
                }
                else
                {
                    wnd->SetTextureColor(color_rgba(255, 255, 255, 255));
                    wnd->TextItemControl()->SetTextColor(color_rgba(255, 255, 255, 255));
                    slot->SetTextureColor(color_rgba(255, 255, 255, 255));
                }
            }
            else
            {
                wnd->Show(false);
                if (!m_xrmpe_hud)
                    slot->SetTextureColor(color_rgba(255, 255, 255, 0));
                //slot->Show(false);
            }
        }
    }
}

void CUIMainIngameWnd::DrawMainIndicatorsForInventory()
{
    CActor* pActor = smart_cast<CActor*>(Level().CurrentViewEntity());
    if (!pActor)
        return;

    UpdateQuickSlots();
    UpdateBoosterIndicators(pActor->conditions().GetCurBoosterInfluences());

    for (const auto& slot : m_quick_slots_icons)
        if (slot->IsShown())
            slot->Draw();

    for (const auto& slot : m_quick_slots_texts)
        if (slot->IsShown())
            slot->Draw();

    if (m_ind_boost_psy && m_ind_boost_psy->IsShown())
    {
        m_ind_boost_psy->Update();
        m_ind_boost_psy->Draw();
    }

    if (m_ind_boost_radia && m_ind_boost_radia->IsShown())
    {
        m_ind_boost_radia->Update();
        m_ind_boost_radia->Draw();
    }

    if (m_ind_boost_chem && m_ind_boost_chem->IsShown())
    {
        m_ind_boost_chem->Update();
        m_ind_boost_chem->Draw();
    }

    if (m_ind_boost_wound && m_ind_boost_wound->IsShown())
    {
        m_ind_boost_wound->Update();
        m_ind_boost_wound->Draw();
    }

    if (m_ind_boost_weight && m_ind_boost_weight->IsShown())
    {
        m_ind_boost_weight->Update();
        m_ind_boost_weight->Draw();
    }

    if (m_ind_boost_health && m_ind_boost_health->IsShown())
    {
        m_ind_boost_health->Update();
        m_ind_boost_health->Draw();
    }

    if (m_ind_boost_power && m_ind_boost_power->IsShown())
    {
        m_ind_boost_power->Update();
        m_ind_boost_power->Draw();
    }

    if (m_ind_boost_rad && m_ind_boost_rad->IsShown())
    {
        m_ind_boost_rad->Update();
        m_ind_boost_rad->Draw();
    }

    m_ui_hud_states->DrawZoneIndicators();
}

void CUIMainIngameWnd::UpdateBoosterIndicators(const CEntityCondition::BOOSTER_MAP& influences)
{
    if (m_ind_boost_psy)
        m_ind_boost_psy->Show(false);
    if (m_ind_boost_radia)
        m_ind_boost_radia->Show(false);
    if (m_ind_boost_chem)
        m_ind_boost_chem->Show(false);
    if (m_ind_boost_wound)
        m_ind_boost_wound->Show(false);
    if (m_ind_boost_weight)
        m_ind_boost_weight->Show(false);
    if (m_ind_boost_health)
        m_ind_boost_health->Show(false);
    if (m_ind_boost_power)
        m_ind_boost_power->Show(false);
    if (m_ind_boost_rad)
        m_ind_boost_rad->Show(false);

    LPCSTR str_flag = "ui_slow_blinking_alpha";
    u8 flags = 0;
    flags |= LA_CYCLIC;
    flags |= LA_ONLYALPHA;
    flags |= LA_TEXTURECOLOR;

    for(const auto& [_, booster] : influences)
    {
        switch (booster.m_type)
        {
        case eBoostHpRestore:
        {
            if (m_ind_boost_health)
            {
                m_ind_boost_health->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_health->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_health->ResetColorAnimation();
            }
            break;
        }
        case eBoostPowerRestore:
        {
            if (m_ind_boost_power)
            {
                m_ind_boost_power->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_power->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_power->ResetColorAnimation();
            }
            break;
        }
        case eBoostRadiationRestore:
        {
            if (m_ind_boost_rad)
            {
                m_ind_boost_rad->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_rad->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_rad->ResetColorAnimation();
            }
            break;
        }
        case eBoostBleedingRestore:
        {
            if (m_ind_boost_wound)
            {
                m_ind_boost_wound->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_wound->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_wound->ResetColorAnimation();
            }
            break;
        }
        case eBoostMaxWeight:
        {
            if (m_ind_boost_weight)
            {
                m_ind_boost_weight->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_weight->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_weight->ResetColorAnimation();
            }
            break;
        }
        case eBoostRadiationImmunity:
        case eBoostRadiationProtection:
        {
            if (m_ind_boost_radia)
            {
                m_ind_boost_radia->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_radia->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_radia->ResetColorAnimation();
            }
            break;
        }
        case eBoostTelepaticImmunity:
        case eBoostTelepaticProtection:
        {
            if (m_ind_boost_psy)
            {
                m_ind_boost_psy->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_psy->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_psy->ResetColorAnimation();
            }
            break;
        }
        case eBoostChemicalBurnImmunity:
        case eBoostChemicalBurnProtection:
        {
            if (m_ind_boost_chem)
            {
                m_ind_boost_chem->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_chem->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_chem->ResetColorAnimation();
            }
            break;
        }
        }
    }
}
