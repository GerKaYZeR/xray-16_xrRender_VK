#include "common.h"
#include "skin.h"

#ifdef DL_POINT
	#define _out vf_point
#else
	#define _out vf_spot
#endif

_out _main (v_model v)
{
	_out		o;

	float4 	pos 	= v.pos;
	float4  pos_w4 	= float4(mul(m_W,pos),1.0);
	float3 	norm_w 	= normalize(mul(m_W,v.norm));

	o.hpos 			= mul(m_WVP, pos);						// xform, input in world coords
	o.tc0			= v.tc.xy;								// copy tc
#ifdef DL_POINT
	o.color			= calc_point(o.tc1,o.tc2,pos_w4,norm_w);
#else
	o.color			= calc_spot(o.tc1,o.tc2,pos_w4,norm_w);
#endif

#ifdef DL_DETAILS
	o.tcd			= o.tc0*dt_params.xy;
#endif

#ifdef R1P
	o.pos_w		= float4(pos_w4.xyz, 1.0);	// мировая позиция
	o.norm_w	= float4(norm_w, 0.0);		// мировая нормаль
	o.tan_w		= r1p_make_tan(mul(m_W, v.T), mul(m_W, v.B), norm_w);
#endif

	return o;
}

/////////////////////////////////////////////////////////////////////////
#define SKIN_VF _out

// ---- r1: выходы (обёртка gl_r1)
#include "r1_dynlight_io.h"

#include "skin_main.h"