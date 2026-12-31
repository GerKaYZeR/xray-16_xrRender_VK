#ifndef DUST_LAYERS_H
#define DUST_LAYERS_H
// Собранные слои пыли внутри combine_1. Доли плиток -- как в particle_bake_put.ps.
uniform sampler2D s_dust;	// плитка 0: непрозрачности четырёх плоскостей по каналам, плитка 1: цвет всех слоёв
uniform float4 bake_z;		// глубина плоскостей
uniform float4 bake_step;	// x -- ширина плитки в атласе
uniform float4 bake_map;	// экран -> плитка 0: масштаб, сдвиг

// Цель хранит low*(1-a) + небо*a. Пыль поверх этого: пыль + (1-пыль.a)*(...). То же одним смешиванием: доля неба a*(1-пыль.a),
// цвет -- остаток, делённый на свою долю.
float4 dust_over( float4 low, float2 tc0, float d )
{
#ifdef USE_SOFT_PARTICLES
	XR_MP float4 x = saturate( ( float4( d - 0.1 ) - bake_z ) * 1.3 );
	XR_MP float4 b = 1.0 - x;
	XR_MP float4 f = mix( 2.0 * x * x, 1.0 - 2.0 * b * b, step( 0.5, x ) );
#else
	XR_MP float4 f = step( bake_z, float4( d ) );
#endif
	float2 tc = tc0 * bake_map.xy + bake_map.zw;
	XR_MP float4 p = textureLod( s_dust, tc, 0.0 );
	tc.x += bake_step.x;
	XR_MP float4 all = textureLod( s_dust, tc, 0.0 );
	// x -- вес цвета (гаснет как f*f), y -- непрозрачность (как f)
	XR_MP float2 r = p.xx * float2( f.x * f.x, f.x );
	r = mix( r, p.yy, float2( f.y * f.y, f.y ) );
	r = mix( r, p.zz, float2( f.z * f.z, f.z ) );
	r = mix( r, p.ww, float2( f.w * f.w, f.w ) );
	XR_MP float3 c = all.rgb * ( r.x / max( all.a, 0.001 ) );
	float keep = 1.0 - r.y;
	float a = low.a * keep;
	float3 rgb = c + saturate( low.rgb ) * ( keep * ( 1.0 - low.a ) );
	return float4( rgb / max( 1.0 - a, 0.001 ), a );
}
#endif
