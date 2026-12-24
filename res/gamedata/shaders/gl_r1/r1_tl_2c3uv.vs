#include "common.h"

// Экранные вершины TL_2c3uv (пост-обработка R1) (XYZRHW, пиксели): в DX9 их проводил
// фиксированный конвейер (вершинный шейдер "null"), здесь -- этот шейдер.
// Перевод в пространство отсечения -- как у stub_notransform_t GL-набора.

uniform highp float4 	screen_res;		// x-Width,y-Height, zw - 1/resolution

layout(location = POSITION)	in vec4	r1_in_P;
layout(location = COLOR0)	in vec4	r1_in_C0;
layout(location = COLOR1)	in vec4	r1_in_C1;
layout(location = TEXCOORD0)	in vec2	r1_in_T0;
layout(location = TEXCOORD1)	in vec2	r1_in_T1;
layout(location = TEXCOORD2)	in vec2	r1_in_T2;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = COLOR1)	out vec4	r1_v_COLOR1;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
layout(location = FOG)		out vec4	r1_v_FOG;
void main()
{
	float2	P	= r1_in_P.xy + 0.5;
	// Без отражения по y, как stub_notransform_postpr GL-набора: кадр R1 в
	// целях GL лежит перевёрнутым, и CRenderTarget::phase_combine подаёт
	// вершины в порядке r2 для GL (r2_rendertarget_phase_PP.cpp).
	gl_Position	= float4(P.x * screen_res.z * 2.0 - 1.0, P.y * screen_res.w * 2.0 - 1.0, r1_in_P.z, r1_in_P.w);
	r1_v_COLOR0	= r1_in_C0;
	r1_v_COLOR1	= r1_in_C1;
	r1_v_TEXCOORD0	= r1_pad(r1_in_T0);
	r1_v_TEXCOORD1	= r1_pad(r1_in_T1);
	r1_v_TEXCOORD2	= r1_pad(r1_in_T2);
	r1_v_FOG	= vec4(1.0);
}
