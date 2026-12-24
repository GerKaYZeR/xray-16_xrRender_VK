#include "StdAfx.h"
#include "hud_item_object.h"
#if defined(XR_PLATFORM_ANDROID)
#include "player_hud.h"
#endif

CHudItemObject::CHudItemObject() {}
CHudItemObject::~CHudItemObject() {}
IFactoryObject* CHudItemObject::_construct()
{
    CInventoryItemObject::_construct();
    CHudItem::_construct();
    return (this);
}

void CHudItemObject::Load(LPCSTR section)
{
    CInventoryItemObject::Load(section);
    CHudItem::Load(section);
}

bool CHudItemObject::Action(u16 cmd, u32 flags)
{
    if (CInventoryItemObject::Action(cmd, flags))
        return (true);
    return (CHudItem::Action(cmd, flags));
}

void CHudItemObject::SwitchState(u32 S) { CHudItem::SwitchState(S); }
void CHudItemObject::OnStateSwitch(u32 S, u32 oldState) { CHudItem::OnStateSwitch(S, oldState); }
void CHudItemObject::OnMoveToRuck(const SInvItemPlace& prev)
{
    CInventoryItemObject::OnMoveToRuck(prev);
    CHudItem::OnMoveToRuck(prev);
}

void CHudItemObject::OnEvent(NET_Packet& P, u16 type)
{
    CInventoryItemObject::OnEvent(P, type);
    CHudItem::OnEvent(P, type);
}

void CHudItemObject::OnH_A_Chield()
{
    CHudItem::OnH_A_Chield();
    CInventoryItemObject::OnH_A_Chield();
}

void CHudItemObject::OnH_B_Chield()
{
    CInventoryItemObject::OnH_B_Chield();
    CHudItem::OnH_B_Chield();
}

void CHudItemObject::OnH_B_Independent(bool just_before_destroy)
{
    CHudItem::OnH_B_Independent(just_before_destroy);
    CInventoryItemObject::OnH_B_Independent(just_before_destroy);
}

void CHudItemObject::OnH_A_Independent()
{
    CHudItem::OnH_A_Independent();
    CInventoryItemObject::OnH_A_Independent();
}

bool CHudItemObject::net_Spawn(CSE_Abstract* DC)
{
    return (CInventoryItemObject::net_Spawn(DC) && CHudItem::net_Spawn(DC));
}

void CHudItemObject::net_Destroy()
{
#if defined(XR_PLATFORM_ANDROID)
    // Предмет уничтожают, не вынув из рук (снятие с худа делается только при
    // выпадении из инвентаря и перекладывании в рюкзак). Худ держал бы висячий
    // указатель и падал в player_hud::update -- так вылетала игра после выбора
    // группировки в диалоге Faction Commander (детектор в левой руке).
    if (g_player_hud && HudItemData())
    {
        Msg("! HUD: [%s] destroyed while in hands, detaching", cNameSect().c_str());
        g_player_hud->detach_item(this);
    }
#endif
    CHudItem::net_Destroy();
    CInventoryItemObject::net_Destroy();
}

bool CHudItemObject::ActivateItem() { return (CHudItem::ActivateItem()); }
void CHudItemObject::DeactivateItem() { CHudItem::DeactivateItem(); }
void CHudItemObject::UpdateCL()
{
    CInventoryItemObject::UpdateCL();
    CHudItem::UpdateCL();
}

void CHudItemObject::renderable_Render(u32 context_id, IRenderable* root) { CHudItem::renderable_Render(context_id, root); }
void CHudItemObject::on_renderable_Render(u32 context_id, IRenderable* root) { CInventoryItemObject::renderable_Render(context_id, root); }
