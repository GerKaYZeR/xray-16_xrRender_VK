#include "common.h"

uniform highp float4 		tfactor;

// ---- r1: обёртка gl_r1 (вход -- позиция)
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = FOG)		out vec4	r1_v_FOG;
void main()
{
	gl_Position	= mul			(m_WVP, r1_in_P);	// xform, input in world coords
	r1_v_COLOR0	= saturate(tfactor);
	r1_v_FOG	= vec4(1.0);
}
