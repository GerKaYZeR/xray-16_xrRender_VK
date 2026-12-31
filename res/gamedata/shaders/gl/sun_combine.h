#ifndef SUN_COMBINE_H
#define SUN_COMBINE_H

// Свет солнца в combine_1 -- то же, что давали проходы accum_sun_near (ближний
// и средний каскады) и accum_sun_far (дальний) при простой тени в 4 выборки.
//
// Маска: пиксель освещается, если hemi * dot(N, L) даёт больше порога
// (accum_sun_mask.ps). Каскад -- первый, чья коробка содержит точку: камера
// стоит внутри объёма каждого каскада, и проход «объём накрыл пиксель»
// равносилен «точка внутри коробки» (углы: x, y в [-1, 1], z в [0, 1]).
// Дальний каскад берёт всё, что осталось.

// Каскады лежат рядом: участок номер c занимает [c/3, (c+1)/3] по x. Одна
// выборка вместо трёх веток -- три ветки с разными картами компилятор
// считает все разом.
Texture2DShadow s_smap_atlas;

uniform highp float4x4 m_sun_shadow0;
uniform highp float4x4 m_sun_shadow1;
uniform highp float4x4 m_sun_shadow2;
uniform highp float4 sun_combine_z; // пределы глубины коробок ближнего (x, y) и среднего (z, w) каскадов
uniform highp float4 sun_combine_params; // x: солнце здесь, y: масштаб маски
uniform highp float3 view_shadow_proj;

#define SUN_COMBINE_KERNEL 0.6

// Четыре выборки вокруг точки. Прижатие и сдвиг к участку -- один раз на край, а не на выборку.
XR_MP float sun_combine_pcf( float3 t, float c )
{
	const float ts = SUN_COMBINE_KERNEL / float(SMAP_size);
	const float half_texel = 0.5 / float(SMAP_size);
	float4 e = clamp( t.xyxy + float4( -ts, -ts, ts, ts ), half_texel, 1.0 - half_texel );
	e.xz = ( e.xz + c ) / 3.0;
	XR_MP float s = texture( s_smap_atlas, float3( e.xy, t.z ) );
	s += texture( s_smap_atlas, float3( e.zy, t.z ) );
	s += texture( s_smap_atlas, float3( e.xw, t.z ) );
	s += texture( s_smap_atlas, float3( e.zw, t.z ) );
	return s * 0.25;
}

// Точка внутри коробки каскада. Проекция солнца параллельная (w = 1), карта теней -- та же коробка, сдвинутая в
// [0, 1], поэтому отдельные матрицы коробок не нужны: хватает координат тени.
bool sun_combine_inside( float3 t, float2 z )
{
	return all( lessThanEqual( abs( t.xy - 0.5 ), float2( 0.5, 0.5 ) ) ) && t.z >= z.x && t.z <= z.y;
}

float4 sun_combine( gbuffer_data gbd, float2 tc )
{
	if ( sun_combine_params.x == 0.0 )
		return float4( 0.0, 0.0, 0.0, 0.0 );

	// Маска (accum_sun_mask.ps): clip(L - 1/255) при L = hemi*dot(N, dir) + 0.9/255.
	float Lm = gbd.hemi * dot( Ldynamic_dir.xyz, gbd.N ) * sun_combine_params.y + ( 0.9 / 255.0 );
	if ( Lm - ( 1.0 / 255.0 ) < 0.0 )
		return float4( 0.0, 0.0, 0.0, 0.0 );

	float3 P = gbd.P;
#ifdef GBUFFER_OPTIMIZATION
	P += gbd.N * 0.015;	// как в accum_sun_near/far: «виртуальное смещение»
#endif
	float m = xmaterial;
#ifndef USE_R2_STATIC_SUN
	m = gbd.mtl;
#endif
	float4 light = plight_infinity( m, P, gbd.N, Ldynamic_dir.xyz );

	float4 P4 = float4( P, 1.0 );
	float c = 0.0;
	float3 t = mul( m_sun_shadow0, P4 ).xyz;
	if ( !sun_combine_inside( t, sun_combine_z.xy ) )
	{
		c = 1.0;
		t = mul( m_sun_shadow1, P4 ).xyz;
		if ( !sun_combine_inside( t, sun_combine_z.zw ) )
		{
			c = 2.0;
			t = mul( m_sun_shadow2, P4 ).xyz;
		}
	}
	XR_MP float s = sun_combine_pcf( t, c );
	if ( c == 2.0 )
	{
		// Затухание дальнего края (accum_sun_far.ps): к краю с border = 0.4 до 0.5, только со стороны взгляда.
		float2 tc_f = t.xy - float2( 0.5, 0.5 );
		if ( dot( tc_f, view_shadow_proj.xy ) >= 0.0 )
		{
			XR_MP float2 fac = saturate( 5.0 - 10.0 * abs( tc_f ) );
			s = 1.0 - fac.x * fac.y * ( 1.0 - s );
		}
	}

	return blend( Ldynamic_color * light * s, tc );
}

#endif // SUN_COMBINE_H
