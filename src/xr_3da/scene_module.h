#pragma once
#include "xrEngine/EngineAPI.h"

class SceneModule final : public GameModule
{
public:
    void initialize(Factory_Create*& pCreate, Factory_Destroy*& pDestroy) override;
    void finalize() override;
    IGame_Persistent* create_persistent() override;
    void destroy_persistent(IGame_Persistent*& persistent) override;
};
extern SceneModule sceneModule;
