
out vec4 SV_Target;
#ifdef MSAA_OPTIMIZATION
#endif

struct 	v2p
{
	float3 	lightToPos	; // TEXCOORD0;	// light center to plane vector
	float3 	vPos		; // TEXCOORD1;	// position in camera space
	float 	fDensity	; // TEXCOORD2;	// plane density along Z axis
//	float2	tNoise 		; // TEXCOORD3;	// projective noise
};

layout(location = TEXCOORD0)	in float3 	v2p_lightToPos	; // TEXCOORD0;		// light center to plane vector
layout(location = TEXCOORD1)	in float3 	v2p_vPos		; // TEXCOORD1;		// position in camera space
layout(location = TEXCOORD2)	in float 	v2p_fDensity	; // TEXCOORD2;		// plane density along Z axis
//layout(location = TEXCOORD3)	in float2	v2p_tNoise 		; // TEXCOORD3;		// projective noise
#ifdef VULKAN
layout(location = TEXCOORD3)	in float3	v2p_clip0;
layout(location = TEXCOORD4)	in float3	v2p_clip1;
#endif

#ifdef MSAA_OPTIMIZATION
float4 _main ( v2p I, uint iSample );
#else
float4 _main ( v2p I );
#endif

void main()
{
#ifdef VULKAN
	// Отсечение плоскостями света вместо gl_ClipDistance (v_volumetric.h).
	if (any(lessThan(v2p_clip0, float3(0.0))) || any(lessThan(v2p_clip1, float3(0.0))))
		discard;
#endif
	v2p	I;
	I.lightToPos = v2p_lightToPos;
	I.vPos		= v2p_vPos;
	I.fDensity	= v2p_fDensity;
//	I.tNoise	= v2p_tNoise;

#ifdef MSAA_OPTIMIZATION
	SV_Target	= _main ( I, uint(gl_SampleID) );
#else
	SV_Target	= _main ( I );
#endif
}
