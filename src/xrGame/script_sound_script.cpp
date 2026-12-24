////////////////////////////////////////////////////////////////////////////
//	Module 		: script_sound_script.cpp
//	Created 	: 06.02.2004
//  Modified 	: 06.02.2004
//	Author		: Dmitriy Iassenev
//	Description : XRay Script sound class script export
////////////////////////////////////////////////////////////////////////////

#include "pch_script.h"

#include "script_sound.h"
#include "script_game_object.h"

// Защита от пустого объекта звука: скрипт мог вызвать метод у звука, которого не удалось создать (нет файла) -- раньше это был вылет.
static bool script_sound_playing(const CScriptSound* self) { return self && self->IsPlaying(); }
static void script_sound_stop(CScriptSound* self) { if (self) self->Stop(); }
static void script_sound_stop_deferred(CScriptSound* self) { if (self) self->StopDeferred(); }


// Защита от пустого объекта звука (15.11): скрипт вызывал метод у sound_object, чей указатель на C++-часть пуст (звук не создан или
// уже уничтожен) -- вылет по адресу 0x8 в SetVolume у военных в ТЧ/ЗП. Все методы идут через проверку указателя.
static u32 ss_length(CScriptSound* s) { return s ? s->Length() : 0; }
static Fvector ss_get_position(CScriptSound* s) { return s ? s->GetPosition() : Fvector().set(0, 0, 0); }
static void ss_set_position(CScriptSound* s, const Fvector& p) { if (s) s->SetPosition(p); }
static void ss_play1(CScriptSound* s, CScriptGameObject* o) { if (s) s->Play(o); }
static void ss_play2(CScriptSound* s, CScriptGameObject* o, float d) { if (s) s->Play(o, d); }
static void ss_play3(CScriptSound* s, CScriptGameObject* o, float d, int f) { if (s) s->Play(o, d, f); }
static void ss_play_at1(CScriptSound* s, CScriptGameObject* o, const Fvector& p) { if (s) s->PlayAtPos(o, p); }
static void ss_play_at2(CScriptSound* s, CScriptGameObject* o, const Fvector& p, float d) { if (s) s->PlayAtPos(o, p, d); }
static void ss_play_at3(CScriptSound* s, CScriptGameObject* o, const Fvector& p, float d, int f) { if (s) s->PlayAtPos(o, p, d, f); }
static void ss_play_nf(CScriptSound* s, CScriptGameObject* o, u32 f, float d, Fvector p, float v) { if (s) s->PlayNoFeedback(o, f, d, p, v); }
static void ss_attach_tail(CScriptSound* s, LPCSTR n) { if (s) s->AttachTail(n); }
static float ss_get_freq(CScriptSound* s) { return s ? s->GetFrequency() : 0.f; }
static void ss_set_freq(CScriptSound* s, float v) { if (s) s->SetFrequency(v); }
static float ss_get_min(CScriptSound* s) { return s ? s->GetMinDistance() : 0.f; }
static void ss_set_min(CScriptSound* s, float v) { if (s) s->SetMinDistance(v); }
static float ss_get_max(CScriptSound* s) { return s ? s->GetMaxDistance() : 0.f; }
static void ss_set_max(CScriptSound* s, float v) { if (s) s->SetMaxDistance(v); }
static float ss_get_volume(CScriptSound* s) { return s ? s->GetVolume() : 0.f; }
static void ss_set_volume(CScriptSound* s, float v) { if (s) s->SetVolume(v); }

void CScriptSound::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)
    [
        class_<CSound_params>("sound_params")
            .def_readwrite("position", &CSound_params::position)
            .def_readwrite("volume", &CSound_params::volume)
            .def_readwrite("frequency", &CSound_params::freq)
            .def_readwrite("min_distance", &CSound_params::min_distance)
            .def_readwrite("max_distance", &CSound_params::max_distance),

        class_<CScriptSound>("sound_object")
            .enum_("sound_play_type")
            [
                value("looped", sm_Looped),
                value("s2d", sm_2D),
                value("s3d", 0)
            ]
            .property("frequency", &ss_get_freq, &ss_set_freq)
            .property("min_distance", &ss_get_min, &ss_set_min)
            .property("max_distance", &ss_get_max, &ss_set_max)
            .property("volume", &ss_get_volume, &ss_set_volume)
            .def(constructor<LPCSTR>())
            .def(constructor<LPCSTR, ESoundTypes>())
            .def("get_position", &ss_get_position)
            .def("set_position", &ss_set_position)
            .def("play", &ss_play1)
            .def("play", &ss_play2)
            .def("play", &ss_play3)
            .def("play_at_pos", &ss_play_at1)
            .def("play_at_pos", &ss_play_at2)
            .def("play_at_pos", &ss_play_at3)
            .def("play_no_feedback", &ss_play_nf)
            .def("stop", &script_sound_stop)
            .def("stop_deffered", &script_sound_stop_deferred)
            .def("stop_deferred", &script_sound_stop_deferred)
            .def("playing", &script_sound_playing)
            .def("length", &ss_length)
            .def("attach_tail", &ss_attach_tail)
    ];
}
