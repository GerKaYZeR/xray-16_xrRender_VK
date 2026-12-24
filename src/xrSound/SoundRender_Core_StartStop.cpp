#include "stdafx.h"

#include "SoundRender_Core.h"
#include "SoundRender_Emitter.h"
#include "SoundRender_Target.h"
#include "SoundRender_Source.h"

void CSoundRender_Core::i_start(CSoundRender_Emitter* E) const
{
    R_ASSERT1_CURE(E, { return; });

    // Search lowest-priority target
    float Ptarget = flt_max;
    CSoundRender_Target* T = nullptr;
    for (const auto Ttest : s_targets)
    {
        if (Ttest->get_priority() < Ptarget)
        {
            T = Ttest;
            Ptarget = Ttest->get_priority();
        }
    }

    // Stop currently playing
    if (T->get_emitter())
        T->get_emitter()->cancel();

#if defined(XR_PLATFORM_ANDROID)
    // Журнал длинных звуков (фразы): чтобы видеть, откуда начинается воспроизведение.
    if (psSoundLogAll || (E->get_length_sec() > 2.f && snd_diag_allowed()))
        Msg("* Звук: старт %s, курсор %.2f с из %.2f, время %.2f", E->source()->file_name(),
            E->get_cursor_sec_dbg(), E->get_length_sec(), fTimer_Value);
#endif
    // Associate
    E->target = T;
    E->target->start(E);
}

bool CSoundRender_Core::i_allow_play(const CSoundRender_Emitter* E)
{
    // Search available target
    const float Ptest = E->priority();
#if defined(XR_PLATFORM_ANDROID)
    // Источник занят -- отнимаем его у другого звука, только если новый заметно важнее (в 1.3 раза). Без запаса
    // звуки одной громкости (огненные аномалии, ветер, музыка) отнимали источник друг у друга каждые полсекунды:
    // каждый обрывался и начинался заново (14.10, сохранение «Баги со звуком»). Свободный источник -- сразу.
    return std::any_of(s_targets.begin(), s_targets.end(), [Ptest](const CSoundRender_Target* target)
    {
        return !target->get_emitter() || target->get_priority() * 1.3f < Ptest;
    });
#else
    return std::any_of(s_targets.begin(), s_targets.end(), [Ptest](const CSoundRender_Target* target)
    {
        return target->get_priority() < Ptest;
    });
#endif
}
