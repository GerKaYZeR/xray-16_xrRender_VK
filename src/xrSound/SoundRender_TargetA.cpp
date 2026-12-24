#include "stdafx.h"

#include "SoundRender_TargetA.h"
#include "SoundRender_Emitter.h"
#include "SoundRender_Source.h"

CSoundRender_TargetA::CSoundRender_TargetA()
{
}

bool CSoundRender_TargetA::_initialize()
{
    A_CHK(alGenBuffers(sdef_target_count_submit, pBuffers));
    alGenSources(1, &pSource);
    const ALenum error = alGetError();
    if (AL_NO_ERROR == error)
    {
        A_CHK(alSourcei(pSource, AL_LOOPING, AL_FALSE));
        A_CHK(alSourcef(pSource, AL_MIN_GAIN, 0.f));
        A_CHK(alSourcef(pSource, AL_MAX_GAIN, 1.f));
        A_CHK(alSourcef(pSource, AL_GAIN, cache_gain));
        A_CHK(alSourcef(pSource, AL_PITCH, cache_pitch));
        return true;
    }
    Msg("! sound: OpenAL: Can't create source. Error: %s.", static_cast<pcstr>(alGetString(error)));
    return false;
}

void CSoundRender_TargetA::_destroy()
{
    // clean up target
    if (alIsSource(pSource))
        alDeleteSources(1, &pSource);
    A_CHK(alDeleteBuffers(sdef_target_count_submit, pBuffers));
}

void CSoundRender_TargetA::_restart()
{
    _destroy();
    _initialize();
}

void CSoundRender_TargetA::start(CSoundRender_Emitter* E)
{
    inherited::start(E);

    const auto& info = m_pEmitter->source()->data_info();
    const bool mono = info.channels == 1;

    if (info.format == SoundFormat::Float32)
        dataFormat = mono ? AL_FORMAT_MONO_FLOAT32 : AL_FORMAT_STEREO_FLOAT32;
    else
        dataFormat = mono ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;

    sampleRate = info.samplesPerSec;
}

void CSoundRender_TargetA::render()
{
    inherited::render();

    submit_all_buffers();

    A_CHK(alSourceQueueBuffers(pSource, sdef_target_count_submit, pBuffers));
    A_CHK(alSourcePlay(pSource));
}

void CSoundRender_TargetA::stop()
{
#if defined(XR_PLATFORM_ANDROID)
    // Сколько звука фразы осталось несыгранным в момент остановки (для поиска обрезанных концов фраз):
    // сыграно = заполнено в очередь - ещё в очереди.
    if (rendering && m_pEmitter && m_pEmitter->get_length_sec() > 2.f && snd_diag_allowed())
    {
        ALint queued = 0, processed = 0, offset = 0;
        alGetSourcei(pSource, AL_BUFFERS_QUEUED, &queued);
        alGetSourcei(pSource, AL_BUFFERS_PROCESSED, &processed);
        alGetSourcei(pSource, AL_SAMPLE_OFFSET, &offset);
        alGetError();
        const auto& info = m_pEmitter->source()->data_info();
        const float bps = float(_max(info.avgBytesPerSec, 1u));
        const float filled = float(m_pEmitter->get_cursor(true)) / bps;
        const float pending = float(_max(queued - processed, 0)) * sdef_target_block / 1000.f -
            (info.samplesPerSec ? float(offset) / float(info.samplesPerSec) : 0.f);
        const float played = filled - _max(pending, 0.f);
        Msg("* Звук: стоп %s, сыграно %.2f с из %.2f, в очереди %.2f с", m_pEmitter->source()->file_name(), played,
            m_pEmitter->get_length_sec(), pending);
    }
#endif
    if (rendering)
    {
        A_CHK(alSourceStop(pSource));
        A_CHK(alSourcei(pSource, AL_BUFFER, 0));
        A_CHK(alSourcei(pSource, AL_SOURCE_RELATIVE, TRUE));
    }
    inherited::stop();
}

void CSoundRender_TargetA::pause(bool paused)
{
    if (!rendering)
        return;
    if (paused)
        A_CHK(alSourcePause(pSource));
    else
        A_CHK(alSourcePlay(pSource));
}

void CSoundRender_TargetA::rewind()
{
    inherited::rewind();

    A_CHK(alSourceStop(pSource));
    A_CHK(alSourcei(pSource, AL_BUFFER, 0));

    submit_all_buffers();

    A_CHK(alSourceQueueBuffers(pSource, sdef_target_count_submit, pBuffers));
    A_CHK(alSourcePlay(pSource));
}

