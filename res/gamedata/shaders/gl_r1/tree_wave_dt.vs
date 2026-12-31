#include "common.h"

struct av 
{
	float4	pos;	// POSITION	// (float,float,float,1)
	float4	nc;	// NORMAL	// (float,float,float,clr)
	float4	misc;	// TEXCOORD0	// (u(Q),v(Q),frac,???)
};

struct vf
{
	float4	HPOS;	// POSITION
	float2	tc0;	// TEXCOORD0
	float2	tc1;	// TEXCOORD1		// detail
	float4	c0;	// COLOR0		// c0=all lighting
	float4	c1;	// COLOR1		// ps_1_1 read ports
	float	fog;	// FOG
};

uniform float3x4	m_xform;
uniform float4 		consts;		// {1/quant,1/quant,???,???}
uniform float4 		wave; 		// cx,cy,cz,tm
uniform float4 		wind; 		// direction2D
uniform float4		c_bias;		// + color
uniform float4		c_scale;	// * color
uniform float2 		c_sun;		// x=*, y=+

vf _main (av v)
{
	vf 		o;

	// Transform to world coords
	float3 	pos	= mul	(m_xform, v.pos);

	// 
	float 	base 	= m_xform[3][1];			// take base height from matrix
	float 	dp	= calc_cyclic  (wave.w+dot(pos,wave.xyz));
	float 	H 	= pos.y - base;			// height of vertex (scaled, rotated, etc.)
	float 	frac 	= v.misc.z*consts.x;		// fractional (or rigidity)
	float 	inten 	= H * dp;			// intensity
	float2 	result	= calc_xz_wave	(wind.xz*inten, frac);
	float4 	f_pos 	= float4(pos.x+result.x, pos.y, pos.z+result.y, 1.0);

	// Calc fog
	o.fog 		= calc_fogging 	(f_pos);

	// Final xform
	o.HPOS		= mul		(m_VP, f_pos);

	// Lighting
	float3 	N 	= normalize 	(mul (m_xform,  unpack_normal(v.nc)));
	XR_MP float 	L_base 	= v.nc.w;								// base hemisphere
	XR_MP float4 	L_unpack= c_scale*L_base+c_bias;						// unpacked and decompressed
	XR_MP float3 	L_rgb 	= L_unpack.xyz;								// precalculated RGB lighting
	XR_MP float3 	L_hemi 	= v_hemi_wrap(N,.75)* L_unpack.w;					// hemisphere
	XR_MP float3 	L_sun 	= v_sun_wrap (N,.25)* (L_base*c_sun.x+c_sun.y);			// sun
	XR_MP float3 	L_final	= L_rgb + L_hemi + L_sun + L_ambient.rgb;

	// final xform, color, tc
	o.tc0.xy	= (v.misc * consts).xy;
	o.tc1		= o.tc0*dt_params.xy;					// dt tc
	float2	dt 	= calc_detail		(f_pos);			// 
	o.c0		= float4 		(L_final,dt.x);			//
	o.c1		= float4(dt.y);							//

	return o;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_pos;
layout(location = NORMAL)	in vec4	r1_in_nc;
layout(location = TEXCOORD0)	in vec4	r1_in_misc;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = COLOR1)	out vec4	r1_v_COLOR1;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.HPOS;
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
	r1_v_TEXCOORD1 = r1_pad(o.tc1);
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_COLOR1 = saturate(r1_pad(o.c1));
	r1_v_FOG = r1_pad(o.fog);
}
void main()
{
	av v;
	v.pos = float4(r1_in_pos);
	v.nc = float4(r1_in_nc);
	v.misc = float4(r1_in_misc);
	r1_vs_out(_main(v));
}
