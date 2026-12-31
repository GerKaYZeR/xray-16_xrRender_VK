#ifndef LAMP_FRAME_H
#define LAMP_FRAME_H
// Свет ламп сразу в кадр, поверх combine_1. В combine_1 свет L входит линейно: C = D.rgb*L.rgb + D.a*L.a + (без L), дальше туман и
// доля неба, поэтому вклад лампы прибавляется отдельно, и буфера света между проходами нет.
// Константа 202 (задаёт движок): 0 -- старый путь, пишется L; 2048 -- в кадр; 4096 -- вместе с собранными слоями пыли.
#if defined(VULKAN) && !defined(USE_MSAA)
// 8192 -- точка, до которой свет не доходит, выходит до чтения тени и цвета.
layout(constant_id = 202) const uint xr_lamp_frame = 0u;
#define LAMP_DARK(l) ( ( xr_lamp_frame & 8192u ) != 0u && max( (l).x, (l).w ) <= 0.0 )
layout(location = 0) out vec4 SV_Target;
layout(location = 1) out vec4 SV_Target_high;
highp float xr_lamp_dist = 0.0;	// расстояние до точки
highp float xr_lamp_z = 0.0;	// её глубина
#define LAMP_POINT(p) { xr_lamp_dist = length( p ); xr_lamp_z = (p).z; }

#ifdef LAMP_DUST
uniform sampler2D s_dust;	// см. dust_layers.h: непрозрачности плоскостей по каналам
uniform float4 bake_z;
uniform float4 bake_map;
XR_MP float lamp_dust( float2 tc0, float d )
{
#ifdef USE_SOFT_PARTICLES
	XR_MP float4 x = saturate( ( float4( d - 0.1 ) - bake_z ) * 1.3 );
	XR_MP float4 b = 1.0 - x;
	XR_MP float4 f = mix( 2.0 * x * x, 1.0 - 2.0 * b * b, step( 0.5, x ) );
#else
	XR_MP float4 f = step( bake_z, float4( d ) );
#endif
	XR_MP float4 p = textureLod( s_dust, tc0 * bake_map.xy + bake_map.zw, 0.0 );
	XR_MP float a = p.x * f.x;
	a = mix( a, p.y, f.y );
	a = mix( a, p.z, f.z );
	return mix( a, p.w, f.w );
}
#endif

void lamp_out( float4 L, float2 tc )
{
	if ( ( xr_lamp_frame & 2048u ) == 0u )
	{
		SV_Target = L;
		SV_Target_high = float4( 0.0 );
		return;
	}
	if ( LAMP_DARK( L ) )
	{
		SV_Target = float4( 0.0 );
		SV_Target_high = float4( 0.0 );
		return;
	}
	XR_MP float4 D = tex2D( s_diffuse, tc );
	float fog = saturate( xr_lamp_dist * fog_params.w + fog_params.x );
	float3 c = ( D.rgb * L.rgb + D.www * L.www ) * ( 1.0 - fog );
	float keep = 1.0 - fog * fog;
	SV_Target_high = float4( c * ( keep / def_hdr ), 0.0 );
	c = min( c, 1.0 ) * keep;	// ярче белого -- обрезка до смешивания с небом и пылью, как в combine_1
#ifdef LAMP_DUST
	if ( ( xr_lamp_frame & 4096u ) != 0u )
		c *= 1.0 - lamp_dust( tc, xr_lamp_z );
#endif
	SV_Target = float4( c, 0.0 );
}
#else
#define LAMP_FRAME_OFF
#define LAMP_DARK(l) false
#define LAMP_POINT(p)
out vec4 SV_Target;
#endif
#endif
