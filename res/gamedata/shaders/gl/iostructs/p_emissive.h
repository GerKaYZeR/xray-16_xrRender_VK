#include "lamp_frame.h"

float4 _main ();

void main()
{
#ifndef LAMP_FRAME_OFF
	// Самосвечение: как лампа с постоянным светом. Точка -- та же, что в карте положений.
	highp float2 tc = gl_FragCoord.xy / float2( textureSize( s_position, 0 ) );
	highp float z = tex2D( s_position, tc ).z;
	LAMP_POINT( float3( z * ( gl_FragCoord.xy * pos_decompression_params.zw - pos_decompression_params.xy ), z ) );
	lamp_out( _main(), tc );
#else
	SV_Target 	= _main ();
#endif
}
