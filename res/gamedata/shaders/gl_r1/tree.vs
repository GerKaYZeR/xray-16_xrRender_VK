#include "common.h"

struct av 
{
	float4	pos;	// POSITION		// (float,float,float,1)
	float4	nc;	// NORMAL		// (float,float,float,clr)
	float4	misc;	// TEXCOORD0	// (u(Q),v(Q),frac,???)
};

struct vf
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0
#ifdef T_DETAILS
	float2	tcd;	// TEXCOORD1	// detail
	float4	c0;	// COLOR0		// xyz=all lighting, w=dt*
	float4	c1;	// COLOR1		// dt+
#else
	float3	c0;	// COLOR0		// all lighting
#endif
	float	fog;	// FOG
#ifdef R1P
#ifndef T_DETAILS
	float4	norm_w;	// TEXCOORD1	// мировая нормаль (xyz, w=0)
	float4	pos_w;	// TEXCOORD2	// мировая позиция (xyz, w=1)
#else
	float4	norm_w;	// TEXCOORD2	// мировая нормаль (xyz, w=0)
	float4	pos_w;	// TEXCOORD3	// мировая позиция (xyz, w=1)
#endif
	float3	sun;	// TEXCOORD5	// солнечная часть c0 (с учётом его насыщения)
	float4	tan_w;	// TEXCOORD6	// касательная (xyz) + знак TBN (w)
#endif
};

uniform float3x4	m_xform;
uniform float4 		consts;		// 1/quant,1/quant,???,???
#ifdef TREE_WAVE
uniform float4 		wave; 		// cx,cy,cz,tm
uniform float4 		wind; 		// direction2D
#endif
uniform float4		c_bias;		// + color
uniform float4		c_scale;	// * color
uniform float2 		c_sun;		// x=*, y=+

vf _main (av v)
{
	vf 		o;

	// Transform to world coords
	float3 	pos		= mul(m_xform, v.pos);

#ifdef TREE_WAVE
	// Calc waving
	float 	base 	= m_xform[3][1];				// take base height from matrix
	float 	dp		= calc_cyclic(wave.w+dot(pos,wave.xyz));
	float 	H 		= pos.y - base;				// height of vertex (scaled, rotated, etc.)
	float 	frac 	= v.misc.z*consts.x;		// fractional (or rigidity)
	float 	inten 	= H * dp;					// intensity
	float2 	result	= calc_xz_wave(wind.xz*inten, frac);
	float4 	f_pos 	= float4(pos.x+result.x, pos.y, pos.z+result.y, 1.0);
#else
	float4 	f_pos 	= float4(pos,1.0);
#endif

	// Calc fog
	o.fog 			= calc_fogging(f_pos);

	// Calc lighting
	float3 	N 		= mul(m_xform, unpack_normal(v.nc));	// normalize(mul(m_xform, unpack_normal(v.nc)));
	XR_MP float 	L_base 	= v.nc.w;								// base hemisphere
	XR_MP float4 	L_unpack= c_scale*L_base+c_bias;				// unpacked and decompressed
	XR_MP float3 	L_rgb 	= L_unpack.xyz;							// precalculated RGB lighting
	XR_MP float3 	L_hemi 	= v_hemi_wrap(N,0.75)*L_unpack.w;		// hemisphere
	XR_MP float	sun_seen	= L_base*c_sun.x+c_sun.y;
#ifdef R1P
	sun_seen	= r1p_sun_baked(sun_seen, L_unpack.w);
#endif
#ifdef R1_SOC
	XR_MP float3 	L_sun 	= v_sun_wrap(N,0.25f)*sun_seen;	// sun, Тень Чернобыля: с обёрткой
#else
	XR_MP float3 	L_sun 	= v_sun(N)*sun_seen;	// sun
#endif
	// Some alternative sunlight calculating formulas (GSC)
	//float3 	L_sun 	= v_sun_wrap(N,0.25f)*(L_base*c_sun.x+c_sun.y);
	//float3 	L_sun 	= L_sun_color*(0.25f+0.75f*dot(N,-L_sun_dir_w))*(L_base*c_sun.x+c_sun.y);
	//float3 	L_sun 	= L_sun_color*max(0,(1+dot(N,-L_sun_dir_w))/2)*(L_base*c_sun.x+c_sun.y);
	XR_MP float3 	L_final	= L_rgb + L_hemi + L_sun;

	// Final xform, color, tc
	o.hpos			= mul(m_VP, f_pos);
	o.tc0			= (v.misc * consts).xy;
#ifdef T_DETAILS
	o.tcd			= o.tc0*dt_params.xy;				// dt tc
	float2 dt 		= calc_detail(f_pos);			
	o.c0			= float4(L_final,dt.x);			// xyz=all lighting, w=dt*
	o.c1			= float4(dt.y);							// dt+
#else
	o.c0			= L_final;
#endif
#ifdef R1P
	o.sun			= saturate(L_final) - saturate(L_final - L_sun);
	o.norm_w		= float4(normalize(N), 0.0);		// мировая нормаль
	o.pos_w			= f_pos;			// мировая позиция (с учётом колыхания)
	o.tan_w			= r1p_make_tan_auto(N);	// у деревьев нет T/B -- стабильный базис от нормали
#endif

	return o;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_pos;
layout(location = NORMAL)	in vec4	r1_in_nc;
layout(location = TEXCOORD0)	in vec4	r1_in_misc;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
#ifdef T_DETAILS
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = COLOR1)	out vec4	r1_v_COLOR1;
#ifdef R1P
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
layout(location = TEXCOORD3)	out vec4	r1_v_TEXCOORD3;
#endif
#else
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
#ifdef R1P
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
#endif
#endif
#ifdef R1P
layout(location = TEXCOORD5)	out vec4	r1_v_TEXCOORD5;
layout(location = TEXCOORD6)	out vec4	r1_v_TEXCOORD6;
#endif
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
#ifdef T_DETAILS
	r1_v_TEXCOORD1 = r1_pad(o.tcd);
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_COLOR1 = saturate(r1_pad(o.c1));
#ifdef R1P
	r1_v_TEXCOORD2 = r1_pad(o.norm_w);
	r1_v_TEXCOORD3 = r1_pad(o.pos_w);
#endif
#else
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
#ifdef R1P
	r1_v_TEXCOORD1 = r1_pad(o.norm_w);
	r1_v_TEXCOORD2 = r1_pad(o.pos_w);
#endif
#endif
#ifdef R1P
	r1_v_TEXCOORD5 = r1_pad(o.sun);
	r1_v_TEXCOORD6 = r1_pad(o.tan_w);
#endif
	r1_v_FOG = r1_pad(o.fog);
}
#ifdef R1_FL
#include "r1_flashlight.h"
#endif
void main()
{
	av v;
	v.pos = float4(r1_in_pos);
	v.nc = float4(r1_in_nc);
	v.misc = float4(r1_in_misc);
	r1_vs_out(_main(v));
#ifdef R1_FL
	r1_fl_out(float4(mul(m_xform, v.pos), 1.0), normalize(mul(m_xform, unpack_bx2(v.nc))));
#endif
}
