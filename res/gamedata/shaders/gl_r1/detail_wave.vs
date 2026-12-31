#define R1_GRASS
#include "common.h"

struct vf
{
	float4	hpos;	// POSITION
	float4	C;	// COLOR0
	float2	tc;	// TEXCOORD0
	float	fog;	// FOG
};

uniform float4 consts; // {1/quant,1/quant,diffusescale,ambient}
uniform float4 wave; 	// cx,cy,cz,tm
uniform float4 dir2D; 
// 61 blades of 4 vectors each -- the engine's batch (DetailManager_VS, 256
// registers). It was 200: DX9 let reads past the declared array fall into the
// next registers, GLSL/SPIR-V reads zeros there, so blades 51-61 of a batch
// vanished or came out black.
uniform float4 array[61*4] ;

vf _main (v_detail v)
{
	vf 		o;

	// index
	int 	i 	= int(v.misc.w);
	float4  m0 	= array[i+0];
	float4  m1 	= array[i+1];
	float4  m2 	= array[i+2];
	float4  c0 	= array[i+3];

	// Transform to world coords
	float4 	pos;
 	pos.x 		= dot(m0, v.pos);
 	pos.y 		= dot(m1, v.pos);
 	pos.z 		= dot(m2, v.pos);
	pos.w 		= 1.0;

	// 
	float base 	= m1.w;
	float dp	= calc_cyclic(dot(pos,wave));
	float H 	= pos.y - base;			// height of vertex (scaled)
	float frac 	= v.misc.z*consts.x;	// fractional
	float inten = H * dp;
	float2 result = calc_xz_wave(dir2D.xz*inten,frac);
	pos			= float4(pos.x+result.x, pos.y, pos.z+result.y, 1.0);
	
	// Calc fog
	o.fog 		= calc_fogging(pos);

	// Fake lighting
	float dpc 	= max(0.0, dp);
	o.C			= c0 * (consts.w+consts.z*dpc*frac);
	o.C.rgb		+= r1_grass_light(pos.xyz);

	// final xform, color, tc
	o.hpos		= mul(m_WVP,pos);
	o.tc.xy		= (v.misc * consts).xy;

	return o;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_pos;
layout(location = TEXCOORD0)	in vec4	r1_in_misc;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_COLOR0 = saturate(r1_pad(o.C));
	r1_v_TEXCOORD0 = r1_pad(o.tc);
	r1_v_FOG = r1_pad(o.fog);
}
void main()
{
	v_detail v;
	v.pos = float4(r1_in_pos);
	v.misc = float4(r1_in_misc);
	r1_vs_out(_main(v));
}
