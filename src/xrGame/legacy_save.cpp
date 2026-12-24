#include "StdAfx.h"
#include "legacy_save.h"
#include "ai_space.h"
#include "alife_simulator.h"
#include "alife_simulator_header.h"
#include "xrServerEntities/alife_space.h"
#include "xrServerEntities/inventory_space.h"

namespace legacy_save
{
namespace
{
u32 g_client_data_version = 0;
}

u32 min_alife_version()
{
    return ShadowOfChernobylMode ? SOC_RETAIL_VERSION : ClearSkyMode ? CS_RETAIL_VERSION : COP_RETAIL_VERSION;
}

u32 alife_version()
{
    const CALifeSimulator* alife = ai().get_alife();
    return alife ? alife->header().version() : ALIFE_VERSION;
}

bool soc_registries() { return ShadowOfChernobylMode && alife_version() <= SOC_RETAIL_VERSION; }

bool cs_cop_registries()
{
    const u32 v = alife_version();
    return !ShadowOfChernobylMode && (v == CS_RETAIL_VERSION || v == COP_RETAIL_VERSION);
}

bool cop_registries() { return !ShadowOfChernobylMode && alife_version() == COP_RETAIL_VERSION; }

// Клиентские данные розничной ЧН устроены как у ТЧ (сверено по сохранению ЧН 1.5.10: актёр, его состояние,
// предметы, оружие): лекарств, бустеров, быстрых слотов, выбранного прицела ещё не было, слоты -- с нуля.
bool soc_client_data()
{
    return g_client_data_version == SOC_RETAIL_VERSION || g_client_data_version == CS_RETAIL_VERSION;
}

u32 client_data_version() { return g_client_data_version; }

client_data_scope::client_data_scope(u32 version) : m_prev(g_client_data_version)
{
    g_client_data_version = version;
}

client_data_scope::~client_data_scope() { g_client_data_version = m_prev; }

u8 client_data_code(u32 version)
{
    switch (version)
    {
    case SOC_RETAIL_VERSION: return 1;
    case CS_RETAIL_VERSION: return 2;
    case COP_RETAIL_VERSION: return 3;
    default: return 0;
    }
}

u32 client_data_version_from_code(u8 code)
{
    switch (code)
    {
    case 1: return SOC_RETAIL_VERSION;
    case 2: return CS_RETAIL_VERSION;
    case 3: return COP_RETAIL_VERSION;
    default: return 0;
    }
}

u16 soc_slot(u8 slot)
{
    // В ТЧ слоты считались с нуля (нож -- 0), в OpenXRay -- с единицы; 0xff -- «нет слота».
    if (slot == u8(-1) || slot > 10)
        return NO_ACTIVE_SLOT;
    return u16(slot + 1);
}
} // namespace legacy_save
