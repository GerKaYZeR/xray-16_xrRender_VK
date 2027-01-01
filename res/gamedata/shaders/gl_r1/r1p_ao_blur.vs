#include "common.h"

// Углы цели (0 или 1); строка 0 -- нижняя, как у источника.
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = COLOR0)	in vec4	r1_in_C0;
layout(location = TEXCOORD0)	in vec2	r1_in_T0;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = FOG)		out vec4	r1_v_FOG;
void main()
{
	gl_Position	= float4(r1_in_P.xy * 2.0 - 1.0, 0.0, 1.0);
	r1_v_TEXCOORD0	= r1_pad(r1_in_T0);
	r1_v_FOG	= vec4(1.0);
}
