#ifndef	COMMON_H
#define COMMON_H

// Параллакс, вода на поверхностях и отражения -- только в полном улучшенном R1.
#if defined(R1P_PARALLAX) && !defined(R1P_FULL)
#undef R1P_PARALLAX
#define R1P_FLAT
#endif

// common.h r1, перенесённый на GLSL ES для мобильного «Статического освещения».
// HLSL прощал неявное усечение векторов и расширение скаляров -- здесь всё
// явно (.xyz, vec2(x)), в остальном формулы те же.

#include "shared\common.h"

// ---- из shared/common.h r1 (в общем shared/common.h их нет: у GL-шейдеров свои)
	uniform highp float3 	L_sun_dir_e;
	uniform highp float3 	eye_direction;
	uniform highp float3 	eye_normal;

half3 	unpack_normal	(half3 v)	{ return 2.0*v-1.0;			}
half3 	unpack_bx2	(half3 v)	{ return 2.0*v-1.0; 		}
half3 	unpack_bx4	(half3 v)	{ return 4.0*v-2.0; 		}

float2 	unpack_tc_base	(float2 tc, float du, float dv)		{
		return (tc.xy + float2	(du,dv))*(32.0/32768.0);
}

float2 	unpack_tc_lmap	(float2 tc)	{ return tc*(1.0/32768.0);	} // [-1  .. +1 ]


uniform XR_MP half4		L_dynamic_props;	// per object, xyz=sun,w=hemi
uniform XR_MP half4		L_dynamic_color;	// dynamic light color (rgb1)	- spot/point
uniform highp half4		L_dynamic_pos;		// dynamic light pos+1/(2*range)(w) - spot/point
uniform highp float4x4 	L_dynamic_xform;

uniform highp float4x4	m_plmap_xform;
uniform highp float4 	m_plmap_clamp	[2];	// 0.w = factor

// Альфа-тест и туман фиксированного конвейера DX9 (Blender_Recorder_R2.cpp):
// x -- порог альфы (отрицательный -- без теста), y -- туман включён.
uniform highp float4	r1_ffp;

#ifdef R1_PS
// Что о проходе известно уже при сборке конвейера -- ветвления на пиксель не остаётся.
// Младшие два бита -- туман (1 -- есть, 2 -- нет, 0 -- неизвестно), 4 -- съёмка мира в зеркало луж и воды,
// 8 -- отражения даёт только зеркало: карта мира и шаги по экрану в конвейер не попадают.
#ifdef VULKAN
layout(constant_id = 204) const uint r1_known = 0u;
#else
const uint r1_known = 0u;
#endif
// В ряби воды не видно ни рельефа, ни блика, ни мягкого края тени: зеркалу хватает цвета, света и одной выборки тени.
#define r1p_lite ((r1_known & 4u) != 0u)
#define r1p_mirror_only ((r1_known & 8u) != 0u)
// 16 -- сухо, 32 -- карты теней солнца нет, 64 и 128 -- параллакс: простой, с перекрытием, оба бита -- выключен. Это подсказки:
// без них те же ответы дают r1p_wet, r1p_shadow и r1p_parallax, но лишний код занимает регистры, и видеочип считает
// меньше точек разом. Конвейер с подсказками собирается в фоне (vkBackend.cpp, hint_request).
#define r1p_known_dry ((r1_known & 16u) != 0u)
#define r1p_known_no_ssr ((r1_known & 1024u) != 0u)
#define r1p_known_no_world ((r1_known & 2048u) != 0u)
#define r1p_known_no_sun ((r1_known & 32u) != 0u)
#define r1p_known_parallax ((r1_known >> 6) & 3u)
#endif

half  	calc_fogging 	(half4 w_pos)	{ return dot(w_pos,fog_plane); 	}
half2 	calc_detail 	(half3 w_pos)	{
	float  	dtl	= distance(w_pos,eye_position)*dt_params.w;
		dtl	= min(dtl*dtl, 1.0);
	half  	dt_mul	= 1.0 - dtl;	// dt*  [1 ..  0 ]
	half  	dt_add	= 0.5 * dtl;	// dt+	[0 .. 0.5]
	return	half2	(dt_mul,dt_add);
}
half2 	calc_detail 	(half4 w_pos)	{ return calc_detail(w_pos.xyz); }
float3 	calc_reflection	(float3 pos_w, float3 norm_w)
{
    return reflect(normalize(pos_w-eye_position), norm_w);
}
#ifdef R1P
// Запасная касательная для геометрии без атрибутов T/B (деревья) и для
// вырожденных/отсутствующих касательных: строится только из нормали, поэтому
// не зависит от ракурса/экрана и не может внезапно перевернуться при повороте.
half3	r1p_fallback_tan	(half3 N)	{
	half3	n	= normalize(N);
	half3	axis	= abs(n.y) < 0.9 ? half3(0.0, 1.0, 0.0) : half3(1.0, 0.0, 0.0);
	return	normalize(cross(axis, n));
}

// Упаковка мировой касательной для межстадийной передачи: xyz = T, w = знак
// ориентации TBN (+1: T×B = N, -1: T×B = -N). В пиксельном шейдере по T и N
// восстанавливается B, поэтому производные dFdx/dFdy не нужны.
half4	r1p_make_tan	(half3 T, half3 B, half3 N)	{
	half3	n	= normalize(N);
	half	tlen	= length(T);
	half3	t	= tlen > 1e-6 ? T / tlen : r1p_fallback_tan(n);
	half	hand	= 1.0;
	if (length(B) > 1e-6 && dot(cross(t, B), n) < 0.0)
		hand	= -1.0;
	return	half4(t, hand);
}

half4	r1p_make_tan_auto	(half3 N)	{
	return	half4(r1p_fallback_tan(N), 1.0);
}

// Спекуляр (Blinn-Phong): нормаль, направление на камеру, направление на свет.
// Учитывает N·L (нет блика на неосвещённой стороне) и защищён от вырожденного half-вектора.
float	calc_specular	(half3 norm_w, half3 view_dir, half3 light_dir, half power, half intensity)	{
	half	n_dot_l	= saturate(dot(norm_w, light_dir));
	half3	h	= light_dir + view_dir;
	half	h_len_sq = dot(h, h);
	if (n_dot_l <= 0.0 || h_len_sq < 1e-8)
		return 0.0;
	h *= inversesqrt(h_len_sq);
	half	spec = pow(saturate(dot(norm_w, h)), power);
	return	intensity * n_dot_l * spec;
}

// Солнце ходит по небу (CRender::update_r1p_sun_path)
uniform highp float4	r1p_sun_path;	// x: 0 -- солнце там же, где при расчёте карт света, 1 -- ушло
// Видимость солнца из карт света годится, пока оно стоит на прежнем месте. Ушло -- вместо неё открытость неба: стена,
// на которую солнце раньше не светило, утром освещена и вдали, за краем карты теней.
half	r1p_sun_baked	(half mask, half sky)	{ return mix(mask, smoothstep(0.12, 0.45, sky), half(r1p_sun_path.x)); }

// Блеск материала из карты bump (канал R): ставит unpack_bump_normal.
half	r1p_gloss	= half(0.25);

#ifdef R1_PS
// Мировая пер-пиксельная нормаль из TBN, переданного из вершинного шейдера.
// tan_w.xyz -- мировая касательная, tan_w.w -- знак ориентации TBN.
// Раньше базис строился через dFdx/dFdy мировых позиций и UV, но у этой схемы
// ориентация T/B зависит от экранных производных (и от стороны обзора), из-за
// чего нормаль могла вывернуться на некоторых ракурсах. Теперь касательная
// берётся из атрибутов вершины, а B восстанавливается как cross(N,T)*hand.
half3	r1p_world_normal	(half3 geom_n, half4 tan_w, half3 bump_n)	{
	half3	N	= normalize(geom_n);
	half3	Traw	= tan_w.xyz - N * dot(N, tan_w.xyz);
	half	tlen_sq	= dot(Traw, Traw);
	half3	T	= tlen_sq > 1e-8 ? Traw * inversesqrt(tlen_sq) : r1p_fallback_tan(N);
	half	hand	= tan_w.w < 0.0 ? -1.0 : 1.0;
	half3	B	= cross(N, T) * hand;
	half3	Nw	= T * bump_n.x + B * bump_n.y + N * bump_n.z;
	return	normalize(Nw);
}

// Рельеф рассеянного/статического света: наклон пер-пиксельной нормали
// относительно геометрической модулирует полусферический свет (небо/земля).
// Для плоской поверхности (N == Ng) возвращает 1.0.
half	r1p_bump_relief	(half3 N, half3 Ng)	{
	half	ng_up	= clamp(Ng.y, -1.0, 1.0);
	half	n_up	= clamp(N.y, -1.0, 1.0);
	half	ratio	= (0.5 + 0.5 * n_up) / max(0.5 + 0.5 * ng_up, 0.35);
	return	clamp(1.0 + (ratio - 1.0) * 0.75, 0.45, 1.6);
}

// Цвет динамического источника (point/spot) по пер-пиксельной нормали:
// повторяет calc_point/calc_spot и поправку DL_DETAILS из вершинного шейдера,
// но N·L считается по нормали из bump-карты.
half3	r1p_dynamic_color	(half3 N, half3 light_dir, half3 pos_w)	{
	half	ndl	= max(dot(N, light_dir), 0.0);
	half3	c	= L_dynamic_color.rgb * ndl * saturate(calc_fogging(float4(pos_w, 1.0)));
#ifdef DL_DETAILS
	half2	dt	= calc_detail(pos_w);
	c		= c * dt.x + dt.y;
#endif
	return	min(max(c, 0.0), 2.0);	// яркие лампы -- без среза на единице
}

// Затухание точечного источника -- формула R2 (plight_local в lmodel.h).
half	r1p_point_att	(float3 pos_w)	{
	float3	d	= (pos_w - L_dynamic_pos.xyz) * (L_dynamic_pos.w * 2.0);	// w = 1 / (2 * радиус)
	return	saturate(1.0 - dot(d, d));
}

