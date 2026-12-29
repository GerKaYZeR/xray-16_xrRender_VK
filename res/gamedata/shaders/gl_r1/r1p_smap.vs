#include "common.h"

// Карта теней солнца (renderer_vk_r1p): статика уровня в мировых координатах. Из раскладок v_lmap и v_vert
// нужны только общие для них поля, поэтому шейдер один на обе.

layout(location = POSITION)	in vec4	r1_in_P;
layout(location = TANGENT)	in vec4	r1_in_T;
layout(location = BINORMAL)	in vec4	r1_in_B;
layout(location = TEXCOORD0)	in vec2	r1_in_uv0;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
void main()
{
	gl_Position	= mul(m_VP, float4(r1_in_P.xyz, 1.0));
	r1_v_TEXCOORD0	= r1_pad(unpack_tc_base(r1_in_uv0, r1_in_T.w, r1_in_B.w));
}
