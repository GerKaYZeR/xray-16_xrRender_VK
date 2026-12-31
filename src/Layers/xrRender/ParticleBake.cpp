#include "stdafx.h"

#if defined(USE_VK)
#include "ParticleBake.h"
#include "ParticleEffect.h"
#include "ParticleBounds.h"

namespace xray::render::RENDER_NAMESPACE::PS
{
void particle_bake::create(u32 width, u32 height, u32 usualPlanes)
{
    tiles = PLANES;
    usual = usualPlanes;
    tileW = width / STEP + 2 * EDGE + 1;
    tileH = height / STEP + 2 * EDGE + 1;
    rt.create("$user$particles", tileW * tiles, tileH, D3DFMT_A16B16G16R16F);
    s_put.create("particles_bake_put", "$user$particles");
#if RENDER != R_R1
    s_put_sky.create("particles_bake_sky", "$user$particles");
#endif
    geom.create(FVF::F_LIT, RImplementation.Vertex.Buffer(), RImplementation.QuadIB);
}

// Летящая пыль -- до 6 слоёв на весь экран, каждый ~1,9 мс (SD685, журнал `_z31`). Её текстура растянута в разы, а
// непрозрачность -- 13 из 255, и в размере 1/8 она ничего не теряет; терялись бы края предметов. Поэтому глубина в сборке не участвует: плитка m хранит
// m ближайших спрайтов, сложенных вместе, и на экран кладётся плоскостью на глубине m-го спрайта с настоящей проверкой
// глубины. От дальней плоскости к ближней, каждый пиксель -- один раз (трафарет 0x80): он получает ровно те слои, что
// ближе сцены в этой точке. Спрайты смотрят на камеру, глубина у каждого одна. Плоскостей три (каждая лишняя стоит
// прохода по всему экрану): расхождение с прежним рисованием -- среднее 0,25, 99 % точек до 2, наибольшее 8 из 255
// (android/tools/particles/check_bake2.py).
// Общий код обеих семей рендера; в динамике слои кладутся иначе -- draw_depth.
void particle_bake::prepare(u32 width, u32 height, bool fold)
{
    count = 0;
    folded = fold && ps_r__part_fold && s_put_sky;
    if (!ps_r__part_bake || !rt || !s_put)
        return;

    struct sprite
    {
        CParticleEffect* effect;
        u32 index;
        float z;
        Fvector2 corner[4]; // координаты отсечения
        Fvector2 tc[4];
        u32 color;
        float area;
        shared_str texture;
    };
    static xr_vector<sprite> s_sprites;
    s_sprites.clear();
    static xr_vector<std::pair<shared_str, float>> s_defs;
    s_defs.clear();

    const Fmatrix& P = Device.mProject;
    const float W = float(width), H = float(height);
    viewW = W;
    viewH = H;
    auto& map = RImplementation.get_imm_context().mapSorted;
    // Все подходящие спрайты всех эффектов. До `_z37` бралась одна текстура, самая тяжёлая: вихрь (tornado_01_dust и vortex_dust,
    // 9 слоёв, две текстуры) складывался наполовину и стоил +12 мс.
    {
        for (auto* it = map.begin(); it != map.end(); ++it)
        {
            if (it->second.pVisual->Type != MT_PARTICLE_EFFECT)
                continue;
            auto* effect = static_cast<CParticleEffect*>(it->second.pVisual);
            CPEDef* def = effect->GetDefinition();
            if (!def || def->FaintMode() != CPEDef::faintAlpha ||
                0 != xr_stricmp(def->m_ShaderName.c_str(), "particles\\blend"))
                continue;
            const Shader* shader = effect->shader._get();
            const ShaderElement* element = shader ? shader->E[0]._get() : nullptr;
            if (!element || element->passes.empty() || !element->passes[0]->T || element->passes[0]->T->empty())
                continue;
            CTexture* texture = nullptr; // у мягких частиц динамики в списке есть ещё карта положений ($user$position)
            for (const auto& slot : *element->passes[0]->T)
                if (slot.second && slot.second->cName.c_str() && slot.second->cName.c_str()[0] != '$')
                    texture = slot.second._get();
            if (!texture)
                continue;
            const float texW = float(texture->get_Width()), texH = float(texture->get_Height());
            if (texW < 1.f || texH < 1.f)
                continue;
            effect->ForEachSprite(
                [&](u32 index, const Fvector& p, const Fvector& top, const Fvector& right, const Fvector2& lt,
                    const Fvector2& rb, u32 color)
                {
                    // Плотный дым -- прежним путём: у него слияние плоскостей было бы видно.
                    if ((color >> 24) > 24 || CParticleEffect::Faint(CPEDef::faintAlpha, color))
                        return;
                    Fvector v, t, r;
                    Device.mView.transform_tiny(v, p);
                    if (v.z < 0.3f) // у ближней плоскости -- прежним путём
                        return;
                    Device.mView.transform_dir(t, top);
                    Device.mView.transform_dir(r, right);
                    const float sx = P._11 / v.z, sy = P._22 / v.z;
                    // Пикселей экрана на тексель: пока их много, малый размер ничего не теряет.
                    const float px = 2.f * _sqrt(_sqr(r.x * sx * W * .5f) + _sqr(r.y * sy * H * .5f)) / (texW * (rb.x - lt.x));
                    const float py = 2.f * _sqrt(_sqr(t.x * sx * W * .5f) + _sqr(t.y * sy * H * .5f)) / (texH * (rb.y - lt.y));
                    if (px < 2.f || py < 2.f)
                        return;
                    sprite s;
                    s.effect = effect;
                    s.index = index;
                    s.z = v.z;
                    s.color = color;
                    screen_bounds b;
                    for (u32 i = 0; i < 4; ++i) // порядок FillSprite: -T-R, +T-R, -T+R, +T+R
                    {
                        const float kt = i & 1 ? 1.f : -1.f, kr = i & 2 ? 1.f : -1.f;
                        s.corner[i].set((v.x + t.x * kt + r.x * kr) * sx + P._31, (v.y + t.y * kt + r.y * kr) * sy + P._32);
                        s.tc[i].set(i & 2 ? rb.x : lt.x, i & 1 ? lt.y : rb.y);
                        b.x0 = std::min(b.x0, s.corner[i].x);
                        b.x1 = std::max(b.x1, s.corner[i].x);
                        b.y0 = std::min(b.y0, s.corner[i].y);
                        b.y1 = std::max(b.y1, s.corner[i].y);
                    }
                    const float area = b.area();
                    if (area < .02f)
                        return;
                    s.area = area;
                    s.texture = def->m_TextureName;
                    s_sprites.push_back(s);
                });
        }
    }

    const auto taken = [&]()
    {
        for (const sprite& s : s_sprites)
        {
            if (s.effect->m_BakedFrame != Device.dwFrame)
            {
                s.effect->m_BakedFrame = Device.dwFrame;
                s.effect->m_BakedMask = 0;
            }
            if (s.index < 64)
                s.effect->m_BakedMask |= u64(1) << s.index;
        }
    };
    // Собранное кладётся одним слоем на общий прямоугольник: берёмся, только если слоёв заметно больше.
    screen_bounds all;
    float layers = 0.f;
    const auto worthy = [&]()
    {
        all = {};
        layers = 0.f;
        for (const sprite& s : s_sprites)
        {
            layers += s.area;
            for (const Fvector2& c : s.corner)
            {
                all.x0 = std::min(all.x0, c.x);
                all.x1 = std::max(all.x1, c.x);
                all.y0 = std::min(all.y0, c.y);
                all.y1 = std::max(all.y1, c.y);
            }
        }
        return s_sprites.size() >= 2 && s_sprites.size() <= 48 && layers >= .5f && layers >= all.area() * 1.7f;
    };
    if (!worthy())
    {
        // Все вместе не окупаются (мелкие облачка по всему экрану) -- только самая тяжёлая текстура.
        for (const sprite& s : s_sprites)
        {
            auto found = std::find_if(s_defs.begin(), s_defs.end(), [&](const auto& d) { return d.first == s.texture; });
            if (found == s_defs.end())
                s_defs.emplace_back(s.texture, s.area);
            else
                found->second += s.area;
        }
        if (s_defs.size() < 2)
            return;
        const shared_str chosen =
            std::max_element(s_defs.begin(), s_defs.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
        s_sprites.erase(std::remove_if(s_sprites.begin(), s_sprites.end(), [&](const sprite& s) { return s.texture != chosen; }),
            s_sprites.end());
        if (!worthy())
            return;
    }

    std::sort(s_sprites.begin(), s_sprites.end(), [](const sprite& a, const sprite& b) { return a.z < b.z; });
    static xr_vector<bake_plane> s_planes;
    s_planes.clear();
    for (u32 i = 0; i < s_sprites.size(); ++i)
        s_planes.push_back({ s_sprites[i].z, i + 1, float(s_sprites[i].color >> 24) * s_sprites[i].area });
    // Плотный вихрь -- на одну плоскость больше: ошибка заметнее, а сберегается втрое больше.
    u32 limit = layers > 5.f ? tiles : std::min(tiles, usual);
#if RENDER == R_R1
    // Обычной пыли в статике хватает двух: отличие в среднем 0,13 из 255, у 99 % точек до 3 (check_bake_planes.py).
    if (ps_r__part_planes && layers <= 5.f)
        limit = std::min(limit, 2u);
#endif
    while (s_planes.size() > limit)
    {
        // Плоскостей больше, чем плиток: сливаем пару с наименьшей ценой ошибки -- близкие по глубине или прозрачные
        // (android/tools/particles/check_bake_planes.py).
        size_t best = 0;
        float price = flt_max;
        for (size_t i = 0; i + 1 < s_planes.size(); ++i)
        {
            const bake_plane &a = s_planes[i], &b = s_planes[i + 1];
            const float p = std::log(b.z / a.z) * a.weight * b.weight / std::max(a.weight + b.weight, EPS_S);
            if (p < price)
            {
                price = p;
                best = i;
            }
        }
        const bake_plane& nearer = s_planes[best];
        bake_plane& farther = s_planes[best + 1];
        const float weight = std::max(nearer.weight + farther.weight, EPS_S);
        farther.z = (nearer.z * nearer.weight + farther.z * farther.weight) / weight;
        farther.weight = weight;
        s_planes.erase(s_planes.begin() + best);
    }

    const auto shader_of = [&](const shared_str& texture, bool alpha = false) -> ref_shader&
    {
        auto& s_list = alpha ? s_alpha : s_add;
        for (auto& known : s_list)
            if (known.first == texture)
                return known.second;
        ref_shader created;
        created.create(alpha ? "particles_bake_a" : "particles_bake", texture.c_str());
        return s_list.emplace_back(texture, created).second;
    };
    for (const sprite& s : s_sprites)
        if (!shader_of(s.texture) || (folded && !shader_of(s.texture, true)))
            return;

    // Вершины: от дальних к ближним, плитка m -- последние m спрайтов. Координаты -- пиксели экрана, низ -- 0.
    const u32 total = u32(s_sprites.size());
    u32 offset = 0;
    auto* pv = (FVF::LIT*)RImplementation.Vertex.Lock(total * 4, geom.stride(), offset);
    for (u32 i = total; i-- > 0;)
    {
        const sprite& s = s_sprites[i];
        for (u32 k = 0; k < 4; ++k)
        {
            pv->set((s.corner[k].x * .5f + .5f) * W, (s.corner[k].y * .5f + .5f) * H, 0.f, s.color, s.tc[k].x, s.tc[k].y);
            ++pv;
        }
    }
    RImplementation.Vertex.Unlock(total * 4, geom.stride());

    Fmatrix ortho;
    ortho.identity();
    ortho._11 = 2.f / float(STEP * tileW);
    ortho._41 = 2.f * float(EDGE) / float(tileW) - 1.f;
    ortho._22 = 2.f / float(STEP * tileH);
    ortho._42 = 2.f * float(EDGE) / float(tileH) - 1.f;
    ortho._33 = 0.f;
    ortho._43 = .5f;
    RCache.set_RT(rt->pRT);
    for (u32 i = 1; i < 4; ++i)
        RCache.set_RT(0, i);
    RCache.set_ZB(0);
    RCache.ClearRT(rt, {});
    RCache.set_xform_world(Fidentity);
    RCache.set_xform_view(Fidentity);
    RCache.set_xform_project(ortho);
    RCache.set_Geometry(geom);
    RCache.set_Stencil(FALSE);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_ColorWriteEnable();
    // Подряд идущие спрайты одной текстуры -- одной отрисовкой; порядок по глубине сохраняется.
    const auto draw_tile = [&](u32 tile, u32 sprites, bool alpha)
    {
        RCache.SetViewport({ float(tile * tileW), 0.f, float(tileW), float(tileH), 0.f, 1.f });
        for (u32 i = sprites; i > 0;)
        {
            const shared_str& texture = s_sprites[i - 1].texture;
            u32 end = i - 1;
            while (end > 0 && s_sprites[end - 1].texture == texture)
                --end;
            RCache.set_Shader(shader_of(texture, alpha));
            RCache.Render(D3DPT_TRIANGLELIST, offset + (total - i) * 4, 0, (i - end) * 4, 0, (i - end) * 2);
            i = end;
        }
    };
    if (folded)
    {
        // Для combine_1 плитки уложены плотнее: непрозрачность каждой -- в своём канале первой, вторая -- цвет всех слоёв. Две
        // выборки вместо четырёх; с четырьмя шейдеру не хватало регистров (волн на ядро 4 вместо 6).
        for (const bake_plane& plane : s_planes)
        {
            RCache.set_ColorWriteEnable(1u << count);
            draw_tile(0, plane.count, true);
            planes[count++] = plane;
        }
        RCache.set_ColorWriteEnable();
        draw_tile(1, total, false);
    }
    else
        for (const bake_plane& plane : s_planes)
        {
            draw_tile(count, plane.count, false);
            planes[count++] = plane;
        }
    RCache.set_CullMode(CULL_CCW);
    RCache.set_xform_view(Device.mView);
    RCache.set_xform_project(Device.mProject);
    vk_backend_target_ready(rt->pRT);

    taken();
    rect.set(std::max(all.x0, -1.f), std::max(all.y0, -1.f), std::min(all.x1, 1.f), std::min(all.y1, 1.f));
}

void particle_bake::draw_planes()
{
    if (!count)
        return;
    const float W = viewW, H = viewH;
    const float atlasW = float(tileW * tiles), atlasH = float(tileH);
    const Fmatrix& P = Device.mProject;
    u32 offset = 0;
    auto* pv = (FVF::LIT*)RImplementation.Vertex.Lock(count * 4, geom.stride(), offset);
    for (u32 i = count; i-- > 0;) // от дальней плоскости к ближней
    {
        const float z = planes[i].z;
        for (u32 k = 0; k < 4; ++k)
        {
            const float x = k & 2 ? rect.z : rect.x, y = k & 1 ? rect.w : rect.y;
            Fvector p = Device.vCameraPosition;
            p.mad(Device.vCameraDirection, z)
                .mad(Device.vCameraRight, (x - P._31) * z / P._11)
                .mad(Device.vCameraTop, (y - P._32) * z / P._22);
            const float u = float(i * tileW + EDGE) + (x * .5f + .5f) * W / float(STEP);
            const float v = float(EDGE) + (y * .5f + .5f) * H / float(STEP);
            pv->set(p.x, p.y, p.z, 0xFFFFFFFF, u / atlasW, v / atlasH);
            ++pv;
        }
    }
    RImplementation.Vertex.Unlock(count * 4, geom.stride());
    RCache.set_xform_world(Fidentity);
    RCache.set_Shader(s_put);
    RCache.set_Geometry(geom);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(TRUE, D3DCMP_NOTEQUAL, 0x80, 0x80, 0x80, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
    for (u32 i = 0; i < count; ++i)
        RCache.Render(D3DPT_TRIANGLELIST, offset + i * 4, 0, 4, 0, 2);
    RCache.set_Stencil(FALSE);
    RCache.set_CullMode(CULL_CCW);
    count = 0;
}

// Динамика. У её мягких частиц перед сценой есть затухание, и каждый слой читал карту положений: до 6 чтений на пиксель. Здесь
// чтение одно: глубина сцены даёт долю каждой плитки, плитки складываются в шейдере (particle_bake_put.ps). Прямоугольник
// стоит на глубине ближайшего спрайта: где сцена ближе него, пиксель отбрасывает видеочип.
void particle_bake::draw_depth()
{
    if (!count)
        return;
    const bool sky = folded; // мир уже получил свои слои в combine_1: остаётся небо (трафарет 0), там видны все слои сразу
    folded = false;
    const float atlasW = float(tileW * tiles), atlasH = float(tileH);
    const Fmatrix& P = Device.mProject;
    const float z = planes[0].z;
    u32 offset = 0;
    auto* pv = (FVF::LIT*)RImplementation.Vertex.Lock(4, geom.stride(), offset);
    for (u32 k = 0; k < 4; ++k)
    {
        const float x = k & 2 ? rect.z : rect.x, y = k & 1 ? rect.w : rect.y;
        Fvector p = Device.vCameraPosition;
        p.mad(Device.vCameraDirection, z)
            .mad(Device.vCameraRight, (x - P._31) * z / P._11)
            .mad(Device.vCameraTop, (y - P._32) * z / P._22);
        pv->set(p.x, p.y, p.z, 0xFFFFFFFF,
            (float((sky ? tileW : 0) + EDGE) + (x * .5f + .5f) * viewW / float(STEP)) / atlasW,
            (float(EDGE) + (y * .5f + .5f) * viewH / float(STEP)) / atlasH);
        ++pv;
    }
    RImplementation.Vertex.Unlock(4, geom.stride());
    RCache.set_xform_world(Fidentity);
    RCache.set_Shader(sky ? s_put_sky : s_put);
    RCache.set_Geometry(geom);
    if (sky)
        RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x00, 0xff, 0);
    else
        set_depths();
    RCache.set_CullMode(CULL_NONE);
    RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
    RCache.set_CullMode(CULL_CCW);
    if (sky)
        RCache.set_Stencil(FALSE);
    count = 0;
}

void particle_bake::set_depths()
{
    const Fmatrix& P = Device.mProject;
    // Глубина плиток; у недостающих -- бесконечность, их доля в кадре нулевая.
    float depth[PLANES];
    for (u32 i = 0; i < PLANES; ++i)
        // Сравнивается, как в particle.ps, с z после матрицы проекции (она меньше глубины примерно на ближнюю плоскость).
        depth[i] = i < count ? planes[i].z * P._33 + P._43 : 1e6f;
    RCache.set_c("bake_z", depth[0], depth[1], depth[2], depth[3]);
    RCache.set_c("bake_step", 1.f / float(tiles), 0.f, 0.f, 0.f);
}

// Слои кладёт сам combine_1 (combine_1_sun_dust_nomsaa.ps): глубину он уже прочитал и пишет те же точки, поэтому второго прохода по
// экрану со своим чтением карты положений и смешиванием нет.
void particle_bake::fold() { fold_constants(); }

void particle_bake::fold_constants()
{
    const float atlasW = float(tileW * tiles), atlasH = float(tileH);
    set_depths();
    RCache.set_c("bake_map", viewW / float(STEP) / atlasW, viewH / float(STEP) / atlasH, float(EDGE) / atlasW, float(EDGE) / atlasH);
}
} // namespace xray::render::RENDER_NAMESPACE::PS
#endif
