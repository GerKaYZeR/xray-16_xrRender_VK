#include "stdafx.h"
#include "Layers/xrRender/light.h"
#include "xrCDB/Intersect.hpp"

namespace xray::render::RENDER_NAMESPACE
{
const u32 delay_small_min = 1;
const u32 delay_small_max = 3;
const u32 delay_large_min = 10;
const u32 delay_large_max = 20;
const u32 cullfragments = 4;

void light::vis_prepare(CBackend& cmd_list)
{
    if (int(indirect_photons) != ps_r2_GI_photons)
        gi_generate();

    //	. test is sheduled for future	= keep old result
    //	. test time comes :)
    //		. camera inside light volume	= visible,	shedule for 'small' interval
    //		. perform testing				= ???,		pending

    u32 frame = Device.dwFrame;
#if defined(USE_VK)
    // Ответ приходит через два кадра и забирается здесь; до него источник остаётся таким, каким был.
    if (vis.pending)
    {
        const u32 age = frame - vis.query_frame;
        if (vis.query_epoch != RImplementation.occq_epoch())
        {
            vis.pending = false;
            vis.visible = true;
        }
        else if (age > 4) // источника не было в кадре -- ответ про старый вид
        {
            RImplementation.occq_get(vis.query_id);
            vis.pending = false;
            vis.visible = true;
            vis.misses = 0;
        }
        else if (!RImplementation.occq_ready(vis.query_id))
            return;
        else
        {
            vis.pending = false;
            // Гаснет только после двух ответов подряд «не видно», загорается сразу.
            if (RImplementation.occq_get(vis.query_id) > cullfragments)
                vis.misses = 0;
            else if (vis.misses < 2)
                ++vis.misses;
            vis.visible = vis.misses < 2;
            vis.frame2test = vis.misses ? frame : frame + ::Random.randI(delay_large_min, delay_large_max);
        }
    }
#endif
    if (frame < vis.frame2test)
        return;

    float safe_area = VIEWPORT_NEAR;
    {
        float a0 = deg2rad(Device.fFOV * Device.fASPECT / 2.f);
        float a1 = deg2rad(Device.fFOV / 2.f);
        float x0 = VIEWPORT_NEAR / _cos(a0);
        float x1 = VIEWPORT_NEAR / _cos(a1);
        float c = _sqrt(x0 * x0 + x1 * x1);
        safe_area = _max(_max(VIEWPORT_NEAR, _max(x0, x1)), c);
    }

    // Msg	("sc[%f,%f,%f]/c[%f,%f,%f] - sr[%f]/r[%f]",VPUSH(spatial.center),VPUSH(position),spatial.radius,range);
    // Msg	("dist:%f, sa:%f",Device.vCameraPosition.distance_to(spatial.center),safe_area);
    bool skiptest = false;
    if (ps_r2_ls_flags.test(R2FLAG_EXP_DONT_TEST_UNSHADOWED) && !flags.bShadow)
        skiptest = true;
    if (ps_r2_ls_flags.test(R2FLAG_EXP_DONT_TEST_SHADOWED) && flags.bShadow)
        skiptest = true;
#if defined(XR_PLATFORM_ANDROID)
    // Источники с тенью запросом перекрытия не проверяем. Ответ приходит кадром
    // позже, и то одна, то другая грань всенаправленного света (костёр, лампа)
    // объявлялась невидимой: её сектор гас на кадр -- тени вокруг мигали.
    // Таких источников в кадре единицы, и без запросов кадр не медленнее
    // (у костра на базе 56 мс против 57,5); остальные источники проверяются.
    // 24.12: причина мигания найдена и убрана (чужой ответ, см. vkBackend.cpp, context_begin), но проверять такие
    // источники незачем: рядом с камерой они видны, а дальние занимают в карте теней крохи.
    if (flags.bShadow)
        skiptest = true;
#endif
    if (skiptest || Device.vCameraPosition.distance_to(spatial.sphere.P) <= (spatial.sphere.R * 1.01f + safe_area))
    { // small error
        vis.visible = true;
        vis.pending = false;
        vis.misses = 0;
        vis.frame2test = frame + ::Random.randI(delay_small_min, delay_small_max);
        return;
    }

    // Предыдущий запрос ещё висит (кадр обновления vis_update пропущен): забираем его, иначе имя запроса теряется при
    // новом occq_begin (утечка имён Vulkan, 6.11).
    if (vis.pending)
    {
        RImplementation.occq_get(vis.query_id);
        vis.pending = false;
    }
    // testing
    vis.pending = true;
    xform_calc();
    cmd_list.set_xform_world(m_xform);
    vis.query_order = RImplementation.occq_begin(vis.query_id);
    vis.query_frame = frame;
    vis.query_epoch = RImplementation.occq_epoch();
    //	Hack: Igor. Light is visible if it's frutum is visible. (Only for volumetric)
    //	Hope it won't slow down too much since there's not too much volumetric lights
    //	TODO: sort for performance improvement if this technique hurts
    if ((flags.type == IRender_Light::SPOT) && flags.bShadow && flags.bVolumetric)
        cmd_list.set_Stencil(FALSE);
    else
        cmd_list.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00);
    RImplementation.Target->draw_volume(cmd_list, this);
    RImplementation.occq_end(vis.query_id);
}

void light::vis_update()
{
#if defined(USE_VK)
    return; // ответ забирает vis_prepare через два кадра
#endif
    //	. not pending	->>> return (early out)
    //	. test-result:	visible:
    //		. shedule for 'large' interval
    //	. test-result:	invisible:
    //		. shedule for 'next-frame' interval

    if (!vis.pending)
        return;

    const u32 frame = Device.dwFrame;

    // Ответ запрашивается в том же кадре, в котором выдан запрос, так что на
    // Android его почти никогда нет -- а ждать нельзя, это останавливает весь
    // конвейер. Берём ответ прошлого кадра: источники света за кадр никуда
    // далеко не денутся, а отсев при этом продолжает работать. Без него все
    // источники рисуются каждый кадр, и одна эта разница -- полсотни
    // миллисекунд.
    bool ready = true;
    const auto fragments = RImplementation.occq_get(vis.query_id, &ready);

    if (!ready)
    {
        vis.pending = false;
        vis.frame2test = frame + 1;
        return; // vis.visible остаётся прежним
    }

    // Log					("",fragments);
#if defined(USE_OGL) && defined(XR_PLATFORM_ANDROID)
    // ES отвечает на запрос перекрытия «да/нет», а не числом пикселей, так что
    // сравнивать с порогом в четыре пикселя нельзя: единица никогда не больше
    // четырёх, и всякий источник света, чей запрос успел ответить, объявлялся
    // невидимым. Свет гас на одном кадре и загорался на следующем -- картинка
    // мигала светлым и тёмным по нескольку раз в секунду.
    vis.visible = (fragments > 0);
#else
    vis.visible = (fragments > cullfragments);
#endif
    vis.pending = false;
    if (vis.visible)
    {
        vis.frame2test = frame + ::Random.randI(delay_large_min, delay_large_max);
    }
    else
    {
        vis.frame2test = frame + 1;
    }
}
} // namespace xray::render::RENDER_NAMESPACE
