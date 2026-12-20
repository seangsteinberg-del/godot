///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016-2021, Intel Corporation
//
// SPDX-License-Identifier: MIT
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// XeGTAO's second pass (XeGTAO.hlsli XeGTAO_MainPass; vaGTAO.hlsl CSGTAOLow, CSGTAOMedium, CSGTAOHigh, CSGTAOUltra): the
// horizon search of "Algorithm 1" of Jimenez et al. 2016. A version of this text is one quality level: its slices and its
// steps a slice (XE_GTAO_SLICE_COUNT, XE_GTAO_STEPS_PER_SLICE), the reference's own four pairs.
// See xe_gtao_inc.glsl for the source and the conversion's record.
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#[compute]

#version 450

#VERSION_DEFINES

#include "xe_gtao_inc.glsl"

#define XE_GTAO_NUMTHREADS_X 8 // these can be changed
#define XE_GTAO_NUMTHREADS_Y 8 // these can be changed

layout(local_size_x = XE_GTAO_NUMTHREADS_X, local_size_y = XE_GTAO_NUMTHREADS_Y, local_size_z = 1) in;

// g_samplerPointClamp: MIN_MAG_MIP_POINT, clamped
layout(set = 0, binding = 0) uniform sampler2D g_srcWorkingDepth; // viewspace depth with MIPs, output by XeGTAO_PrefilterDepths16x16 and consumed by XeGTAO_MainPass
layout(rgba8, set = 0, binding = 1) uniform restrict readonly image2D g_srcNormalmap; // source normal map (the engine's normal-roughness buffer)
layout(set = 0, binding = 2) uniform usampler2D g_srcHilbertLUT; // hilbert lookup table

layout(r8, set = 1, binding = 0) uniform restrict writeonly image2D g_outWorkingAOTerm; // output AO term
layout(r8, set = 1, binding = 1) uniform restrict writeonly image2D g_outWorkingEdges; // output depth-based edges used by the denoiser

// Engine-specific normal map loader
vec3 LoadNormal(ivec2 pos) {
	// the engine's: the normal-roughness buffer holds the viewspace normal by the scene shader's encode24() (+Y up, the view along -Z);
	// XeGTAO's viewspace looks along +Z
	vec3 normal = normalize(imageLoad(g_srcNormalmap, pos).xyz * 2.0 - 1.0);
	normal.z = -normal.z;
	return normal;
}

// Engine-specific screen & temporal noise loader
vec2 SpatioTemporalNoise(uvec2 pixCoord, uint temporalIndex) { // without TAA, temporalIndex is always 0
	// Hilbert curve driving R2 (see https://www.shadertoy.com/view/3tB3z3)
	uint index = texelFetch(g_srcHilbertLUT, ivec2(pixCoord % 64u), 0).x;
	index += 288u * (temporalIndex % 64u); // why 288? tried out a few and that's the best so far (with XE_HILBERT_LEVEL 6U) - but there's probably better :)
	// R2 sequence - see http://extremelearning.com.au/unreasonable-effectiveness-of-quasirandom-sequences/
	return vec2(fract(0.5 + float(index) * vec2(0.75487766624669276005, 0.5698402909980532659114)));
}

void XeGTAO_OutputWorkingTerm(const ivec2 pixCoord, float visibility) {
	visibility = saturate(visibility / XE_GTAO_OCCLUSION_TERM_SCALE);
	// (the reference stores uint(visibility * 255.0 + 0.5) in an R8_UINT; an R8_UNORM takes the same eight bits by the device's own rounding)
	imageStore(g_outWorkingAOTerm, pixCoord, vec4(visibility));
}