// Мягкий срез яркости: у самой лампы свет не выбеливает поверхность, вдали -- почти как есть.
half3	r1p_light_tone	(half3 c)	{
	return	c * 1.25 / (1.0 + 0.45 * c);
}

// ---- Карта теней солнца (CRender::render_r1p_sun_shadow).
uniform sampler2DShadow	s_smap;
uniform highp float4x4	m_shadow;	// мир -> координаты карты (xyz -- 0..1)
uniform highp float4	r1p_shadow;	// x=карта есть (0/1), y=1/размер, z=смещение по нормали (м), w=смещение глубины

uniform highp float4	r1p_shadow_near;	// ближняя карта: xy*x + yz дальней, w -- сдвиг глубины; x=0 -- её нет

// Четыре выборки одной карты атласа; tile: 0 -- дальняя (левая половина), 1 -- ближняя. Ядро то же, что у ламп.
half	r1p_sun_pcf	(float2 uv, float z, float tile)	{
	float2	c	= float2((uv.x + tile) * 0.5, uv.y);
	float2	d	= float2(r1p_shadow.y * 0.375, r1p_shadow.y * 0.75);
	half	s	= textureLod(s_smap, float3(c + float2(-d.x, -d.y), z), 0.0);
	s		+= textureLod(s_smap, float3(c + float2( d.x, -d.y), z), 0.0);
	s		+= textureLod(s_smap, float3(c + float2(-d.x,  d.y), z), 0.0);
	s		+= textureLod(s_smap, float3(c + float2( d.x,  d.y), z), 0.0);
	return	s * 0.25;
}

// Доля солнца в точке; known -- запасное значение за краем карты, без солнца и пока карты нет.
// Гасить ею можно только солнечную часть (рассеянную и блик): небо, карта света и ambient остаются.
half	r1p_sun_mask	(half3 pos_w, half3 geom_n, half known)	{
	if (r1p_known_no_sun || r1p_shadow.x < 0.5)
		return known;
	// Сдвиг вдоль нормали тем больше, чем положе свет к поверхности: убирает «рябь» самозатенения.
	half3	Ng	= normalize(geom_n);
	half	ndl	= dot(Ng, -L_sun_dir_w);
	if (ndl < -0.15)	// отвёрнута от солнца: света нет и с рельефом, карту читать незачем
		return	0.0;
	ndl	= saturate(ndl);
	float	slope	= r1p_shadow.z * (1.25 - ndl);
	half	near	= 0.0;	// доля ближней карты
	half	s_near	= 1.0;
	if (r1p_shadow_near.x > 0.0) {
		float3	n	= mul(m_shadow, float4(pos_w + Ng * (slope / r1p_shadow_near.x), 1.0)).xyz;
		n.xy		= n.xy * r1p_shadow_near.x + r1p_shadow_near.yz;
		n.z		+= r1p_shadow_near.w;	// ближняя могла быть построена раньше дальней
		float2	en	= abs(n.xy * 2.0 - 1.0);
		near		= 1.0 - smoothstep(0.8, 0.98, max(en.x, en.y));
		if (near > 0.0)
			s_near	= r1p_sun_pcf(n.xy, n.z - r1p_shadow.w * 0.5, 1.0);
		if (near >= 1.0)
			return	s_near;
	}
	float3	tc	= mul(m_shadow, float4(pos_w + Ng * slope, 1.0)).xyz;	// проекция ортогональная, w = 1
	float2	e	= abs(tc.xy * 2.0 - 1.0);
	float	edge	= max(e.x, e.y);
	if (edge >= 0.98 || tc.z <= 0.0 || tc.z >= 1.0)
		return known;
	half	s	= mix(r1p_sun_pcf(tc.xy, tc.z - r1p_shadow.w, 0.0), known, smoothstep(0.85, 0.98, edge));
	return	mix(s, s_near, near);
}
half	r1p_sun_shadow	(half3 pos_w, half3 geom_n)	{
	return	r1p_sun_mask(pos_w, geom_n, 1.0);
}
// То же для зеркала: одна выборка дальней карты.
half	r1p_sun_lite	(half3 pos_w, half3 geom_n, half known)	{
	if (r1p_known_no_sun || r1p_shadow.x < 0.5)
		return known;
	half3	Ng	= normalize(geom_n);
	half	ndl	= dot(Ng, -L_sun_dir_w);
	if (ndl < -0.15)
		return	0.0;
	float3	tc	= mul(m_shadow, float4(pos_w + Ng * (r1p_shadow.z * (1.25 - saturate(ndl))), 1.0)).xyz;
	float2	e	= abs(tc.xy * 2.0 - 1.0);
	if (max(e.x, e.y) >= 0.98 || tc.z <= 0.0 || tc.z >= 1.0)
		return known;
	return	textureLod(s_smap, float3(tc.x * 0.5, tc.y, tc.z - r1p_shadow.w), 0.0);
}

// ---- Мокрые поверхности (CRender::update_r1p_wetness).
uniform highp float4	r1p_wet;	// x=влажность под открытым небом (0..1), y=сила дождя, z=время (с), w=поворот неба
uniform half4	r1p_obj_light;	// рассеянный свет ламп вокруг модели
uniform half4	r1p_obj_dir;	// откуда он идёт
// Сторона, отвёрнутая от ламп, почти не светлеет: лампа за дверью её обратную сторону не подсвечивает.
half3	r1p_lamp_fill	(half3 n)	{ return r1p_obj_light.rgb * saturate(0.45 + 0.75 * dot(n, r1p_obj_dir.xyz)); }
uniform highp float4	r1p_wet_sky;	// xyz=цвет неба, w=доля второй текстуры
uniform highp float4	r1p_sky_rot;	// поворот двух картин неба: синус и косинус каждой
// Направление в мире -> точка картины неба; rot -- её поворот. Куб натянут на верхнюю полусферу (hbox_verts в
// dxEnvironmentRender.cpp): боковые грани занимают высоту от горизонта до 45 градусов.
highp float3	r1p_sky_dir	(highp float3 d, highp float2 rot)	{
	highp float3	l	= float3(d.x * rot.y - d.z * rot.x, d.y, d.x * rot.x + d.z * rot.y);
	highp float	m	= max(abs(l.x), abs(l.z));
	if (l.y < m)
		l.y	= max(2.0 * l.y - m, -m);
	return	l;
}
uniform samplerCube	s_wsky0;
uniform samplerCube	s_wsky1;
// Отражения (R1P_Reflection.cpp)
uniform highp float4	r1p_refl;	// x=дальность луж (м), y=карта мира (0 -- нет, 1 и 2 -- половина атласа), z=шагов по экрану (0 -- нет), w=дальность карты (м)
uniform highp float4	r1p_refl_pos;	// откуда снята карта мира; w=сила отражений
uniform highp float4	r1p_refl_prev;	// откуда снята прошлая карта мира; w=доля точек, ещё читающих её
uniform highp float4	r1p_refl_dyn[8];	// подвижные предметы в кадре: центр и радиус шара; радиус 0 -- конец списка
uniform highp float4x4	m_r1p_mirror;	// мир -> координаты в кадре зеркала (xy*w, w -- глубина)
uniform highp float4x4	m_r1p_ssr;	// мир -> координаты прошлого кадра (xy*w, w -- глубина)
uniform sampler2D	s_wrefl;	// две карты по шесть граней 3x2; альфа: расстояние в долях дальности, 2 -- небо
// Прошлый кадр: нижняя половина -- цвет вполовину, верхняя -- затенение углов (красный); альфа в обеих -- глубина (м).
// Половины вместе, потому что у ландшафта заняты все 16 текстур.
uniform highp sampler2D	s_wssr;
uniform highp float4	r1p_ao;		// затенение: x=щели текстур, y=углы и стыки (0 -- нет), zw=тексель s_wssr
highp float4	r1p_prev_frame	(highp float2 uv)	{
	return	textureLod(s_wssr, float2(uv.x, min(uv.y * 0.5, 0.5 - 0.5 * r1p_ao.w)), 0.0);
}

// Затенение углов и стыков (r1p_ao.ps) для точки мира. Четыре соседа взвешены по глубине: чужая поверхность не
// подмешивается, а открывшееся за предметом место кадр остаётся светлым.
half	r1p_corner_ao	(highp float3 pos_w)	{
#ifdef R1P_FULL
	if (r1p_ao.y <= 0.0)
		return	1.0;
	highp float4	h	= mul(m_r1p_ssr, float4(pos_w, 1.0));
	if (h.w < 1.0)		// руки и оружие: проекция у них своя
		return	1.0;
	highp float2	uv	= h.xy / h.w;
	if (any(lessThan(uv, float2(0.0))) || any(greaterThan(uv, float2(1.0))))
		return	1.0;
	uv		= clamp(float2(uv.x, 0.5 + 0.5 * uv.y), float2(0.0, 0.5) + r1p_ao.zw, float2(1.0) - r1p_ao.zw);
	highp float2	f	= frac(uv / r1p_ao.zw - 0.5);
	highp float4	k	= float4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y)) + 0.01;
	k		*= max(1.0 - abs(textureGather(s_wssr, uv, 3) - h.w) / (0.04 + 0.01 * h.w + 0.0015 * h.w * h.w), 0.0);
	highp float	s	= dot(k, float4(1.0));
	if (s < 0.001)
		return	1.0;
	return	mix(1.0, dot(k, textureGather(s_wssr, uv, 0)) / s, r1p_ao.y * saturate(s * 8.0) * saturate(h.w * 2.0 - 2.0));
#else
	return	1.0;
#endif
}

float	r1p_hash	(float2 p)	{
	float3	h	= frac(p.xyx * 0.1031);
	h		+= dot(h, h.yzx + 33.33);
	return	frac((h.x + h.y) * h.z);
}
float	r1p_noise	(float2 p)	{
	float2	i	= floor(p);
	float2	f	= p - i;
	f		= f * f * (3.0 - 2.0 * f);
	return	mix(	mix(r1p_hash(i), r1p_hash(i + float2(1.0, 0.0)), f.x),
			mix(r1p_hash(i + float2(0.0, 1.0)), r1p_hash(i + float2(1.0, 1.0)), f.x), f.y);
}

