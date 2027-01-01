#include "common.h"

struct vv
{
	float3	pos0;	// POSITION0
	float3	pos1;	// POSITION1
	float3	n0;	// NORMAL0
	float3	n1;	// NORMAL1
	float2	tc0;	// TEXCOORD0
	float2	tc1;	// TEXCOORD1
	float4	rgbh0;	// TEXCOORD2	// rgb.h
	float4	rgbh1;	// TEXCOORD3	// rgb.h
	float4	sun_af;	// COLOR0	// x=sun_0, y=sun_1, z=alpha, w=factor
};
struct vf
{
	float4	hpos;	// POSITION
 	half2	tc0;	// TEXCOORD0	// base0
 	half2	tc1;	// TEXCOORD1	// base1
 	half2	tc2;	// TEXCOORD2	// hemi0
 	half2	tc3;	// TEXCOORD3	// hemi1
	half4	c;	// COLOR0	// color.alpha
	half4	f;	// COLOR1	// factor
	float	fog;	// FOG
};

#define L_SCALE 	(1.55)
#define L_SUN_HACK 	(.7)
vf _main (vv v)
{
	vf 		o;

	// lerp pos
	float 	factor 	= v.sun_af.w	;
	float4 	pos 	= float4	(lerp(v.pos0,v.pos1,factor),1.0);
	o.hpos 		= mul		(m_VP, pos);				// xform, input in world coords

	// replicate TCs
	o.tc0		= v.tc0;						
	o.tc1		= v.tc1;						
	o.tc2		= v.tc0;
	o.tc3		= v.tc1;

	// calc normal & lighting
	float3 	normal 	= 	normalize	(lerp(v.n0,v.n1,factor));
		normal.y+= 	1.0;
		normal 	= 	normalize 	(normal);
	float4 	rgbh 	= lerp	(v.rgbh0,v.rgbh1,factor)		*L_SCALE;
	XR_MP float 	sun 	= lerp 	(v.sun_af.x, v.sun_af.y, factor)	*L_SCALE;
#ifdef R1P
	sun	= mix(sun, smoothstep(0.12, 0.45, rgbh.w / L_SCALE) * L_SCALE, r1p_sun_path.x);	// r1p_sun_baked
#endif
	float 	sun_c 	= 1.0 + L_SUN_HACK * dot(normal, L_sun_dir_w);		// [1+-delta], normal already inverted

	XR_MP float3 	L_rgb 	= rgbh.rgb;						// precalculated RGB lighting
	XR_MP float3 	L_hemi 	= L_hemi_color.rgb * rgbh.w;				// hemisphere
	XR_MP float3 	L_sun 	= L_sun_color  * sun * sun_c;				// sun
	XR_MP float3 	L_final	= L_rgb + L_hemi + L_sun + L_ambient.rgb;

	o.c		= float4	(L_final,v.sun_af.z);
	o.f 		= float4(factor)	;
	o.fog 		= calc_fogging 	(pos);					// fog, input in world coords

	return o	;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION0)	in vec3	r1_in_pos0;
layout(location = POSITION1)	in vec3	r1_in_pos1;
layout(location = NORMAL0)	in vec3	r1_in_n0;
layout(location = NORMAL1)	in vec3	r1_in_n1;
layout(location = TEXCOORD0)	in vec2	r1_in_tc0;
layout(location = TEXCOORD1)	in vec2	r1_in_tc1;
layout(location = TEXCOORD2)	in vec4	r1_in_rgbh0;
layout(location = TEXCOORD3)	in vec4	r1_in_rgbh1;
layout(location = COLOR0)	in vec4	r1_in_sun_af;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
layout(location = TEXCOORD3)	out vec4	r1_v_TEXCOORD3;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = COLOR1)	out vec4	r1_v_COLOR1;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
	r1_v_TEXCOORD1 = r1_pad(o.tc1);
	r1_v_TEXCOORD2 = r1_pad(o.tc2);
	r1_v_TEXCOORD3 = r1_pad(o.tc3);
	r1_v_COLOR0 = saturate(r1_pad(o.c));
	r1_v_COLOR1 = saturate(r1_pad(o.f));
	r1_v_FOG = r1_pad(o.fog);
}
void main()
{
	vv v;
	v.pos0 = float3(r1_in_pos0);
	v.pos1 = float3(r1_in_pos1);
	v.n0 = float3(r1_in_n0);
	v.n1 = float3(r1_in_n1);
	v.tc0 = float2(r1_in_tc0);
	v.tc1 = float2(r1_in_tc1);
	v.rgbh0 = float4(r1_in_rgbh0);
	v.rgbh1 = float4(r1_in_rgbh1);
	v.sun_af = float4(r1_in_sun_af);
	r1_vs_out(_main(v));
}
