#ifndef MATERIAL_LIGHT_H
#define MATERIAL_LIGHT_H

// s_material (128x256x4) as a formula: x = N.L, y = N.H, z = material. The coordinates follow the bumps, so the table misses the
// texture cache on almost every pixel; the powers below are plain multiplications. Same clamping and the same linear steps along y
// as the table has (build_textures); metal (the last layer) still reads the table.
XR_MP float2 material_light( float ln, float hn, float m )
{
	float t	= clamp( m * 4.0 - 0.5, 0.0, 3.0 );
	if ( t > 2.0 )
		return textureLod( s_material, float3( ln, hn, m ), 0.0 ).xy;

	float ld	= saturate( ln * ( 128.0 / 127.0 ) - 0.5 / 127.0 );
	float r		= sqrt( ld );
	float rq	= r * sqrt( r );	// ld^0.75
	float y		= clamp( hn * 256.0 - 0.5, 0.0, 255.0 );
	float k		= fract( y );
	float s		= y * ( 1.0 / 255.0 );
	s *= s; s *= s; s *= s;		// ^8
	float s16	= s * s;
	float p0	= s16 * 0.5 * r;
	float p1	= s16 * s * rq;
	float d2	= ld * ld;
	s = s16 * s16; s *= s; s *= s;	// ^128
	// 3.574 = 1.01^128; the second term is how far the straight step of the table lies above this steep curve
	float p2	= min( s * d2 * d2 * ( 3.57422 + 0.4467 * ( k - k * k ) ), 1.0 );

	float a		= min( t, 1.0 );
	float b		= max( t - 1.0, 0.0 );
	float2 res	= lerp( float2( rq, p0 ), float2( 0.6553 * ld + 0.3467 * rq, p1 ), a );
	return lerp( res, float2( ld, p2 ), b );
}

#endif // MATERIAL_LIGHT_H