// Сила блика: у материалов -- по карте блеска, мокрая плёнка блестит и на матовом. Грунт -- прежние числа.
half	r1p_spec_power	(half wet)	{ return mix(32.0, 96.0, wet); }
half	r1p_spec_int	(half wet)	{
#ifdef R1P_TERRAIN
	return	mix(0.6, 1.4, wet);
#else
	return	mix(0.35 + r1p_gloss, 1.8 + 2.0 * r1p_gloss, wet);
#endif
}

// Готовые величины кадра (CRender::update_r1p_wetness): x=плёнка воды 0..1, y=порог шума для луж (выше -- лужи меньше),
// z=сила потёков (0 -- дождя нет), w=рябь на лужах
uniform highp float4	r1p_wet_now;

#ifdef R1P_FULL
// Потёки на стенах и склонах, как в родном rain_patch_normal: плёнка воды -- бегущая вниз карта нормалей. Добавка к нормали.
half3	r1p_drip	= half3(0.0);
#ifndef R1P_TERRAIN
uniform sampler2D	s_waterfall;	// water\water_flowing_nmap
void	r1p_drips	(half3 n, highp float3 pos_w, half amount)	{
	float	dist	= distance(pos_w, eye_position);
	highp float	run	= frac(r1p_wet.z * 0.05 * ceil(10.0 * (1.0 - max(n.y, 0.0))));	// чем круче, тем быстрее
	float	lod	= log2(max(dist * 0.3, 1.0));	// 256 текселей на метр
	half2	a	= abs(n.xz);
	half2	d	= (textureLod(s_waterfall, float2(pos_w.z * 0.5, pos_w.y * 0.5 + run), lod).rg - 0.5) * a.x;
	half2	e	= (textureLod(s_waterfall, float2(pos_w.x * 0.5, pos_w.y * 0.5 + run), lod).rg - 0.5) * a.y;
	r1p_drip	= half3(e.y, d.x + e.x, d.y) * (0.8 * amount);
}
#endif

// Уровень воды вокруг камеры, сетка 8x8 (CRender::update_r1p_water_window): под водой ни луж, ни потёков.
uniform highp float4	r1p_water_grid;		// xy=угол, z=1/клетка, w=0 -- воды рядом нет
uniform highp float4	r1p_water_level[16];
half	r1p_above_water	(float3 pos_w)	{
	if (r1p_water_grid.w < 0.5)
		return	1.0;
	float2	c	= floor((pos_w.xz - r1p_water_grid.xy) * r1p_water_grid.z);
	if (any(lessThan(c, float2(0.0))) || any(greaterThan(c, float2(7.0))))
		return	1.0;
	// Номер строки -- сравнениями: выборка из массива по вычисляемому номеру подвешивала видеочип (Turnip, Adreno 650).
	bool	x4	= c.x > 3.5;
	bool	y1	= frac(c.y * 0.5) > 0.25;
	bool	y2	= frac(c.y * 0.25) > 0.45;
	highp float4	a0	= x4 ? r1p_water_level[1] : r1p_water_level[0];
	highp float4	a1	= x4 ? r1p_water_level[3] : r1p_water_level[2];
	highp float4	a2	= x4 ? r1p_water_level[5] : r1p_water_level[4];
	highp float4	a3	= x4 ? r1p_water_level[7] : r1p_water_level[6];
	if (c.y > 3.5) {
		a0	= x4 ? r1p_water_level[9] : r1p_water_level[8];
		a1	= x4 ? r1p_water_level[11] : r1p_water_level[10];
		a2	= x4 ? r1p_water_level[13] : r1p_water_level[12];
		a3	= x4 ? r1p_water_level[15] : r1p_water_level[14];
	}
	highp float4	row	= y2 ? (y1 ? a3 : a2) : (y1 ? a1 : a0);
	float	x	= x4 ? c.x - 4.0 : c.x;
	float	level	= x < 1.5 ? (x < 0.5 ? row.x : row.y) : (x < 2.5 ? row.z : row.w);
	return	smoothstep(0.0, 0.12, pos_w.y - level);
}

// x -- влажность точки, y -- доля лужи. sky -- запечённая видимость неба: под крышей и в помещении сухо.
half2	r1p_wetness_at	(half sky, half3 geom_n, float3 pos_w)	{
	if (r1p_known_dry || r1p_wet.x < 0.004)
		return half2(0.0);
	half	up	= normalize(geom_n).y;
	half	open_s	= smoothstep(0.05, 0.13, sky);	// отвесная стена видит не больше половины неба
	if (open_s <= 0.0)
		return half2(0.0);
	half	lie	= saturate(up * 1.2);
	half	open	= smoothstep(mix(0.05, 0.25, lie), mix(0.15, 0.5, lie), sky);
	half	w	= r1p_wet_now.x * open * (0.65 + 0.35 * saturate(up * 1.5)) * smoothstep(-0.6, -0.1, up);
	half	above	= r1p_above_water(pos_w);
#ifndef R1P_TERRAIN
	half	slope	= (1.0 - smoothstep(0.82, 0.92, up)) * smoothstep(-0.5, -0.2, up)
			* (1.0 - smoothstep(12.0, 22.0, distance(pos_w, eye_position))) * r1p_wet_now.z * above;
	if (slope > 0.0)
		r1p_drips(normalize(geom_n), pos_w, slope * open_s);
#endif
	half	flat_n	= smoothstep(0.955, 0.985, up) * above;	// лужи -- только на ровном
	half	p	= 0.0;
	float	far_p	= 1.0 - smoothstep(0.7, 1.0, distance(pos_w, eye_position) / r1p_refl.x);	// вдали луж нет
	if (flat_n * far_p > 0.0) {
		float	n	= r1p_noise(pos_w.xz * 0.35) * 0.7 + r1p_noise(pos_w.xz * 1.3 + 17.0) * 0.3;
		p	= smoothstep(r1p_wet_now.y, r1p_wet_now.y + 0.06, n) * flat_n * far_p * open * smoothstep(0.35, 0.42, r1p_wet.x);
	}
	return	half2(w, p);
}

// Динамические предметы: доля открытого неба -- у всего предмета одна.
half2	r1p_model_wet	(half3 geom_n)	{
	if (r1p_known_dry)
		return half2(0.0);
	half	up	= normalize(geom_n).y;
	return	half2(r1p_wet_now.x * smoothstep(0.12, 0.28, L_dynamic_props.w) * (0.45 + 0.35 * saturate(up)) * smoothstep(-0.6, -0.1, up), 0.0);
}

// Круги от капель дождя: добавка к нормали воды.
half2	r1p_rain_rings	(float3 pos_w, half amount)	{
	half	rings	= saturate(1.2 - distance(pos_w, eye_position) * 0.08) * amount;	// вдали круги мельче пикселя
	if (rings < 0.05 || r1p_wet.y < 0.01)
		return	half2(0.0);
	float2	c	= pos_w.xz * 3.0;
	float2	cell	= floor(c);
	float	t	= r1p_wet.z * 1.1 + r1p_hash(cell) * 7.0;
	float2	drop	= float2(r1p_hash(cell + floor(t) * 3.7), r1p_hash(cell - floor(t) * 5.3)) * 0.5 + 0.25;
	float2	d	= c - cell - drop;
	float	r	= length(d);
	float	ring	= r - frac(t) * 0.3;
	return	d / max(r, 0.001) * (sin(clamp(ring * 40.0, -3.14159, 3.14159)) * (1.0 - frac(t)) * 0.22 * rings);
}

// Плёнка воды сглаживает рельеф, лужа закрывает его целиком; в дождь по ней идут круги от капель.
half3	r1p_wet_normal	(half3 N, half3 geom_n, half2 wet, float3 pos_w)	{
	if (wet.x <= 0.0)
		return N;
	half3	Ng	= normalize(geom_n);
	// Вода в луже горизонтальна и на склоне: с нормалью асфальта отражение предмета отрывалось от его основания.
	half3	n	= mix(mix(N, Ng, wet.x * 0.2), half3(0.0, 1.0, 0.0), wet.y * 0.98);
	n.xz	+= r1p_rain_rings(pos_w, wet.y);
	if (r1p_wet_now.w * wet.y > 0.0) {	// рябь от ветра: две волны шума навстречу
		float2	p	= pos_w.xz * 6.0;
		float	t	= r1p_wet.z * 0.8;
		half2	g	= half2(r1p_noise(p + t), r1p_noise(p + 31.0 - t)) + half2(r1p_noise(p * 2.3 - t * 1.7), r1p_noise(p * 2.3 + 57.0 + t * 1.7)) * 0.5;
		n.xz	+= (g - 0.75) * (r1p_wet_now.w * wet.y);
	}
	n	+= r1p_drip;
	return	normalize(n);
}

// Мокрое темнее: вода заполняет поры и рассеивает меньше света.
half	r1p_wet_dark	(half2 wet)	{ return 1.0 - 0.28 * wet.x - 0.42 * wet.y; }

#else
half2	r1p_wetness_at	(half sky, half3 geom_n, float3 pos_w)	{ return half2(0.0); }
half2	r1p_model_wet	(half3 geom_n)	{ return half2(0.0); }
half2	r1p_rain_rings	(float3 pos_w, half amount)	{ return half2(0.0); }
half3	r1p_wet_normal	(half3 N, half3 geom_n, half2 wet, float3 pos_w)	{ return N; }
half	r1p_wet_dark	(half2 wet)	{ return 1.0; }
#endif

// Цвет неба по направлению.
half3	r1p_sky	(half3 d)	{
	d.y	= abs(d.y);
	// Уровень -- явно: лужа рисуется внутри ветвления, производных там нет.
	return	mix(textureLod(s_wsky0, r1p_sky_dir(d, r1p_sky_rot.xy), 1.0).rgb,
		textureLod(s_wsky1, r1p_sky_dir(d, r1p_sky_rot.zw), 1.0).rgb, r1p_wet_sky.w) * r1p_wet_sky.rgb;
}

