#ifndef	DOF_H_INCLUDED
#define	DOF_H_INCLUDED

//#define USE_DOF

#ifndef	USE_DOF

float3	dof(float3 img, float2 center)
{
	return	img;
}

#else	//	USE_DOF

// x - near y - focus z - far w - sky distance
uniform highp float4 dof_params;
uniform highp float3 dof_kernel;	// x,y - resolution pre-scaled z - just kernel size

float DOFFactor(float depth)
{
	float	dist_to_focus	= depth-dof_params.y;
	float 	blur_far	= saturate( dist_to_focus
					/ (dof_params.z-dof_params.y) );
	float 	blur_near	= saturate( dist_to_focus
					/ (dof_params.x-dof_params.y) );
	float 	blur 		= blur_near+blur_far;
	blur*=blur;
	return blur;
}


// poisson. A constant table, not a filled array: the array held a dozen registers and left the GPU 4 threads out of 16.
const float2 DOF_TAPS[12] = float2[12](
	float2(-0.326212, -0.405810), float2(-0.840144, -0.073580), float2(-0.695914,  0.457137), float2(-0.203345,  0.620716),
	float2( 0.962340, -0.194983), float2( 0.473434, -0.480026), float2( 0.519456,  0.767022), float2( 0.185461, -0.893124),
	float2( 0.507431,  0.064425), float2( 0.896420,  0.412458), float2(-0.321940, -0.932615), float2(-0.791559, -0.597710) );

#define MAXCOF		7.0
#define EPSDEPTHDOF	0.0001
float3	dof(float3 img, float2 center)
{
	// Scale tap offsets based on render target size
#ifndef USE_MSAA
	float 	depth		= tex2D(s_position,center).z;
#else
	float 	depth		= texelFetch(s_position, int2( center * pos_decompression_params2.xy ), 0).z;
#endif
	if (depth <= EPSDEPTHDOF)	depth = max(dof_params.w, dof_params.y);
	float	blur 		= DOFFactor(depth);

	//float blur = 1;
	//	const amount of blur: define controlled
	//float2 	scale 	= float2	(0.5 / 1024.0, 0.5 / 768.0) * MAXCOF * blur;
	//	const amount of blur: engine controlled
	float2 	scale 	= float2	(0.5 / 1024.0, 0.5 / 768.0) * (dof_kernel.z * blur);
	//	amount of blur varies according to resolution
	//	but kernel size in pixels is fixed.
	//	float2 	scale 	= dof_kernel.xy * blur;

#ifndef USE_MSAA
	// The blur is far weaker than its price (24 reads for every pixel), so two cheaper cases come first. Same image:
	// r -- how far a tap can land, in pixels; m -- distance from this point to the edge of its texel.
	float2	res	= float2( textureSize( s_image, 0 ) );
	float2	r	= scale*res;
	float	w	= 1.0/(1.0 + 12.0*blur);
	//	1. The sum of all taps cannot move the colour by half of 1/255 (sum of |x| and of |y| of the taps is 6.7 and 5.9).
	if (blur*w*dot( r, float2( 6.8, 6.0 ) ) < 0.5/255.0)	return img;
	//	2. All taps stay inside the texel: their depth is the depth of this pixel, already known. Inside one quadrant they
	//	read the same four texels, so one filtered read at the mean offset stands for all of them.
	float2	m	= 0.5 - abs( fract( center*res ) - 0.5 );
	if (all( lessThan( r*0.97, m ) ))
	{
		float3	near	= textureLod( s_image, center + scale*float2( -0.569964, -0.502429 ), 0.0 ).rgb*4.0;
			near	+= textureLod( s_image, center + scale*float2( -0.449630,  0.538927 ), 0.0 ).rgb*2.0;
			near	+= textureLod( s_image, center + scale*float2(  0.540412, -0.522711 ), 0.0 ).rgb*3.0;
			near	+= textureLod( s_image, center + scale*float2(  0.641102,  0.414635 ), 0.0 ).rgb*3.0;
		return	(img + near*blur)*w;
	}
#endif

	// sample
	XR_MP float3	sum 	= img;
	XR_MP float 	contrib	= 1.0;

	// The check never fires. It ends a block every few taps: otherwise the compiler starts all 24 reads at once and takes
	// registers, hence threads, from the common cheap cases above.
   	for (int i=0; i<12; i++)
	{
		if (i % 3 == 0 && contrib < 0.0)	break;
		float2 	tap 		= center + DOF_TAPS[i]*scale;
#ifndef USE_MSAA
		float 	tap_depth 	= textureLod( s_position, tap, 0.0 ).z;
#else
		float 	tap_depth 	= texelFetch(s_position, int2( tap* pos_decompression_params2.xy ), 0).z;
#endif
		if (tap_depth <= EPSDEPTHDOF)	tap_depth = max(dof_params.w, dof_params.y);
		XR_MP float 	tap_contrib	= DOFFactor(tap_depth);
		sum 		+= textureLod( s_image, tap, 0.0 ).rgb * tap_contrib;
		contrib		+= tap_contrib;
	}

	return 	float3	(sum/contrib);
}

#endif	//	USE_DOF

#endif	//	DOF_H_INCLUDED