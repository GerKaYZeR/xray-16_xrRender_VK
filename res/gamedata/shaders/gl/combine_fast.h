#ifndef COMBINE_FAST_H
#define COMBINE_FAST_H

// combine_1 with the sun inside: lighting rewritten around shared terms (PLAN 16.2, 23.12). Same formulas as hmodel.h, lmodel.h
// (plight_infinity) and sun_combine.h, but every length, dot product and reflection is computed once per pixel:
//	V  = -normalize(P), nv = dot(N, V), ln = dot(N, L), lv = dot(L, V)
//	hspec = 0.5 + 0.5*dot(reflect(v, n), v) = 1 - nv*nv		(m_v2w is a rotation)
//	dot(H, N), H = normalize(L + V)  = (ln + nv) / sqrt(2 + 2*lv)
// Checked against the old shader pixel by pixel: android/tools/shadercmp.

struct combine_terms
{
	float3	V;	// to the eye
	float	nv;
	float	dist;	// |P|
};

// gbuffer_load_data() without the colour: it is read later.
gbuffer_data combine_load( float2 tc, float4 pos2d )
{
	gbuffer_data gbd;
	float4 P	= tex2D( s_position, tc );
	gbd.P		= float3( P.z * ( pos2d.xy * pos_decompression_params.zw - pos_decompression_params.xy ), P.z );
	gbd.N		= gbuf_unpack_normal( P.xy );
	gbd.mtl		= gbuf_unpack_mtl( P.w );
	gbd.hemi	= gbuf_unpack_hemi( P.w );
	gbd.C		= float3( 0.0 );
	gbd.gloss	= 0.0;
	return gbd;
}

float3 combine_eye( float4 pos2d )
{
	float3 r = float3( pos2d.xy * pos_decompression_params.zw - pos_decompression_params.xy, 1.0 );
	return r * -inversesqrt( dot( r, r ) );
}

combine_terms combine_prepare( float3 P, float3 N )
{
	combine_terms t;
	float d2	= dot( P, P );
	float inv	= inversesqrt( d2 );
	t.V		= P * -inv;
	t.nv		= dot( N, t.V );
	t.dist		= d2 * inv;
	return t;
}

void hmodel_fast( out XR_MP float3 hdiffuse, out XR_MP float3 hspecular, float m, float h, XR_MP float s, float3 N, combine_terms t )
{
	float3	nw	= mul( m_v2w, N );
	XR_MP float2	light	= material_light( h, 1.0 - t.nv * t.nv, m );

	XR_MP float3	e0	= textureLod( env_s0, nw, 0.0 ).rgb;
	if ( ( xr_env_one & 256u ) == 0u )
		e0	= lerp( e0, textureLod( env_s1, nw, 0.0 ).rgb, env_color.w );
	XR_MP float3	env	= env_color.xyz * e0;
	hdiffuse	= env * env * light.x + L_ambient.rgb;

	hspecular	= float3( 0.0 );
	XR_MP float	k	= light.y * s;
	// No branch on k: the extra registers it takes cut the number of parallel threads (6 instead of 8 on Adreno 610).
	{
		float3	r	= ( 2.0 * t.nv ) * nw - mul( m_v2w, t.V );
		r.y	= r.y * 2.0 - 1.0;	// fake remapping
		XR_MP float3	s0	= textureLod( env_s0, r, 0.0 ).rgb;
		if ( ( xr_env_one & 256u ) == 0u )
			s0	= lerp( s0, textureLod( env_s1, r, 0.0 ).rgb, env_color.w );
		XR_MP float3	es	= env_color.xyz * s0;
		hspecular	= es * es * k;
	}
}

#ifdef SUN_IN_COMBINE
bool sun_box( float3 t, float2 z )	// = sun_combine_inside()
{
	float2 a = abs( t.xy - 0.5 );
	return max( a.x, a.y ) <= 0.5 && clamp( t.z, z.x, z.y ) == t.z;
}

XR_MP float4 sun_combine_fast( gbuffer_data gbd, combine_terms t )
{
	float ln	= -dot( Ldynamic_dir.xyz, gbd.N );
	// Mask (accum_sun_mask.ps), see sun_combine().
	if ( sun_combine_params.x == 0.0 || gbd.hemi * ln * -sun_combine_params.y < 0.1 / 255.0 )
		return float4( 0.0 );

	float lv	= -dot( Ldynamic_dir.xyz, t.V );
	float hn	= ( ln + t.nv ) * inversesqrt( max( 2.0 + 2.0 * lv, 1e-6 ) );
#ifdef USE_R2_STATIC_SUN
	float m		= xmaterial;
#else
	float m		= gbd.mtl;
#endif
	float4 P	= float4( gbd.P + gbd.N * 0.015, 1.0 );
	float c		= 0.0;
	float3 s	= mul( m_sun_shadow0, P ).xyz;
	if ( !sun_box( s, sun_combine_z.xy ) )
	{
		c = 1.0;
		s = mul( m_sun_shadow1, P ).xyz;
		if ( !sun_box( s, sun_combine_z.zw ) )
		{
			c = 2.0;
			s = mul( m_sun_shadow2, P ).xyz;
		}
	}
	XR_MP float lit = sun_combine_pcf( s, c );
	if ( c == 2.0 )
	{
		float2 tc_f = s.xy - 0.5;
		if ( dot( tc_f, view_shadow_proj.xy ) >= 0.0 )
		{
			XR_MP float2 fac = saturate( 5.0 - 10.0 * abs( tc_f ) );
			lit = 1.0 - fac.x * fac.y * ( 1.0 - lit );
		}
	}
	// After the shadow: fewer registers live while it is filtered.
	XR_MP float2 light	= material_light( ln, hn, m );
	return Ldynamic_color * light.xxxy * lit;
}
#endif

#endif // COMBINE_FAST_H