#ifdef R1P_FULL
// Карта мира: направление -> точка атласа; альфа -- расстояние в долях дальности, 2 -- небо.
highp float2	r1p_world_uv	(highp float3 v, highp float half_y)	{
	// Без ветвлений: так дешевле, чем выбор грани через if.
	highp float3	a	= abs(v);
	highp float3	n	= mix(float3(-1.0), float3(1.0), greaterThan(v, float3(0.0)));
	highp float	m	= max(a.x, max(a.y, a.z));
	highp float	fx	= step(m, a.x);
	highp float	fy	= (1.0 - fx) * step(m, a.y);
	highp float	fz	= 1.0 - fx - fy;
	highp float2	st	= float2(-n.x * v.z, v.y) * fx + float2(v.x, -n.y * v.z) * fy + float2(n.z * v.x, v.y) * fz;
	float2	face	= float2(0.5 - 0.5 * n.x, 0.0) * fx + float2(1.0 + n.y, 0.5 - 0.5 * n.y) * fy + float2(1.5 - 0.5 * n.z, 1.0) * fz;
	st	= clamp(0.5 + 0.5 * st / max(m, 0.001), 0.003, 0.997);
	return	(face + st + float2(0.0, half_y)) / float2(3.0, 4.0);
}

// Расстояние -- из одного текселя: сглаженное на краях предметов давало бы преграды в пустоте.
highp float	r1p_world_dist	(highp float3 v, highp float half_y)	{
	const highp float2	size	= float2(1536.0, 2048.0);	// атлас: R1P_REFL_FACE * 3 на 4
	return	textureLod(s_wrefl, (floor(r1p_world_uv(v, half_y) * size) + 0.5) / size, 0.0).a;
}

// На сколько точка луча v ушла за поверхность карты; меньше нуля -- не ушла. Дно и земля ниже самой лужи не в счёт: на
// мелководье луч задевал их и рябил.
highp float	r1p_world_gap	(highp float3 o, highp float3 v, highp float half_y)	{
	highp float	a	= r1p_world_dist(v, half_y);
	highp float	d	= a * r1p_refl.w;
	highp float	len	= length(v);
	highp float	solid	= step(a, 1.01) * step((o.y + 0.05) * len, v.y * d);
	return	mix(-1.0, len - d * 1.005 - 0.03, solid);
}

// Зеркало: мир, снятый камерой под водой. Для точки на его плоскости весь луч R -- один тексель; лужа выше или ниже, рябь и
// капли уводят луч, и место уточняется по глубине. Луч к камере зеркало не видит -- там небо.
highp float	r1p_mirror_step	(highp float4 h0, highp float4 hr, highp float t)	{
	highp float4	h	= h0 + hr * t;
	highp float2	size	= r1p_refl_prev.zw;	// цель целиком, в точках
	highp float2	uv	= clamp(h.xy / max(h.w, 0.05), 0.002, 0.998) * r1p_refl_prev.xy;
	highp float	d	= textureLod(s_wrefl, (floor(uv * size) + 0.5) / size, 0.0).a * r1p_refl.w;
	return	clamp((d - h0.w) / max(hr.w, 0.02), 0.05, 400.0);
}
half4	r1p_mirror_refl	(highp float3 pos_w, highp float3 R)	{
	highp float4	h0	= mul(m_r1p_mirror, float4(pos_w, 1.0));
	highp float4	hr	= mul(m_r1p_mirror, float4(R, 0.0));
	highp float	t	= r1p_mirror_step(h0, hr, 15.0);
	t	= r1p_mirror_step(h0, hr, t);
	highp float4	h	= h0 + hr * t;
	highp float2	uv	= h.xy / max(h.w, 0.05);
	highp float4	s	= textureLod(s_wrefl, clamp(uv, 0.002, 0.998) * r1p_refl_prev.xy, 0.0);
	// За краем кадра зеркала мира нет: там небо, а не растянутый последний ряд пикселей.
	highp float2	e	= smoothstep(float2(-0.03), float2(0.03), min(uv, 1.0 - uv));
	return	half4(s.rgb, saturate(6.0 - 6.0 * s.a) * smoothstep(0.0, 0.1, hr.w) * e.x * e.y);
}

// Что из карты мира видно из точки pos_w по лучу R; a -- доля (0 -- там небо). Карта снята из одной точки, а отражает вода из
// другой, поэтому луч идёт шагами, пока не окажется за поверхностью из карты, и место уточняется делением пополам. Прошёл
// позади предмета -- разрыв больше шага, такая точка не в счёт. Шаги развёрнуты вручную, без
// цикла и выходов из него.
#define R1P_RAY_STEP	\
	gap	= r1p_world_gap(o, o + R * t, half_y);	\
	hit	= (1.0 - found) * step(0.0, gap) * step(gap, (t - prev) * 1.2 + 0.1);	\
	lo	= mix(lo, prev, hit);	hi	= mix(hi, t, hit);	found	+= hit;	\
	prev	= t;	t	*= 2.2;
#define R1P_RAY_HALF	\
	mid	= 0.5 * (lo + hi);	hit	= step(0.0, r1p_world_gap(o, o + R * mid, half_y));	\
	lo	= mix(mid, lo, hit);	hi	= mix(hi, mid, hit);
half4	r1p_world_refl	(float3 pos_w, float3 R)	{
	// Новая карта сменяет прошлую россыпью точек: читать обе в каждой точке вдвое дороже.
	highp float	old	= step(frac(52.9829189 * frac(dot(gl_FragCoord.xy, float2(0.06711056, 0.00583715)))) + 0.001, r1p_refl_prev.w);
	highp float	half_y	= 2.0 * abs(max(r1p_refl.y - 1.0, 0.0) - old);
	highp float3	o	= pos_w - mix(r1p_refl_pos.xyz, r1p_refl_prev.xyz, old);
	highp float	prev	= 0.0;
	highp float	t	= 0.5;
	highp float	lo	= 0.0;
	highp float	hi	= 0.0;
	highp float	found	= 0.0;
	highp float	gap, hit, mid;
	R1P_RAY_STEP R1P_RAY_STEP R1P_RAY_STEP R1P_RAY_STEP R1P_RAY_STEP R1P_RAY_STEP R1P_RAY_STEP
	R1P_RAY_HALF R1P_RAY_HALF R1P_RAY_HALF R1P_RAY_HALF
	gap	= r1p_world_gap(o, o + R * hi, half_y);
	found	*= step(gap, 0.4 + 0.1 * hi);
	highp float4	s	= textureLod(s_wrefl, r1p_world_uv(mix(R, o + R * hi, found), half_y), 0.0);
	return	half4(s.rgb, saturate(6.0 - 6.0 * s.a) * step(0.5, r1p_refl.y));	// у дальнего края карта тает в небо
}

#ifdef R1P_SSR
// Прошлый кадр: только подвижные предметы, статику уже дала карта мира. Луч шагает лишь на отрезке, где проходит
// через их шары; к краям экрана и с расстоянием -- затухание.
half4	r1p_screen_refl	(float3 pos_w, float3 R)	{
	const float	range	= 25.0;
	float	t0	= range;
	float	t1	= 0.0;
	for (int i = 0; i < 8; i++) {
		float4	s	= r1p_refl_dyn[i];
		if (s.w <= 0.0)
			break;
		float3	c	= s.xyz - pos_w;
		float	b	= dot(c, R);
		float	q	= s.w * s.w - dot(c, c) + b * b;
		if (q <= 0.0)
			continue;
		q	= sqrt(q);
		if (b + q > 0.05 && b - q < range) {
			t0	= min(t0, max(b - q, 0.05));
			t1	= max(t1, min(b + q, range));
		}
	}
	if (t1 <= t0)
		return	half4(0.0);

	int	steps	= int(r1p_refl.z);
	float	prev	= t0;
	for (int i = 1; i <= steps; i++) {
		float	t	= mix(t0, t1, float(i) / float(steps));
		float4	h	= mul(m_r1p_ssr, float4(pos_w + R * t, 1.0));
		if (h.w < 0.2)
			break;
		float2	uv	= h.xy / h.w;
		if (any(lessThan(uv, float2(0.0))) || any(greaterThan(uv, float2(1.0))))
			break;
		float4	hit	= r1p_prev_frame(uv);
		if (h.w > hit.a + 0.03 && hit.a > 1.2) {	// ближе -- оружие в руках
			// Точное место -- делением пополам. Луч мог пройти и позади предмета: тогда глубина в найденной точке
			// не сходится, и цвет брать нельзя (сталкеры отражались не перевёрнутыми и со сдвигом).
			float	lo	= prev;
			float	hi	= t;
			float	hw	= h.w;
			for (int j = 0; j < 5; j++) {
				float	mid	= 0.5 * (lo + hi);
				float4	h2	= mul(m_r1p_ssr, float4(pos_w + R * mid, 1.0));
				float2	uv2	= h2.xy / h2.w;
				float4	s2	= r1p_prev_frame(uv2);
				if (h2.w > s2.a + 0.02 && s2.a > 1.2) {
					hi	= mid;
					uv	= uv2;
					hit	= s2;
					hw	= h2.w;
				} else
					lo	= mid;
			}
			// Дорога в гору: луч сразу уходит в неё, и лужа отражала бы саму себя, с каждым кадром ярче.
			if (R.y * hi < 0.05)
				return	half4(0.0);
			if (hw - hit.a < 0.25 + 0.01 * hw + (hi - lo)) {
				// Стена или земля за предметом: она есть в карте мира, второй раз не нужна.
				if (r1p_refl.y > 2.5) {
					highp float4	m	= mul(m_r1p_mirror, float4(pos_w + R * hi, 1.0));
					highp float	d	= textureLod(s_wrefl, clamp(m.xy / max(m.w, 0.05), 0.002, 0.998) * r1p_refl_prev.xy, 0.0).a * r1p_refl.w;
					if (m.w * 1.01 + 0.1 > d)
						return	half4(0.0);
				} else if (r1p_refl.y > 0.5) {
					highp float3	v	= pos_w + R * hi - r1p_refl_pos.xyz;
					highp float	d	= r1p_world_dist(v, 2.0 * max(r1p_refl.y - 1.0, 0.0)) * r1p_refl.w;
					if (length(v) * 1.01 + 0.1 > d)
						return	half4(0.0);
				}
				float2	e	= saturate(min(uv, 1.0 - uv) * 8.0);
				return	half4(hit.rgb, e.x * e.y * saturate(3.0 - 3.0 * hi / range));
			}
		}
		prev	= t;
	}
	return	half4(0.0);
}
#endif

