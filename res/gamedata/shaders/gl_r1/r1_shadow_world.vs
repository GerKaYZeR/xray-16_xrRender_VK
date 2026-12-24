#include "common.h"

// Тени персонажей на мир (CLightShadows::render): треугольники уровня в
// мировых координатах, FVF::F_LIT. В DX9 их проводил фиксированный конвейер
// (блендер CBlender_ShWorld без шейдеров), здесь -- этот шейдер.

layout(location = POSITION)	in vec4	r1_in_P;
layout(location = COLOR0)	in vec4	r1_in_C0;
layout(location = TEXCOORD0)	in vec2	r1_in_T0;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
void main()
{
	gl_Position	= mul(m_WVP, float4(r1_in_P.xyz, 1.0));
	r1_v_COLOR0	= r1_in_C0;
	r1_v_TEXCOORD0	= r1_pad(r1_in_T0);
}
