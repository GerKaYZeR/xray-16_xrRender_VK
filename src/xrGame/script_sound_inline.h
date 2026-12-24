////////////////////////////////////////////////////////////////////////////
//	Module 		: script_sound_inline.h
//	Created 	: 06.02.2004
//  Modified 	: 06.02.2004
//	Author		: Dmitriy Iassenev
//	Description : XRay Script sound class inline functions
////////////////////////////////////////////////////////////////////////////

#pragma once

IC u32 CScriptSound::Length()
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return 0;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    return iFloor(m_sound.get_length_sec() * 1000.0f);
}

IC void CScriptSound::Play(CScriptGameObject* object) { Play(object, 0.f, 0); }
IC void CScriptSound::Play(CScriptGameObject* object, float delay) { Play(object, delay, 0); }
IC void CScriptSound::PlayAtPos(CScriptGameObject* object, const Fvector& position)
{
    PlayAtPos(object, position, 0.f, 0);
}

IC void CScriptSound::PlayAtPos(CScriptGameObject* object, const Fvector& position, float delay)
{
    PlayAtPos(object, position, delay, 0);
}

IC void CScriptSound::SetMinDistance(const float fMinDistance)
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    m_sound.set_range(fMinDistance, GetMaxDistance());
}

IC void CScriptSound::SetMaxDistance(const float fMaxDistance)
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    m_sound.set_range(GetMinDistance(), fMaxDistance);
}

IC float CScriptSound::GetFrequency() const
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return 0.f;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    return (m_sound.get_params()->freq);
}

IC float CScriptSound::GetMinDistance() const
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return 0.f;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    return (m_sound.get_params()->min_distance);
}

IC float CScriptSound::GetMaxDistance() const
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return 0.f;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    return (m_sound.get_params()->max_distance);
}

IC float CScriptSound::GetVolume() const
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return 0.f;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    return (m_sound.get_params()->volume);
}

IC bool CScriptSound::IsPlaying() const
{
    //  commented for comfort work with -nosound command line option
    //	VERIFY				(m_sound._handle());
    return (!!m_sound._feedback());
}

IC void CScriptSound::AttachTail(LPCSTR caSoundName) { if (m_sound._get()) m_sound.attach_tail(caSoundName); }
IC void CScriptSound::Stop()
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    m_sound.stop();
}

IC void CScriptSound::StopDeferred()
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    m_sound.stop_deferred();
}

IC void CScriptSound::SetPosition(const Fvector& position)
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    m_sound.set_position(position);
}

IC void CScriptSound::SetFrequency(float frequency)
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    m_sound.set_frequency(frequency);
}

IC void CScriptSound::SetVolume(float volume)
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    m_sound.set_volume(volume);
}

IC const CSound_params* CScriptSound::GetParams()
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return nullptr;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    return (m_sound.get_params());
}

IC void CScriptSound::SetParams(CSound_params* sound_params)
{
#if defined(XR_PLATFORM_ANDROID)
    // Звук не создан (нет файла): запросы к нему раньше роняли игру (SetVolume у военных в ТЧ/ЗП, 15.11).
    if (!m_sound._get())
        return;
#endif
    VERIFY(m_sound._handle() || m_bIsNoSound);
    m_sound.set_params(sound_params);
}
