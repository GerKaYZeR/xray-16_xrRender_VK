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
uniform highp float4x4 m_sun_box0;
uniform highp float4x4 m_sun_box1;
uniform highp float4 sun_combine_params; // x: солнце здесь, y: масштаб маски
uniform highp float3 view_shadow_proj;

#define SUN_COMBINE_KERNEL 0.6

// Выборка как у tex2Dproj по своей карте с прижатием к краю: координата
// прижимается к участку каскада, иначе фильтр захватил бы соседний.
float sun_combine_tap( float3 t, float c )
{
	const float half_texel = 0.5 / float(SMAP_size);
	float2 uv = clamp( t.xy, half_texel, 1.0 - half_texel );
	uv.x = ( uv.x + c ) / 3.0;
	return texture( s_smap_atlas, float3( uv, t.z ) );
}

float sun_combine_pcf( float4 tc, float c )
{
	const float ts = SUN_COMBINE_KERNEL / float(SMAP_size);
	float3 t = tc.xyz / tc.w;
	float s0 = sun_combine_tap( t + float3( -ts, -ts, 0.0 ), c );
	float s1 = sun_combine_tap( t + float3( +ts, -ts, 0.0 ), c );
	float s2 = sun_combine_tap( t + float3( -ts, +ts, 0.0 ), c );
	float s3 = sun_combine_tap( t + float3( +ts, +ts, 0.0 ), c );
	return ( s0 + s1 + s2 + s3 ) / 4.0;
}

bool sun_combine_inside( float4 B )
{
	return abs( B.x ) <= 1.0 && abs( B.y ) <= 1.0 && B.z >= 0.0 && B.z <= 1.0;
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
	float c = sun_combine_inside( mul( m_sun_box0, P4 ) ) ? 0.0
		: ( sun_combine_inside( mul( m_sun_box1, P4 ) ) ? 1.0 : 2.0 );
	float4 PS = mul( c == 0.0 ? m_sun_shadow0 : ( c == 1.0 ? m_sun_shadow1 : m_sun_shadow2 ), P4 );
	float s = sun_combine_pcf( PS, c );
	if ( c == 2.0 )
	{
		// Затухание дальнего края (accum_sun_far.ps).
		float2 tc_f = ( PS.xy / PS.w ) - float2( 0.5, 0.5 );
		tc_f *= step( -dot( tc_f, view_shadow_proj.xy ), 0.0 );
		tc_f = abs( tc_f );
		float border = 0.4;
		float fac_x = 1.0 - saturate( ( tc_f.x - border ) / ( 0.5 - border ) );
		float fac_y = 1.0 - saturate( ( tc_f.y - border ) / ( 0.5 - border ) );
		s += ( ( 1.0 - s ) * ( 1.0 - fac_x * fac_y ) );
	}

	return blend( Ldynamic_color * light * s, tc );
}

#endif // SUN_COMBINE_H
