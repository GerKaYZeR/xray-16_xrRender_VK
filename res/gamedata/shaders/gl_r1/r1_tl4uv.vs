#include "common.h"

// Экранные вершины FVF::F_TL4uv (XYZRHW, пиксели): в DX9 их проводил
// фиксированный конвейер (вершинный шейдер "null"), здесь -- этот шейдер.
// Перевод в пространство отсечения -- как у stub_notransform_t GL-набора.

uniform highp float4 	screen_res;		// x-Width,y-Height, zw - 1/resolution

layout(location = POSITION)	in vec4	r1_in_P;
layout(location = COLOR0)	in vec4	r1_in_C0;
layout(location = TEXCOORD0)	in vec2	r1_in_T0;
layout(location = TEXCOORD1)	in vec2	r1_in_T1;
layout(location = TEXCOORD2)	in vec2	r1_in_T2;
layout(location = TEXCOORD3)	in vec2	r1_in_T3;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
layout(location = TEXCOORD3)	out vec4	r1_v_TEXCOORD3;
layout(location = FOG)		out vec4	r1_v_FOG;
void main()
{
	float2	P	= r1_in_P.xy + 0.5;
	gl_Position	= float4(P.x * screen_res.z * 2.0 - 1.0, (P.y * screen_res.w * 2.0 - 1.0) * -1.0, r1_in_P.z, r1_in_P.w);
	r1_v_COLOR0	= r1_in_C0;
	r1_v_TEXCOORD0	= r1_pad(r1_in_T0);
	r1_v_TEXCOORD1	= r1_pad(r1_in_T1);
	r1_v_TEXCOORD2	= r1_pad(r1_in_T2);
	r1_v_TEXCOORD3	= r1_pad(r1_in_T3);
	r1_v_FOG	= vec4(1.0);
}