// Что видно в воде по направлению R: небо, поверх -- мир вокруг, поверх -- подвижные предметы из прошлого кадра.
half3	r1p_reflect	(float3 pos_w, float3 R)	{
	// Мир и подвижное -- в том же радиусе, что и лужи, с тем же краем; дальше вода отражает одно небо.
	half3	c	= r1p_sky(R);
	if (r1p_known_no_world && r1p_known_no_ssr)
		return	c;
	half	amount	= r1p_refl.y > 0.5 || r1p_refl.z > 0.5 ? 1.0 - smoothstep(0.7, 1.0, distance(pos_w, eye_position) / r1p_refl.x) : 0.0;
	if (amount <= 0.0)
		return	c;
	if (!r1p_known_no_world && r1p_refl.y > 0.5) {
		half4	wrl;
		if (r1p_mirror_only || r1p_refl.y > 2.5)
			wrl	= r1p_mirror_refl(pos_w, R);
		else
			wrl	= r1p_world_refl(pos_w, R);
		c	= mix(c, wrl.rgb, wrl.a * amount);
	}
#ifdef R1P_SSR
	if (!r1p_mirror_only && !r1p_known_no_ssr && r1p_refl.z > 0.5) {
		half4	scr	= r1p_screen_refl(pos_w, R);
		c	= mix(c, scr.rgb, scr.a * amount);
	}
#endif
	return	c;
}

// Отражение: у мокрой плёнки -- слабый блеск под острым углом, в луже -- само небо с облаками.
half3	r1p_wet_reflect	(half3 N, half3 view_dir, half2 wet, float3 pos_w)	{
	if (wet.x <= 0.0)
		return half3(0.0);
	half	k	= 1.0 - saturate(dot(N, view_dir));
	half3	c	= fog_color.rgb * ((0.02 + 0.98 * k * k * k * k * k) * 0.3 * wet.x * (1.0 - wet.y));
#ifndef R1P_TERRAIN
	// Небо сверху -- тоже источник: в пасмурную погоду блик на мокром материале даёт оно.
	half	h	= saturate(dot(N, normalize(view_dir + half3(0.0, 0.8, 0.0))));
	h		*= h; h *= h;
	c		+= L_hemi_color.rgb * (h * h * (0.2 + 1.2 * r1p_gloss) * wet.x * (1.0 - wet.y));
#endif
	if (wet.y > 0.0)
		c	+= r1p_reflect(pos_w, reflect(-view_dir, N)) * ((0.22 + 0.78 * k * k) * wet.y * r1p_refl_pos.w);
	return	c;
}

#else
half3	r1p_reflect	(float3 pos_w, float3 R)	{ return r1p_sky(R); }	// вода отражает только небо
half3	r1p_wet_reflect	(half3 N, half3 view_dir, half2 wet, float3 pos_w)	{ return half3(0.0); }
#endif

// Свет вдоль поверхности: наклонённая bump-картой нормаль ловит его и там, где сама стена к лампе почти ребром, --
// россыпь ярких точек. Гасится по геометрической нормали.
half	r1p_grazing	(half3 geom_n, half3 light_dir)	{
	return	smoothstep(0.0, 0.2, dot(normalize(geom_n), normalize(light_dir)));
}

// ---- Атлас теней фонаря и ближайших ламп (CRender::render_r1p_light_shadows).
uniform sampler2DShadow	s_lsmap;
uniform highp float4x4	m_lshadow;	// прожектор: мир -> координаты атласа (xy*w, w -- глубина от источника, м)
uniform highp float4	r1p_lshadow;	// x=0 тени нет, 1 прожектор, 2 точечный; y=1/атлас, z=размер текселя на 1 м, w=сторона плитки
uniform highp float4	r1p_lsdepth;	// xy: глубина = x + y/w; zw -- угол плитки в атласе
uniform highp float4	r1p_lspos;	// положение источника при съёмке карты

// Доля света динамического источника в точке: 1 -- освещена, 0 -- в тени.
half	r1p_light_shadow	(float3 pos_w, half3 geom_n, half3 light_dir)	{
	if (r1p_lshadow.x < 0.5)
		return 1.0;
#if defined(R1P_LAMP_POINT)
	const bool	point	= true;
#elif defined(R1P_LAMP_SPOT)
	const bool	point	= false;
#else
	bool	point	= r1p_lshadow.x > 1.5;
#endif
	half3	Ng	= normalize(geom_n);
	float	slope	= 1.25 - saturate(dot(Ng, light_dir));
	float	dist	= distance(pos_w, r1p_lspos.xyz);
	float3	p	= pos_w + Ng * (r1p_lshadow.z * dist * slope + 0.005);
	float	w;
	float2	uv;
	float2	origin	= r1p_lsdepth.zw;
	if (point) {
		// Грань куба -- по наибольшей составляющей; оси те же, что face_dir/face_up в R1P_LightShadow.cpp.
		float3	v	= p - r1p_lspos.xyz;
		float3	a	= abs(v);
		float2	st;
		float2	face;
		if (a.x >= a.y && a.x >= a.z) {
			w = a.x; st = float2(v.x > 0.0 ? -v.z : v.z, v.y); face = float2(v.x > 0.0 ? 0.0 : 1.0, 0.0);
		} else if (a.y >= a.z) {
			w = a.y; st = float2(v.x, v.y > 0.0 ? -v.z : v.z); face = v.y > 0.0 ? float2(2.0, 0.0) : float2(0.0, 1.0);
		} else {
			w = a.z; st = float2(v.z > 0.0 ? v.x : -v.x, v.y); face = float2(v.z > 0.0 ? 1.0 : 2.0, 1.0);
		}
		float	k	= 1.0 - 4.0 * r1p_lshadow.y / r1p_lshadow.w;	// поле в 2 текселя с каждой стороны
		origin	+= face * r1p_lshadow.w;
		uv	= origin + (0.5 + 0.5 * k * st / max(w, 0.001)) * r1p_lshadow.w;
	} else {
		float4	h	= mul(m_lshadow, float4(p, 1.0));
		w	= h.w;
		uv	= h.xy / max(w, 0.001);
		float2	in_tile	= (uv - origin) / r1p_lshadow.w;
		if (w <= 0.0 || min(in_tile.x, in_tile.y) < 0.0 || max(in_tile.x, in_tile.y) > 1.0)
			return 1.0;
	}
	float	z	= w * 0.996 - 0.01;
	z		= r1p_lsdepth.x + r1p_lsdepth.y / max(z, 0.001);
	if (z <= 0.0 || z >= 1.0)
		return 1.0;
	float	d	= r1p_lshadow.y * 0.75;
	float2	lo	= origin + r1p_lshadow.y * 0.5;
	float2	hi	= origin + r1p_lshadow.w - r1p_lshadow.y * 0.5;
	half	s	= textureLod(s_lsmap, float3(clamp(uv + float2(-d, -d), lo, hi), z), 0.0);
	s		+= textureLod(s_lsmap, float3(clamp(uv + float2( d, -d), lo, hi), z), 0.0);
	s		+= textureLod(s_lsmap, float3(clamp(uv + float2(-d,  d), lo, hi), z), 0.0);
	s		+= textureLod(s_lsmap, float3(clamp(uv + float2( d,  d), lo, hi), z), 0.0);
	return	s * 0.25;
}

#if defined(R1P_LAMPS) && !defined(R1_FL)
// ---- Лампы вместе с предметом (CRender::collect_r1p_lamps): r1p_lamp_ids.x -- номера + 1, по 4 бита, до шести на отрисовку.
// Освещение то же, что в add_point.ps и add_spot.ps. Кода нет ни в одном конвейере, кроме собранного под предмет с лампой.
#define r1p_known_points ((r1_known & 256u) != 0u)
#define r1p_known_spots ((r1_known & 512u) != 0u)
#define r1p_known_lamps ((r1_known & 768u) != 0u)
uniform sampler2D	s_fl_lmap;
uniform sampler2D	s_fl_att;
uniform highp float4	r1p_lamp_ids;
uniform highp float4	r1p_lamp[40];	// по 5: место + 1/(2 радиуса); цвет + (0 точка, 1.. номер прожектора + 1); r1p_lshadow; r1p_lsdepth; r1p_lspos
uniform highp float4	r1p_lamp_spot[28];	// по 7: строки L_dynamic_xform (4) и m_lshadow (x, y, w)
half3	r1p_lamps_lit	= half3(0.0);	// прибавляется после тумана, как делал отдельный проход

