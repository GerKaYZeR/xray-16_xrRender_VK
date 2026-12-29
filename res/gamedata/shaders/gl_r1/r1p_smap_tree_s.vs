#include "common.h"

// Карта теней солнца (renderer_vk_r1p): деревья. Положение вершины считается так же, как в tree.vs,
// включая колыхание (TREE_WAVE), -- иначе тень отставала бы от ветки.

uniform float3x4	m_xform;
uniform float4 		consts;		// 1/quant,1/quant,???,???
#ifdef TREE_WAVE
uniform float4 		wave; 		// cx,cy,cz,tm
uniform float4 		wind; 		// direction2D
#endif

layout(location = POSITION)	in vec4	r1_in_pos;
layout(location = TEXCOORD0)	in vec4	r1_in_misc;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
void main()
{
	float3 	pos	= mul(m_xform, float4(r1_in_pos));
#ifdef TREE_WAVE
	float 	base 	= m_xform[3][1];
	float 	dp	= calc_cyclic(wave.w+dot(pos,wave.xyz));
	float 	H 	= pos.y - base;
	float 	frac 	= r1_in_misc.z*consts.x;
	float 	inten 	= H * dp;
	float2 	result	= calc_xz_wave(wind.xz*inten, frac);
	pos.xz		+= result;
#endif
	gl_Position	= mul(m_VP, float4(pos, 1.0));
	r1_v_TEXCOORD0	= r1_pad((r1_in_misc * consts).xy);
}
