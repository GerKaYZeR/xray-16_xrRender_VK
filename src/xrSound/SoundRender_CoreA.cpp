#include "stdafx.h"
#pragma hdrstop

#include "SoundRender_CoreA.h"
#include "SoundRender_TargetA.h"
#include "OpenALDeviceList.h"
#include "SoundRender_EffectsA_EAX.h"

CSoundRender_CoreA::CSoundRender_CoreA(CSoundManager& p)
    : CSoundRender_Core(p)
{
    pDevice = nullptr;
    pDeviceList = nullptr;
    pContext = nullptr;
}

void CSoundRender_CoreA::_restart() { inherited::_restart(); }

void CSoundRender_CoreA::_initialize_devices_list()
{
    pDeviceList = xr_new<ALDeviceList>();

    if (0 == pDeviceList->GetNumDevices())
    {
        Log("! SOUND: OpenAL: No sound devices found.");
        bPresent = false;
        xr_delete(pDeviceList);
    }
    bPresent = true;
}

void CSoundRender_CoreA::_initialize()
{
    ZoneScoped;

    if (!pDeviceList)
    {
        VERIFY2(pDeviceList, "Probably incorrect initialization order. Make sure to call _initialize_devices_list() first.");
        bPresent = false;
        return;
    }

    pDeviceList->SelectBestDevice();
    R_ASSERT(snd_device_id >= 0 && snd_device_id < pDeviceList->GetNumDevices());
    const ALDeviceDesc& deviceDesc = pDeviceList->GetDeviceDesc(snd_device_id);

    // OpenAL device
    pDevice = alcOpenDevice(deviceDesc.name);
    if (!pDevice)
    {
        Log("! SOUND: OpenAL: Failed to create device.");
        bPresent = false;
        return;
    }

    // Get the device specifier.
    //const ALCchar* deviceSpecifier = alcGetString(pDevice, ALC_DEVICE_SPECIFIER);

    // Create context
    pContext = alcCreateContext(pDevice, nullptr);
    if (!pContext)
    {
        Log("! SOUND: OpenAL: Failed to create context.");
        bPresent = FALSE;
        alcCloseDevice(pDevice);
        pDevice = nullptr;
        return;
    }

    // clear errors
    alGetError();
    alcGetError(pDevice);

    // Set active context
    AC_CHK(alcMakeContextCurrent(pContext));

    // initialize listener
    A_CHK(alListener3f(AL_POSITION, 0.f, 0.f, 0.f));
    A_CHK(alListener3f(AL_VELOCITY, 0.f, 0.f, 0.f));
    Fvector orient[2] = {{0.f, 0.f, 1.f}, {0.f, 1.f, 0.f}};
    A_CHK(alListenerfv(AL_ORIENTATION, (const ALfloat*)&orient[0].x));
    A_CHK(alListenerf(AL_GAIN, 1.f));

    supports_float_pcm = alIsExtensionPresent("AL_EXT_FLOAT32")  // first is OpenAL Soft,
                      || alIsExtensionPresent("AL_EXT_float32"); // second is macOS

    supports_float_pcm &= psSoundFlags.test(ss_UseFloat32);

#if defined(XR_HAS_EAX)
    // Check for EAX extension
    if (deviceDesc.props.eax && !m_effects)
    {
        m_effects = xr_new<CSoundRender_EffectsA_EAX>();
        if (!m_effects->initialized())
        {
            Log("SOUND: OpenAL: Failed to initialize EAX.");
            xr_delete(m_effects);
        }
    }
#endif
    inherited::_initialize();

    // Pre-create targets
    CSoundRender_Target* T = nullptr;
#if defined(XR_PLATFORM_ANDROID)
    // 16 источников (значение из user.ltx) на базе ЧН не хватало: огненные аномалии, ветер и голоса отнимали
    // источники друг у друга, и звук каждые 1-2 с обрывался и начинался заново (14.10, «Баги со звуком»).
    // OpenAL Soft на Android держит 256 источников; берём не меньше 64.
    const u32 targets = u32(_max(psSoundTargets, 64));
#else
    const u32 targets = u32(psSoundTargets);
#endif
    for (u32 tit = 0; tit < targets; tit++)
    {
        T = xr_new<CSoundRender_TargetA>();
        if (T->_initialize())
        {
            s_targets.emplace_back(T);
        }
        else
        {
            Log("! SOUND: OpenAL: Max targets - ", tit);
            T->_destroy();
            xr_delete(T);
            break;
        }
    }
}

void CSoundRender_CoreA::set_master_volume(float f)
{
    if (bPresent)
        A_CHK(alListenerf(AL_GAIN, f));
}

void CSoundRender_CoreA::pause_device(bool pauseState)
{
#if defined(ALC_SOFT_pause_device)
    if (!bPresent || !pDevice || !alcIsExtensionPresent(pDevice, "ALC_SOFT_pause_device"))
        return;
    static auto pausefn = (LPALCDEVICEPAUSESOFT)alcGetProcAddress(pDevice, "alcDevicePauseSOFT");
    static auto resumefn = (LPALCDEVICERESUMESOFT)alcGetProcAddress(pDevice, "alcDeviceResumeSOFT");
    if (pauseState && pausefn)
        pausefn(pDevice);
    else if (!pauseState && resumefn)
        resumefn(pDevice);
#else
    (void)pauseState;
#endif
}

void CSoundRender_CoreA::check_device()
{
#if defined(ALC_SOFT_reopen_device)
    if (!bPresent || !pDevice)
        return;
    ALCint connected = 1;
    alcGetIntegerv(pDevice, ALC_CONNECTED, 1, &connected);
    if (connected)
        return;
    if (!alcIsExtensionPresent(pDevice, "ALC_SOFT_reopen_device"))
        return;
    static auto reopenfn = (LPALCREOPENDEVICESOFT)alcGetProcAddress(pDevice, "alcReopenDeviceSOFT");
    if (!reopenfn)
        return;
    // nullptr -- то устройство, которое система считает основным сейчас.
    const bool ok = reopenfn(pDevice, nullptr, nullptr) != ALC_FALSE;
    Msg("* SOUND: устройство вывода потеряно -- открыто заново: %s", ok ? "да" : "нет");
#endif
}

void CSoundRender_CoreA::_clear()
{
    inherited::_clear();
    xr_delete(m_effects);
    // remove targets
    for (auto& T : s_targets)
    {
        T->_destroy();
        xr_delete(T);
    }
    s_targets.clear();
    // Reset the current context to NULL.
    alcMakeContextCurrent(nullptr);
    // Release the context and the device.
    alcDestroyContext(pContext);
    pContext = nullptr;
    alcCloseDevice(pDevice);
    pDevice = nullptr;
    xr_delete(pDeviceList);
}

void CSoundRender_CoreA::update_listener(const Fvector& P, const Fvector& D, const Fvector& N, const Fvector& R, float dt)
{
    inherited::update_listener(P, D, N, R, dt);

    const auto listener = Listener.ToRHS();

    A_CHK(alListener3f(AL_POSITION, listener.position.x, listener.position.y, listener.position.z));
    A_CHK(alListener3f(AL_VELOCITY, 0.f, 0.f, 0.f));
    A_CHK(alListenerfv(AL_ORIENTATION, &listener.orientation[0].x));
}
