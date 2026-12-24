#include "glc\common.h"

#ifndef XR_GLSL_ES // GLSL ES: gl_Position built in; ANGLE mishandles the redeclared block
out gl_PerVertex { vec4 gl_Position; };
#endif

layout(location = POSITION) in float4 P;

void main ()
{
	gl_Position = mul ( m_WVP, P );
}