void XeGTAO_MainPass(const ivec2 pixCoord, const float sliceCount, const float stepsPerSlice, const vec2 localNoise, vec3 viewspaceNormal) {
	vec2 normalizedScreenPos = (vec2(pixCoord) + vec2(0.5)) * consts.ViewportPixelSize;

	vec4 valuesUL = textureGather(g_srcWorkingDepth, vec2(pixCoord) * consts.ViewportPixelSize, 0);
	vec4 valuesBR = textureGatherOffset(g_srcWorkingDepth, vec2(pixCoord) * consts.ViewportPixelSize, ivec2(1, 1), 0);

	// viewspace Z at the center
	float viewspaceZ = valuesUL.y; //sourceViewspaceDepth.SampleLevel( depthSampler, normalizedScreenPos, 0 ).x;

	// viewspace Zs left top right bottom
	const float pixLZ = valuesUL.x;
	const float pixTZ = valuesUL.z;
	const float pixRZ = valuesBR.z;
	const float pixBZ = valuesBR.x;

	vec4 edgesLRTB = XeGTAO_CalculateEdges(viewspaceZ, pixLZ, pixRZ, pixTZ, pixBZ);
	imageStore(g_outWorkingEdges, pixCoord, vec4(XeGTAO_PackEdges(edgesLRTB)));

	// Move center pixel slightly towards camera to avoid imprecision artifacts due to depth buffer imprecision; offset depends on depth texture format used
	viewspaceZ *= 0.99920; // this is good for FP16 depth buffer

	const vec3 pixCenterPos = XeGTAO_ComputeViewspacePosition(normalizedScreenPos, viewspaceZ);
	// (the engine's: an orthogonal camera sees every pixel along the one direction)
	const vec3 viewVec = (consts.IsOrthogonal != 0u) ? vec3(0.0, 0.0, -1.0) : normalize(-pixCenterPos);

	// prevents normals that are facing away from the view vector - xeGTAO struggles with extreme cases, but in Vanilla it seems rare so it's disabled by default
	// viewspaceNormal = normalize( viewspaceNormal + max( 0, -dot( viewspaceNormal, viewVec ) ) * viewVec );

#if XE_GTAO_USE_DEFAULT_CONSTANTS != 0
	const float effectRadius = consts.EffectRadius * XE_GTAO_DEFAULT_RADIUS_MULTIPLIER;
	const float sampleDistributionPower = XE_GTAO_DEFAULT_SAMPLE_DISTRIBUTION_POWER;
	const float thinOccluderCompensation = XE_GTAO_DEFAULT_THIN_OCCLUDER_COMPENSATION;
	const float falloffRange = XE_GTAO_DEFAULT_FALLOFF_RANGE * effectRadius;
#else
	const float effectRadius = consts.EffectRadius * consts.RadiusMultiplier;
	const float sampleDistributionPower = consts.SampleDistributionPower;
	const float thinOccluderCompensation = consts.ThinOccluderCompensation;
	const float falloffRange = consts.EffectFalloffRange * effectRadius;
#endif

	const float falloffFrom = effectRadius * (1.0 - consts.EffectFalloffRange);

	// fadeout precompute optimisation
	const float falloffMul = -1.0 / (falloffRange);
	const float falloffAdd = falloffFrom / (falloffRange) + 1.0;

	float visibility = 0.0;

	// see "Algorithm 1" in https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf
	{
		const float noiseSlice = localNoise.x;
		const float noiseSample = localNoise.y;

		// quality settings / tweaks / hacks
		const float pixelTooCloseThreshold = 1.3; // if the offset is under approx pixel size (pixelTooCloseThreshold), push it out to the minimum distance

		// approx viewspace pixel size at pixCoord; approximation of NDCToViewspace( normalizedScreenPos.xy + consts.ViewportPixelSize.xy, pixCenterPos.z ).xy - pixCenterPos.xy;
		// (the engine's: an orthogonal camera's pixel is one size at every depth)
		const vec2 pixelDirRBViewspaceSizeAtCenterZ = (consts.IsOrthogonal != 0u) ? consts.NDCToViewMul_x_PixelSize : vec2(viewspaceZ) * consts.NDCToViewMul_x_PixelSize;

		float screenspaceRadius = effectRadius / pixelDirRBViewspaceSizeAtCenterZ.x;

		// fade out for small screen radii
		visibility += saturate((10.0 - screenspaceRadius) / 100.0) * 0.5;

		// this is the min distance to start sampling from to avoid sampling from the center pixel (no useful data obtained from sampling center pixel)
		const float minS = pixelTooCloseThreshold / screenspaceRadius;

		for (float slice = 0.0; slice < sliceCount; slice++) {
			float sliceK = (slice + noiseSlice) / sliceCount;
			// lines 5, 6 from the paper
			float phi = sliceK * XE_GTAO_PI;
			float cosPhi = cos(phi);
			float sinPhi = sin(phi);
			vec2 omega = vec2(cosPhi, -sinPhi); //lpfloat2 on omega causes issues with big radii

			// convert to screen units (pixels) for later use
			omega *= screenspaceRadius;

			// line 8 from the paper
			const vec3 directionVec = vec3(cosPhi, sinPhi, 0.0);

			// line 9 from the paper
			const vec3 orthoDirectionVec = directionVec - (dot(directionVec, viewVec) * viewVec);

			// line 10 from the paper
			//axisVec is orthogonal to directionVec and viewVec, used to define projectedNormal
			const vec3 axisVec = normalize(cross(orthoDirectionVec, viewVec));

			// alternative line 9 from the paper
			// float3 orthoDirectionVec = cross( viewVec, axisVec );

			// line 11 from the paper
			vec3 projectedNormalVec = viewspaceNormal - axisVec * dot(viewspaceNormal, axisVec);

			// line 13 from the paper
			float signNorm = sign(dot(orthoDirectionVec, projectedNormalVec));

			// line 14 from the paper
			float projectedNormalVecLength = length(projectedNormalVec);
			float cosNorm = saturate(dot(projectedNormalVec, viewVec) / projectedNormalVecLength);

			// line 15 from the paper
			float n = signNorm * XeGTAO_FastACos(cosNorm);

			// this is a lower weight target; not using -1 as in the original paper because it is under horizon, so a 'weight' has different meaning based on the normal
			const float lowHorizonCos0 = cos(n + XE_GTAO_PI_HALF);
			const float lowHorizonCos1 = cos(n - XE_GTAO_PI_HALF);

			// lines 17, 18 from the paper, manually unrolled the 'side' loop
			float horizonCos0 = lowHorizonCos0; //-1;
			float horizonCos1 = lowHorizonCos1; //-1;

			// (the reference's `step`: a built-in function's name in this language)
			for (float sliceStep = 0.0; sliceStep < stepsPerSlice; sliceStep++) {
				// R1 sequence (http://extremelearning.com.au/unreasonable-effectiveness-of-quasirandom-sequences/)
				const float stepBaseNoise = float(slice + sliceStep * stepsPerSlice) * 0.6180339887498948482; // <- this should unroll
				float stepNoise = fract(noiseSample + stepBaseNoise);

				// approx line 20 from the paper, with added noise
				float s = (sliceStep + stepNoise) / (stepsPerSlice); // + (lpfloat2)1e-6f);

				// additional distribution modifier
				s = pow(s, sampleDistributionPower);

				// avoid sampling center pixel
				s += minS;

				// approx lines 21-22 from the paper, unrolled
				vec2 sampleOffset = s * omega;

				float sampleOffsetLength = length(sampleOffset);

				// note: when sampling, using point_point_point or point_point_linear sampler works, but linear_linear_linear will cause unwanted interpolation between neighbouring depth values on the same MIP level!
				const float mipLevel = clamp(log2(sampleOffsetLength) - consts.DepthMIPSamplingOffset, 0.0, float(XE_GTAO_DEPTH_MIP_LEVELS));

				// Snap to pixel center (more correct direction math, avoids artifacts due to sampling pos not matching depth texel center - messes up slope - but adds other
				// artifacts due to them being pushed off the slice). Also use full precision for high res cases.
				sampleOffset = round(sampleOffset) * consts.ViewportPixelSize;

				vec2 sampleScreenPos0 = normalizedScreenPos + sampleOffset;
				float SZ0 = textureLod(g_srcWorkingDepth, sampleScreenPos0, mipLevel).x;
				vec3 samplePos0 = XeGTAO_ComputeViewspacePosition(sampleScreenPos0, SZ0);

				vec2 sampleScreenPos1 = normalizedScreenPos - sampleOffset;
				float SZ1 = textureLod(g_srcWorkingDepth, sampleScreenPos1, mipLevel).x;
				vec3 samplePos1 = XeGTAO_ComputeViewspacePosition(sampleScreenPos1, SZ1);

				vec3 sampleDelta0 = (samplePos0 - pixCenterPos); // using lpfloat for sampleDelta causes precision issues
				vec3 sampleDelta1 = (samplePos1 - pixCenterPos); // using lpfloat for sampleDelta causes precision issues
				float sampleDist0 = length(sampleDelta0);
				float sampleDist1 = length(sampleDelta1);

				// approx lines 23, 24 from the paper, unrolled
				vec3 sampleHorizonVec0 = sampleDelta0 / sampleDist0;
				vec3 sampleHorizonVec1 = sampleDelta1 / sampleDist1;

				// any sample out of radius should be discarded - also use fallof range for smooth transitions; this is a modified idea from "4.3 Implementation details, Bounding the sampling area"
#if XE_GTAO_USE_DEFAULT_CONSTANTS != 0 && XE_GTAO_DEFAULT_THIN_OBJECT_HEURISTIC == 0
				float weight0 = saturate(sampleDist0 * falloffMul + falloffAdd);
				float weight1 = saturate(sampleDist1 * falloffMul + falloffAdd);
#else
				// this is our own thickness heuristic that relies on sooner discarding samples behind the center
				float falloffBase0 = length(vec3(sampleDelta0.x, sampleDelta0.y, sampleDelta0.z * (1.0 + thinOccluderCompensation)));
				float falloffBase1 = length(vec3(sampleDelta1.x, sampleDelta1.y, sampleDelta1.z * (1.0 + thinOccluderCompensation)));
				float weight0 = saturate(falloffBase0 * falloffMul + falloffAdd);
				float weight1 = saturate(falloffBase1 * falloffMul + falloffAdd);
#endif

				// sample horizon cos
				float shc0 = dot(sampleHorizonVec0, viewVec);
				float shc1 = dot(sampleHorizonVec1, viewVec);

				// discard unwanted samples
				shc0 = mix(lowHorizonCos0, shc0, weight0); // this would be more correct but too expensive: cos(lerp( acos(lowHorizonCos0), acos(shc0), weight0 ));
				shc1 = mix(lowHorizonCos1, shc1, weight1); // this would be more correct but too expensive: cos(lerp( acos(lowHorizonCos1), acos(shc1), weight1 ));

				// thickness heuristic - see "4.3 Implementation details, Height-field assumption considerations"
#if 0 // (disabled, not used) this should match the paper
				float newhorizonCos0 = max(horizonCos0, shc0);
				float newhorizonCos1 = max(horizonCos1, shc1);
				horizonCos0 = (horizonCos0 > shc0) ? (mix(newhorizonCos0, shc0, thinOccluderCompensation)) : (newhorizonCos0);
				horizonCos1 = (horizonCos1 > shc1) ? (mix(newhorizonCos1, shc1, thinOccluderCompensation)) : (newhorizonCos1);
#elif 0 // (disabled, not used) this is slightly different from the paper but cheaper and provides very similar results
				horizonCos0 = mix(max(horizonCos0, shc0), shc0, thinOccluderCompensation);
				horizonCos1 = mix(max(horizonCos1, shc1), shc1, thinOccluderCompensation);
#else // this is a version where thicknessHeuristic is completely disabled
				horizonCos0 = max(horizonCos0, shc0);
				horizonCos1 = max(horizonCos1, shc1);
#endif
			}

#if 1 // I can't figure out the slight overdarkening on high slopes, so I'm adding this fudge - in the training set, 0.05 is close (PSNR 21.34) to disabled (PSNR 21.45)
			projectedNormalVecLength = mix(projectedNormalVecLength, 1.0, 0.05);
#endif

			// line ~27, unrolled
			float h0 = -XeGTAO_FastACos(horizonCos1);
			float h1 = XeGTAO_FastACos(horizonCos0);
#if 0 // we can skip clamping for a tiny little bit more performance
			h0 = n + clamp(h0 - n, -XE_GTAO_PI_HALF, XE_GTAO_PI_HALF);
			h1 = n + clamp(h1 - n, -XE_GTAO_PI_HALF, XE_GTAO_PI_HALF);
#endif
			float iarc0 = (cosNorm + 2.0 * h0 * sin(n) - cos(2.0 * h0 - n)) / 4.0;
			float iarc1 = (cosNorm + 2.0 * h1 * sin(n) - cos(2.0 * h1 - n)) / 4.0;
			float localVisibility = projectedNormalVecLength * (iarc0 + iarc1);
			visibility += localVisibility;
		}
		visibility /= sliceCount;
		visibility = pow(visibility, consts.FinalValuePower);
		visibility = max(0.03, visibility); // disallow total occlusion (which wouldn't make any sense anyhow since pixel is visible but also helps with packing bent normals)
	}

	XeGTAO_OutputWorkingTerm(pixCoord, visibility);
}

// Engine-specific entry point for the second pass
void main() {
	const ivec2 pixCoord = ivec2(gl_GlobalInvocationID.xy);
	// the engine's: the dispatch is whole groups, and a thread past the frame's last texel writes nothing
	if (any(greaterThanEqual(pixCoord, consts.ViewportSize))) {
		return;
	}
	// g_samplerPointClamp is a sampler with D3D12_FILTER_MIN_MAG_MIP_POINT filter and D3D12_TEXTURE_ADDRESS_MODE_CLAMP addressing mode
	XeGTAO_MainPass(pixCoord, XE_GTAO_SLICE_COUNT, XE_GTAO_STEPS_PER_SLICE, SpatioTemporalNoise(uvec2(pixCoord), uint(consts.NoiseIndex)), LoadNormal(pixCoord));
}
