#pragma once

#include "WeaponMagazined.h"

// Класс WP_GAUSS из мода Gunslinger (OXR): ведёт себя как обычное магазинное оружие.
class CWeaponGauss : public CWeaponMagazined
{
    typedef CWeaponMagazined inherited;

public:
    CWeaponGauss() : CWeaponMagazined(SOUND_TYPE_WEAPON_SNIPERRIFLE) {}
    virtual ~CWeaponGauss() = default;

private:
    DECLARE_SCRIPT_REGISTER_FUNCTION(CWeaponMagazined);
};