half	r1p_lamp_shadow	(float3 pos_w, half3 Ng, half3 light_dir, highp int at, highp int spot)	{
	highp float4	sh	= r1p_lamp[at + 2];
	if (sh.x < 0.5)
		return 1.0;
	highp float4	sd	= r1p_lamp[at + 3];
	float3	from	= r1p_lamp[at + 4].xyz;
	float	slope	= 1.25 - saturate(dot(Ng, light_dir));
	float3	p	= pos_w + Ng * (sh.z * distance(pos_w, from) * slope + 0.005);
	float	w;
	float2	uv;
	float2	origin	= sd.zw;
	if (r1p_known_points && (!r1p_known_spots || spot < 0)) {
		float3	v	= p - from;
		float3	a	= abs(v);
		float2	st;
		float2	face;
		if (a.x >= a.y && a.x >= a.z) {
			w = a.x; st = float2(v.x > 0.0 ? -v.z : v.z, v.y); face = float2(v.x > 0.0 ? 0.0 : 1.0, 0.0);
		} else if (a.y >= a.z) {
			w = a.y; st = float2(v.x, v.y > 0.0 ? -v.z : v.z); face = v.y > 0.0 ? float2(2.0, 0.0) : float2(0.0, 1.0);
		} else {
			w = a.z; st = float2(v.z > 0.0 ? v.x : -v.x, v.y); face = float2(v.z > 0.0 ? 1.0 : 2.0, 1.0);
		}
		float	k	= 1.0 - 4.0 * sh.y / sh.w;
		origin	+= face * sh.w;
		uv	= origin + (0.5 + 0.5 * k * st / max(w, 0.001)) * sh.w;
	} else {
		float4	h	= float4(p, 1.0);
		w	= dot(r1p_lamp_spot[spot + 6], h);
		uv	= float2(dot(r1p_lamp_spot[spot + 4], h), dot(r1p_lamp_spot[spot + 5], h)) / max(w, 0.001);
		float2	in_tile	= (uv - origin) / sh.w;
		if (w <= 0.0 || min(in_tile.x, in_tile.y) < 0.0 || max(in_tile.x, in_tile.y) > 1.0)
			return 1.0;
	}
	float	z	= sd.x + sd.y / max(w * 0.996 - 0.01, 0.001);
	if (z <= 0.0 || z >= 1.0)
		return 1.0;
	float	d	= sh.y * 0.75;
	float2	lo	= origin + sh.y * 0.5;
	float2	hi	= origin + sh.w - sh.y * 0.5;
	half	s	= textureLod(s_lsmap, float3(clamp(uv + float2(-d, -d), lo, hi), z), 0.0);
	s		+= textureLod(s_lsmap, float3(clamp(uv + float2( d, -d), lo, hi), z), 0.0);
	s		+= textureLod(s_lsmap, float3(clamp(uv + float2(-d,  d), lo, hi), z), 0.0);
	s		+= textureLod(s_lsmap, float3(clamp(uv + float2( d,  d), lo, hi), z), 0.0);
	return	s * 0.25;
}

void	r1p_lamps	(half4 t_base, half3 N, half3 geom_n, half2 wet, float3 pos_w)	{
	if (!r1p_known_lamps || t_base.a <= 0.0)	// прозрачное отдельный проход отбрасывал
		return;
	half3	base	= t_base.rgb;
	half3	Ng	= normalize(geom_n);
	half3	view_dir	= normalize(eye_position - pos_w);
	half	fogged	= saturate(calc_fogging(float4(pos_w, 1.0)));
	half	power	= mix(16.0, 64.0, wet.x);
	half3	gloss	= mix(base, half3(0.45), wet.x * 0.8) * (r1p_spec_int(wet.x) * 0.85 * fogged * 2.0);
	half	dark	= r1p_wet_dark(wet) * 2.0;
	highp float	ids	= r1p_lamp_ids.x;
	while (ids > 0.0) {	// число повторов компилятору неизвестно -- тело не размножается
		highp float	rest	= floor(ids * 0.0625);
		highp int	at	= int(ids - rest * 16.0) * 5 - 5;
		ids	= rest;
		highp float4	lp	= r1p_lamp[at];
		highp float4	lc	= r1p_lamp[at + 1];
		float3	to	= lp.xyz - pos_w;
		half3	light_dir	= normalize(to);
		half	edge	= smoothstep(0.0, 0.2, dot(Ng, light_dir));
		if (edge <= 0.0)
			continue;
		half3	reach;
		highp int	spot	= int(lc.w) * 7 - 7;
		if (r1p_known_points && (!r1p_known_spots || spot < 0)) {
			float3	q	= to * (lp.w * 2.0);
			reach	= half3(saturate(1.0 - dot(q, q)));
		} else {
			float4	h	= float4(pos_w, 1.0);
			float3	t	= float3(dot(r1p_lamp_spot[spot], h), dot(r1p_lamp_spot[spot + 1], h), dot(r1p_lamp_spot[spot + 3], h));
			float	far	= dot(r1p_lamp_spot[spot + 2], h);
			if (far > 1.004 || min(t.x, t.y) < -0.004 || max(t.x, t.y) > t.z + 0.004)
				continue;
			reach	= textureLod(s_fl_lmap, t.xy / max(t.z, 0.0001), 0.0).rgb * textureLod(s_fl_att, float2(far), 0.0).rgb;
		}
		if (max(reach.r, max(reach.g, reach.b)) * edge < 0.002)
			continue;
		edge	*= r1p_lamp_shadow(pos_w, Ng, light_dir, at, spot);
		if (edge <= 0.0)
			continue;
		half3	c	= min(lc.rgb * (max(dot(N, light_dir), 0.0) * fogged), half3(2.0));
		half3	lit	= base * r1p_light_tone(c * reach) * dark;
		lit	+= lc.rgb * reach * gloss * calc_specular(N, view_dir, light_dir, power, 1.0);
		r1p_lamps_lit	+= lit * edge;
	}
}
#else
#define r1p_known_lamps false
const half3	r1p_lamps_lit	= half3(0.0);
void	r1p_lamps	(half4 t_base, half3 N, half3 geom_n, half2 wet, float3 pos_w)	{ }
#endif // R1P_LAMPS
#endif // R1_PS
#endif // R1P

#ifdef R1_GRASS
// ---- Фонарь и лампы на траве (R1_GrassLight.cpp): своего прохода ламп у травы нет.
#define R1_GRASS_LAMPS 4
uniform highp float4	r1_grass_lamp[R1_GRASS_LAMPS * 3];
float3	r1_grass_light	(highp float3 pos_w)	{
	float3	sum	= float3(0.0);
	for (int i = 0; i < R1_GRASS_LAMPS; ++i)
	{
		highp float4	p	= r1_grass_lamp[i * 3];
		if (p.w <= 0.0)
			break;
		highp float3	d	= pos_w - p.xyz;
		highp float	d2	= dot(d, d);
		float	k	= 1.0 - d2 * p.w;
		if (k <= 0.0)
			continue;	// почти вся трава кадра: сюда лампа не достаёт
		float4	c	= r1_grass_lamp[i * 3 + 1];
		if (c.w > 0.0)
		{
			highp float	z	= dot(d, r1_grass_lamp[i * 3 + 2].xyz);
			float	r	= z > 0.05 ? saturate(1.0 - (d2 - z * z) / (z * z) * c.w) : 0.0;	// 1 -- ось луча, 0 -- край
			k	*= r * r * (3.0 - 2.0 * r);
		}
		sum	+= c.rgb * k;
	}
	sum	*= 0.35;	// у травинок нормали нет: средний наклон к свету, чуть ярче земли под скользящим лучом
	return	sum * 1.25 / (1.0 + 0.45 * sum);	// тот же мягкий срез, что у земли (r1p_light_tone)
}
#endif

XR_MP float4	calc_spot 	(out float4 tc_lmap, out float2 tc_att, float4 w_pos, float3 w_norm)	{
	float4 	s_pos	= mul	(L_dynamic_xform, w_pos);
	tc_lmap		= s_pos.xyww;			// projected in ps/ttf
	tc_att 		= float2(s_pos.z);		// z=distance * (1/range)
	float3 	L_dir_n = normalize	(w_pos.xyz - L_dynamic_pos.xyz);
	XR_MP float 	L_scale	= dot(w_norm,-L_dir_n);
	return 	L_dynamic_color*L_scale*saturate(calc_fogging(w_pos));
}
XR_MP float4	calc_point 	(out float2 tc_att0, out float2 tc_att1, float4 w_pos, float3 w_norm)	{
	float3 	L_dir_n = normalize	(w_pos.xyz - L_dynamic_pos.xyz);
	XR_MP float 	L_scale	= dot		(w_norm,-L_dir_n);
	float3	L_tc 	= (w_pos.xyz - L_dynamic_pos.xyz) * L_dynamic_pos.w + 0.5;	// tc coords
	tc_att0		= L_tc.xz;
	tc_att1		= L_tc.xy;
	return 	L_dynamic_color*L_scale*saturate(calc_fogging(w_pos));
}
XR_MP float3	calc_sun		(float3 norm_w)	{ return L_sun_color*max(dot((norm_w),-L_sun_dir_w),0.0); 		}
XR_MP float3 	calc_model_hemi 	(float3 norm_w)	{ return (norm_w.y*0.5+0.5)*L_dynamic_props.w*L_hemi_color.rgb; }
XR_MP float3	calc_model_lq_lighting	(float3 norm_w) { return calc_model_hemi(norm_w) + L_ambient.rgb + L_dynamic_props.xyz*calc_sun(norm_w); 	}
XR_MP float3 	_calc_model_hemi 	(float3 norm_w)	{ return max(0.0,norm_w.y)*0.2*L_hemi_color.rgb; 				}
XR_MP float3	_calc_model_lq_lighting	(float3 norm_w) { return calc_model_hemi(norm_w) + L_ambient.rgb + 0.5*calc_sun(norm_w); 	}
float4 	calc_model_lmap 	(float3 pos_w)	{
	float3  pos_wc	= clamp		(pos_w,m_plmap_clamp[0].xyz,m_plmap_clamp[1].xyz);	// clamp to BBox
	float4 	pos_w4c	= float4	(pos_wc,1.0);
	float4 	plmap 	= mul		(m_plmap_xform,pos_w4c);				// calc plmap tc
	return  plmap.xyww;
}

