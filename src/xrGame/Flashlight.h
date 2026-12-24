#pragma once

#include "CustomDetector.h"

// Класс DET_FLSH из мода Gunslinger (OXR): фонарик в слоте детекторов (показ/скрытие как у детектора, зон не ищет).
class CFlashlight : public CCustomDetector
{
    typedef CCustomDetector inherited;

public:
    CFlashlight() = default;
    virtual ~CFlashlight() = default;

private:
    DECLARE_SCRIPT_REGISTER_FUNCTION(CGameObject);
};