void CSoundRender_TargetA::update()
{
    inherited::update();

    ALint processed, state;
    ALenum error;

    /* Get relevant source info */
    alGetSourcei(pSource, AL_SOURCE_STATE, &state);
    alGetSourcei(pSource, AL_BUFFERS_PROCESSED, &processed);
    if ((error = alGetError()) != AL_NO_ERROR)
    {
        Msg("! %s:: source state check failed (0x%d)", __FUNCTION__, error);
        return;
    }

    while (processed > 0)
    {
        ALuint BufferID;
        A_CHK(alSourceUnqueueBuffers(pSource, 1, &BufferID));

        submit_buffer(BufferID);

        A_CHK(alSourceQueueBuffers(pSource, 1, &BufferID));
        processed--;
        if ((error = alGetError()) != AL_NO_ERROR)
        {
            Msg("! %s:: buffering data failed (0x%d)", __FUNCTION__, error);
            return;
        }
    }

    /* Make sure the source hasn't underrun */
    if (state != AL_PLAYING && state != AL_PAUSED)
    {
        ALint queued;

        /* If no buffers are queued, playback is finished */
        alGetSourcei(pSource, AL_BUFFERS_QUEUED, &queued);
        if (queued == 0)
            return;

        alSourcePlay(pSource);
        if ((error = alGetError()) != AL_NO_ERROR)
        {
            Msg("! %s:: restarting playback failed (0x%d)", __FUNCTION__, error);
            return;
        }
#if defined(XR_PLATFORM_ANDROID)
        // Очередь из sdef_target_count_submit буферов по sdef_target_block мс
        // кончилась, пока кадр стоял: звук молчал всё остальное время.
        if (m_pEmitter && SoundRender)
        {
            const float queue_s = sdef_target_count_submit * sdef_target_block / 1000.f;
            const float stall = SoundRender->fTimer_Delta - queue_s;
            if (stall > 0.05f)
            {
                if (snd_diag_allowed())
                    Msg("* Звук: очередь опустела, простой %.0f мс -- время фразы сдвинуто", stall * 1000.f);
                m_pEmitter->shift_timeline(stall);
            }
        }
#endif
    }
}

void CSoundRender_TargetA::fill_parameters()
{
    R_ASSERT1_CURE(m_pEmitter, { return; });
    inherited::fill_parameters();

    // 3D params
    const auto& src = m_pEmitter->p_source;
    const auto& pos = src.position;

    A_CHK(alSourcef (pSource, AL_REFERENCE_DISTANCE, src.min_distance));
    A_CHK(alSourcef (pSource, AL_MAX_DISTANCE,       src.max_distance));
    A_CHK(alSource3f(pSource, AL_POSITION,           pos.x, pos.y, -pos.z));
    A_CHK(alSourcei (pSource, AL_SOURCE_RELATIVE,    m_pEmitter->b2D));
    A_CHK(alSourcef (pSource, AL_ROLLOFF_FACTOR,     psSoundRolloff));

    float _gain = m_pEmitter->smooth_volume;
    clamp(_gain, EPS_S, 1.f);
    if (!fsimilar(_gain, cache_gain, 0.01f))
    {
        cache_gain = _gain;
        A_CHK(alSourcef(pSource, AL_GAIN, _gain));
    }

    float _pitch = src.freq;
    if (!m_pEmitter->bIgnoringTimeFactor)
        _pitch *= psSoundTimeFactor; //--#SM+#-- Correct sound "speed" by time factor
    clamp(_pitch, EPS_L, 100.f); //--#SM+#-- Increase sound frequency (speed) limit

    if (!fsimilar(_pitch, cache_pitch))
    {
        cache_pitch = _pitch;
        A_CHK(alSourcef(pSource, AL_PITCH, _pitch));
    }
}

void CSoundRender_TargetA::submit_buffer(ALuint BufferID) const
{
    R_ASSERT1_CURE(m_pEmitter, { return; });
    const auto [data, dataSize] = m_pEmitter->obtain_block();
    A_CHK(alBufferData(BufferID, dataFormat, data, static_cast<ALsizei>(dataSize), sampleRate));
}

void CSoundRender_TargetA::submit_all_buffers() const
{
    for (const auto buffer : pBuffers)
        submit_buffer(buffer);
}