struct 	v_lmap
{
	float4	P;	// POSITION			// (float,float,float,1)
	float4	N;	// NORMAL			// (nx,ny,nz,hemi occlusion)
	float4	T;	// TANGENT
	float4	B;	// BINORMAL
	float2	uv0;	// TEXCOORD0		// (base)
	float2	uv1;	// TEXCOORD1		// (lmap/compressed)
};
struct	v_vert
{
	float4	P;	// POSITION		// (float,float,float,1)
	float4	N;	// NORMAL		// (nx,ny,nz,hemi occlusion)
	float4	T;	// TANGENT
	float4	B;	// BINORMAL
	float4	color;	// COLOR0		// (r,g,b,dir-occlusion)
	float2	uv0;	// TEXCOORD0	// (u0,v0)
};
struct 	v_model
{
	float4	pos;	// POSITION	// (float,float,float,1)
	float3	norm;	// NORMAL	// (nx,ny,nz)
	float3	T;	// TANGENT	// (nx,ny,nz)
	float3	B;	// BINORMAL	// (nx,ny,nz)
	float2	tc;	// TEXCOORD0	// (u,v)
#ifdef SKIN_COLOR
	float3 	rgb_tint;
#endif
};
struct	v_detail
{
	float4	pos;	// POSITION	// (float,float,float,1)
	float4	misc;	// TEXCOORD0	// (u(Q),v(Q),frac,matrix-id)
};
struct 	vf_spot
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0	// base
	float4	tc1;	// TEXCOORD1	// lmap, projected
	float2	tc2;	// TEXCOORD2	// att + clipper
#ifdef DL_DETAILS
	float2	tcd;	// TEXCOORD3	// details
#endif
	float4	color;	// COLOR0
#ifdef R1P
	float4	pos_w;	// TEXCOORD4	// мировая позиция (xyz, w=1)
	float4	norm_w;	// TEXCOORD5	// мировая нормаль (xyz, w=0)
	float4	tan_w;	// TEXCOORD6	// мировая касательная (xyz) + знак TBN (w)
#endif
};
struct 	vf_point
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0	// base
	float2	tc1;	// TEXCOORD1	// att1 + clipper
	float2	tc2;	// TEXCOORD2	// att2 + clipper
#ifdef DL_DETAILS
	float2	tcd;	// TEXCOORD3	// details
#endif
	float4	color;	// COLOR0
#ifdef R1P
	float4	pos_w;	// TEXCOORD4	// мировая позиция (xyz, w=1)
	float4	norm_w;	// TEXCOORD5	// мировая нормаль (xyz, w=0)
	float4	tan_w;	// TEXCOORD6	// мировая касательная (xyz) + знак TBN (w)
#endif
};
//////////////////////////////////////////////////////////////////////////////////////////
uniform sampler2D 	s_base;
uniform samplerCube 	s_env;
uniform sampler2D 	s_lmap;
uniform sampler2D 	s_hemi;
uniform sampler2D 	s_att;
uniform sampler2D 	s_detail;
// Движок ставит «один уровень текстуры» всем сэмплерам шейдера, где есть mip_dither.h, поэтому размывать границу уровней надо
// в каждой выборке с уровнями: без этого по полу и стенам шли резкие полосы смены чёткости.
#ifdef MIP_DITHER_H
#define r1p_mip(s, tc)	tex2Dm(s, tc)
highp float	r1p_mip_scale	()	{ return xr_mip_one != 0u ? exp2(xr_mip_shift()) : 1.0; }	// то же для textureGrad
#else
#define r1p_mip(s, tc)	texture(s, tc)
#define r1p_mip_scale()	1.0
#endif
#ifdef R1P
uniform sampler2D 	s_bump;
#ifdef R1P_PARALLAX
uniform sampler2D 	s_bumpX;	// альфа -- высота
uniform highp float4	r1p_parallax;	// x=0 нет, 1 простой, 2 с перекрытием; y=глубина в долях текстуры
#endif
#if defined(R1P_PARALLAX) && !defined(R1P_TERRAIN)
// Режим 2: на краях выступов сдвиг рвётся, и по сдвинутым координатам видеочип брал бы размытый мип-уровень.
// Поэтому там производные -- до сдвига (их ставит r1p_parallax_shift). На Adreno это дорого; в режиме 1 сдвиг
// плавный (высота сглажена), хватает обычной выборки. Делить точки на кромки и середину нельзя: ветвление по точкам
// на Adreno 650 дороже самих выборок (+1,5..2 мс у стены, даже в режиме 1).
highp float2	r1p_dx;
highp float2	r1p_dy;
// Режим 2: глубина рельефа в долях текстуры (0 -- объёма нет), мип-уровень высоты, солнце в осях текстуры
highp float	r1p_depth	= 0.0;
highp float	r1p_hlod;
highp float3	r1p_sun_ts;
half4	r1p_tex	(sampler2D s, float2 tc, float2 scale)	{
	if (r1p_known_parallax != 0u ? r1p_known_parallax != 2u : r1p_parallax.x < 1.5)
		return r1p_mip(s, tc);
	scale	*= r1p_mip_scale();
	return	textureGrad(s, tc, r1p_dx * scale, r1p_dy * scale);
}
#else
#define r1p_tex(s, tc, scale)	r1p_mip(s, tc)
#endif
// Нормаль из карты рельефа (bump map). Упаковка STALKER:
// R = gloss, G = normal.z, B = normal.y, A = normal.x, каналы 0.5 + 0.5*n.
half3	unpack_bump_normal	(half2 tc)	{
	half4	Nu	= r1p_tex(s_bump, tc, float2(1.0));
	r1p_gloss	= Nu.x;
	half3	n	= 2.0 * Nu.wzy - 1.0;
	n.xy		*= 1.15;	// рельеф заметнее, но без «чернового» перепада и наложения щелей
	n.z		*= 0.55;	// умеренный контраст: чуть мягче, чем 1.35/0.5
	return	normalize(n);
}

#ifdef R1P_TERRAIN
// Ландшафт, как в R2 (deffer_impl_flat.ps): цвет и нормали четырёх детальных текстур (трава, асфальт, земля...)
// смешиваются по маске уровня. Слои с нулевым весом не читаются; производные берутся до ветвлений.
uniform sampler2D 	s_mask;
uniform sampler2D 	s_dt_r;
uniform sampler2D 	s_dt_g;
uniform sampler2D 	s_dt_b;
uniform sampler2D 	s_dt_a;
uniform sampler2D 	s_dn_r;
uniform sampler2D 	s_dn_g;
uniform sampler2D 	s_dn_b;
uniform sampler2D 	s_dn_a;
#define R1P_LAYERS	\
	float2	tcd	= tc * dt_params.xy;	\
	highp float	k	= r1p_mip_scale();	\
	float2	dx	= dFdx(tcd) * k;	\
	float2	dy	= dFdy(tcd) * k;	\
	half4	m	= r1p_mip(s_mask, tc);	\
	m		/= max(dot(m, half4(1.0)), 0.001);
#define R1P_LAYER(w, to, s)	to += textureGrad(s, tcd, dx, dy) * w
half3	r1p_terrain_unpack	(half4 n, half4 m)	{ return normalize((2.0 * n.wzy - dot(m, half4(1.0)) + half3(0.0, 0.0, 0.001)) * half3(1.15, 1.15, 0.55)); }
half3	r1p_terrain_normal	(half2 tc)	{
	R1P_LAYERS
	half4	n	= half4(0.0);
	if (m.r > 0.0) R1P_LAYER(m.r, n, s_dn_r);
	if (m.g > 0.0) R1P_LAYER(m.g, n, s_dn_g);
	if (m.b > 0.0) R1P_LAYER(m.b, n, s_dn_b);
	if (m.a > 0.0) R1P_LAYER(m.a, n, s_dn_a);
	return	r1p_terrain_unpack(n, m);
}

// Вместе с цветом тех же слоёв: рисунок трещин и камней должен совпадать с рельефом.
half3	r1p_terrain_layers	(half2 tc, out half3 color)	{
	R1P_LAYERS
	half4	n	= half4(0.0);
	half4	c	= half4(0.0);
	if (m.r > 0.0) { R1P_LAYER(m.r, n, s_dn_r); R1P_LAYER(m.r, c, s_dt_r); }
	if (m.g > 0.0) { R1P_LAYER(m.g, n, s_dn_g); R1P_LAYER(m.g, c, s_dt_g); }
	if (m.b > 0.0) { R1P_LAYER(m.b, n, s_dn_b); R1P_LAYER(m.b, c, s_dt_b); }
	if (m.a > 0.0) { R1P_LAYER(m.a, n, s_dn_a); R1P_LAYER(m.a, c, s_dt_a); }
	color	= c.rgb;
	return	r1p_terrain_unpack(n, m);
}
#endif

#ifdef R1P_PARALLAX
// ---- Параллакс: сдвиг текстуры по высоте рельефа. Одинаков в основном проходе и в проходах света -- иначе у края
// пятна фонаря рисунок двоился бы. С 3 м слабеет, дальше 6 м его нет.
// Взгляд в касательном базисе; w -- сила эффекта.
float4	r1p_parallax_view	(float3 pos_w, half3 geom_n, half4 tan_w)	{
	float3	V	= eye_position - pos_w;
	float	dist	= length(V);
	float	power	= saturate(2.0 - dist * (1.0 / 3.0));
	if (power <= 0.0)
		return float4(0.0);
	V		/= max(dist, 0.001);
	half3	N	= normalize(geom_n);
	half3	T	= tan_w.xyz - N * dot(N, tan_w.xyz);
	half	tl	= dot(T, T);
	if (tl < 1e-8)
		return float4(0.0);
	T		*= inversesqrt(tl);
	half3	B	= cross(N, T) * (tan_w.w < 0.0 ? -1.0 : 1.0);
	float3	v	= float3(dot(V, T), dot(V, B), dot(V, N));
#ifndef R1P_TERRAIN
	r1p_sun_ts	= -float3(dot(L_sun_dir_w, T), dot(L_sun_dir_w, B), dot(L_sun_dir_w, N));
#endif
	return	float4(v, power * saturate(v.z * 5.0));
}

// Мип-уровень сглаженной высоты: по резкой сдвиг прыгал бы на каждом зерне -- трещины рвутся, текстура мылится.
float	r1p_height_lod	(float2 sz, float2 dx, float2 dy)	{
	dx		*= sz;
	dy		*= sz;
	return	max(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)) + 1.0, 3.0);
}

#ifdef R1P_TERRAIN
half	r1p_parallax_shadow	(float2 tc, half sun)	{ return sun; }
half	r1p_cavity	(float2 tc, float3 pos_w)	{ return 1.0; }	// карты высот нет, а цвет трещин и так тёмный

// У ландшафта высота -- яркость главного слоя: трещины и щели тёмные.
float2	r1p_parallax_shift	(float2 tc, float3 pos_w, half3 geom_n, half4 tan_w)	{
	float2	tcd	= tc * dt_params.xy;
	float2	dx	= dFdx(tcd);
	float2	dy	= dFdy(tcd);
	if (r1p_known_parallax == 3u || (r1p_known_parallax == 0u && r1p_parallax.x < 0.5))
		return float2(0.0);
	float4	v	= r1p_parallax_view(pos_w, geom_n, tan_w);
	if (v.w <= 0.0)
		return float2(0.0);
	half4	m	= textureLod(s_mask, tc, 0.0);
	half	top	= max(max(m.r, m.g), max(m.b, m.a));
	half3	c;
	float2	sz	= m.r >= top ? float2(textureSize(s_dt_r, 0)) : m.g >= top ? float2(textureSize(s_dt_g, 0))
			: m.b >= top ? float2(textureSize(s_dt_b, 0)) : float2(textureSize(s_dt_a, 0));
	float	lod	= r1p_height_lod(sz, dx, dy);
	if (m.r >= top)		c = textureLod(s_dt_r, tcd, lod).rgb;
	else if (m.g >= top)	c = textureLod(s_dt_g, tcd, lod).rgb;
	else if (m.b >= top)	c = textureLod(s_dt_b, tcd, lod).rgb;
	else			c = textureLod(s_dt_a, tcd, lod).rgb;
	half	h	= dot(c, half3(0.3333333)) - 0.5;
	return	v.xy * (h * r1p_parallax.y * v.w) / dt_params.xy;
}
#else
// Щели текстуры: точка ниже среднего вокруг неё темнее. С 6 м слабеет, дальше 12 м его нет. Звать после
// r1p_parallax_shift.
half	r1p_cavity	(float2 tc, float3 pos_w)	{
	float	power	= r1p_ao.x * saturate(2.0 - distance(eye_position, pos_w) * (1.0 / 6.0));
	if (power <= 0.0 || r1p_parallax.x < 0.5)
		return	1.0;
	float2	sz	= float2(textureSize(s_bumpX, 0));
	float2	dx	= r1p_dx * sz;
	float2	dy	= r1p_dy * sz;
	// Не резче второго мип-уровня: иначе темнеют не швы, а каждая крапинка материала.
	float	lod	= max(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)), 2.0);
	half	deep	= textureLod(s_bumpX, tc, lod + 3.0).a - textureLod(s_bumpX, tc, lod).a;
	return	1.0 - smoothstep(0.03, 0.35, deep) * 0.8 * power;
}

float2	r1p_parallax_shift	(float2 tc, float3 pos_w, half3 geom_n, half4 tan_w)	{
	float2	dx	= dFdx(tc);
	float2	dy	= dFdy(tc);
	r1p_dx		= dx;
	r1p_dy		= dy;
	if (r1p_known_parallax == 3u || (r1p_known_parallax == 0u && r1p_parallax.x < 0.5))
		return float2(0.0);
	float4	v	= r1p_parallax_view(pos_w, geom_n, tan_w);
	if (v.w <= 0.0)
		return float2(0.0);
	if (r1p_known_parallax != 0u ? r1p_known_parallax != 2u : r1p_parallax.x < 1.5)
		return v.xy * ((textureLod(s_bumpX, tc, r1p_height_lod(float2(textureSize(s_bumpX, 0)), dx, dy)).a - 0.5) * r1p_parallax.y * v.w);
	// Луч сквозь слой высот, как в R3 (sload.h): выступы перекрывают впадины. Карта высот резкая -- грани кирпичей
	// прямые, по сглаженной они выходили овальными. Под острым углом сдвиг не растёт, а шаг луча -- около точки
	// текстуры: длинный шаг рисовал слои, и кирпичи множились.
	r1p_depth	= r1p_parallax.y * v.w;
	float2	dir	= -v.xy * r1p_depth;
	int	steps	= int(mix(14.0, 6.0, v.z));
	float	dt	= 1.0 / float(steps);
	float2	sz	= float2(textureSize(s_bumpX, 0));
	r1p_hlod	= max(0.5 * log2(max(max(min(dot(dx * sz, dx * sz), dot(dy * sz, dy * sz)), dot(dir * sz, dir * sz) * dt * dt), 1.0)), 0.0);
	float	t	= 0.0;
	float	above	= 1.0 - textureLod(s_bumpX, tc, r1p_hlod).a;	// глубина поверхности под лучом
	float	prev	= above;
	for (int i = 0; i < steps && above > t; ++i) {
		prev	= above - t;
		t	+= dt;
		above	= 1.0 - textureLod(s_bumpX, tc + dir * t, r1p_hlod).a;
	}
	if (t > 0.0)
		t	-= dt * (t - above) / max(t - above + prev, 0.001);
	return	dir * t;
}

// Тень выступов на соседние щели: из найденной точки луч идёт к солнцу по той же карте высот. Только режим 2; sun -- сколько солнца
// уже дошло: в тени считать нечего.
half	r1p_parallax_shadow	(float2 tc, half sun)	{
	if (sun <= 0.0 || r1p_depth <= 0.0 || r1p_sun_ts.z <= 0.05)
		return	sun;
	float	h	= textureLod(s_bumpX, tc, r1p_hlod).a;
	float2	dir	= r1p_sun_ts.xy / max(r1p_sun_ts.z, 0.5) * (r1p_depth * (1.0 - h));
	float	hide	= 0.0;
	for (int i = 1; i <= 4; ++i) {
		float	t	= float(i) * 0.25;
		hide	= max(hide, (textureLod(s_bumpX, tc + dir * t, r1p_hlod).a - mix(h, 1.0, t)) * (1.4 - t));
	}
	return	sun * (1.0 - saturate(hide * 5.0) * 0.85 * saturate(r1p_depth * 60.0));
}
#endif
#endif // R1P_PARALLAX
#ifdef R1P_FLAT
half	r1p_parallax_shadow	(float2 tc, half sun)	{ return sun; }
half	r1p_cavity	(float2 tc, float3 pos_w)	{ return 1.0; }
float2	r1p_parallax_shift	(float2 tc, float3 pos_w, half3 geom_n, half4 tan_w)	{ return float2(0.0); }
#endif
#endif

#define def_distort	half(0.05)	// we get -0.5 .. 0.5 range, this is -512 .. 512 for 1024, so scale it

XR_MP float3	v_hemi 		(float3 n)		{	return L_hemi_color.rgb/* *(.5f + .5f*n.y) */; 		}
XR_MP float3	v_hemi_wrap	(float3 n, float w)	{	return L_hemi_color.rgb/* *(w + (1-w)*n.y) */; 		}
XR_MP float3 	v_sun 		(float3 n)		{	return L_sun_color*max(0.0,dot(n,-L_sun_dir_w));		}
XR_MP float3 	v_sun_wrap	(float3 n, float w)	{	return L_sun_color*(w+(1.0-w)*dot(n,-L_sun_dir_w));	}
half3	p_hemi		(float2 tc) 	{
	half4	t_lmh 	= tex2D		(s_hemi, tc);
#ifdef R1_SOC
	// Тень Чернобыля: в картах освещения её уровней свет неба записан в цвет (альфа пустая) --
	// иначе стены, куда не светит солнце, выходили чёрными (сверка с ПК-оригиналом 15.10).
	return  half3(dot(t_lmh.rgb, half3(1.0/3.0)));
#else
	return  half3(t_lmh.a);
#endif
}

// HLSL сам отбрасывал w у нормали из float4 (D3DCOLOR); здесь -- перегрузки.
half3 	unpack_normal	(half4 v)	{ return unpack_normal(v.xyz); }
half3 	unpack_bx2	(half4 v)	{ return unpack_bx2(v.xyz); }
half3 	unpack_bx4	(half4 v)	{ return unpack_bx4(v.xyz); }

// ps_1_1: выборка по float4 шла с проективным делением (D3DTTFF_PROJECTED,
// b_ps1x_ProjectiveDivide у сэмплера) -- r1 так читает проективную карту света.
#undef tex2D
vec4	tex2D	(sampler2D s, vec2 tc)	{ return texture(s, tc); }
vec4	tex2D	(sampler2D s, vec4 tc)	{ return textureProj(s, tc); }

// ---- обёртки gl_r1: межстадийные переменные -- всегда vec4 (сочетания
// вершинного и пиксельного шейдеров в r1 не всегда совпадают по размеру полей).
vec4	r1_pad	(float v)	{ return vec4(v, 0.0, 0.0, 0.0); }
vec4	r1_pad	(vec2 v)	{ return vec4(v, 0.0, 0.0); }
vec4	r1_pad	(vec3 v)	{ return vec4(v, 0.0); }
vec4	r1_pad	(vec4 v)	{ return v; }

// Конец пиксельного шейдера: туман и альфа-тест, которые в DX9 делал
// фиксированный конвейер. fog -- множитель из вершинного шейдера (1 -- без
// тумана), как oFog; тест пропускает альфу строго больше порога (D3DCMP_GREATER).
#ifdef R1_PS
XR_MP vec4	r1_ps_final	(XR_MP vec4 c, XR_MP float fog)
{
	if ((r1_known & 3u) == 1u || ((r1_known & 3u) == 0u && r1_ffp.y > 0.5))
		c.rgb	= mix(fog_color.rgb, c.rgb, saturate(fog));
	if (c.a <= r1_ffp.x)
		discard;
#ifdef R1P_FULL
	if ((r1_known & 4096u) != 0u)	// зеркало луж и воды: расстояние в альфе, цвет -- как в обычной цели
		c	= vec4(clamp(c.rgb, vec3(0.0), vec3(1.0)), min(r1p_refl.w / gl_FragCoord.w, 1.0));
#endif
	return c;
}
#endif // R1_PS

#endif // COMMON_H
