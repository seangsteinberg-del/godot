///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016-2021, Intel Corporation
//
// SPDX-License-Identifier: MIT
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// XeGTAO's first pass (XeGTAO.hlsli XeGTAO_PrefilterDepths16x16; vaGTAO.hlsl CSPrefilterDepths16x16): the depth buffer
// converted to viewspace and its MIP chain made. See xe_gtao_inc.glsl for the source and the conversion's record.
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#[compute]

#version 450

#VERSION_DEFINES

#include "xe_gtao_inc.glsl"

// <- hard coded to 8x8; each thread computes 2x2 blocks so processing 16x16 block: Dispatch needs to be called with (width + 16-1) / 16, (height + 16-1) / 16
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D g_srcRawDepth; // source depth buffer data (the engine's own: reversed, unpacked by DepthUnpackConsts)

// output viewspace depth MIP (these are views into g_srcWorkingDepth MIP levels)
layout(r16f, set = 1, binding = 0) uniform restrict writeonly image2D g_outWorkingDepthMIP0;
layout(r16f, set = 1, binding = 1) uniform restrict writeonly image2D g_outWorkingDepthMIP1;
layout(r16f, set = 1, binding = 2) uniform restrict writeonly image2D g_outWorkingDepthMIP2;
layout(r16f, set = 1, binding = 3) uniform restrict writeonly image2D g_outWorkingDepthMIP3;
layout(r16f, set = 1, binding = 4) uniform restrict writeonly image2D g_outWorkingDepthMIP4;

// the engine's: a write past a level's last texel is dropped (Direct3D drops it by its own rule; Vulkan does not promise to)
#define XE_GTAO_STORE(m_image, m_coord, m_value) if (all(lessThan(m_coord, imageSize(m_image)))) { imageStore(m_image, m_coord, vec4(m_value)); }

// weighted average depth filter
float XeGTAO_DepthMIPFilter(float depth0, float depth1, float depth2, float depth3) {
	float maxDepth = max(max(depth0, depth1), max(depth2, depth3));

	const float depthRangeScaleFactor = 0.75; // found empirically :)
#if XE_GTAO_USE_DEFAULT_CONSTANTS != 0
	const float effectRadius = depthRangeScaleFactor * consts.EffectRadius * XE_GTAO_DEFAULT_RADIUS_MULTIPLIER;
	const float falloffRange = XE_GTAO_DEFAULT_FALLOFF_RANGE * effectRadius;
#else
	const float effectRadius = depthRangeScaleFactor * consts.EffectRadius * consts.RadiusMultiplier;
	const float falloffRange = consts.EffectFalloffRange * effectRadius;
#endif
	const float falloffFrom = effectRadius * (1.0 - consts.EffectFalloffRange);
	// fadeout precompute optimisation
	const float falloffMul = -1.0 / (falloffRange);
	const float falloffAdd = falloffFrom / (falloffRange) + 1.0;

	float weight0 = saturate((maxDepth - depth0) * falloffMul + falloffAdd);
	float weight1 = saturate((maxDepth - depth1) * falloffMul + falloffAdd);
	float weight2 = saturate((maxDepth - depth2) * falloffMul + falloffAdd);
	float weight3 = saturate((maxDepth - depth3) * falloffMul + falloffAdd);

	float weightSum = weight0 + weight1 + weight2 + weight3;
	return (weight0 * depth0 + weight1 * depth1 + weight2 * depth2 + weight3 * depth3) / weightSum;
}

// This is also a good place to do non-linear depth conversion for cases where one wants the 'radius' (effectively the threshold between near-field and far-field GI),
// is required to be non-linear (i.e. very large outdoors environments).
float XeGTAO_ClampDepth(float depth) {
	// (the working depths are 16-bit floats, the reference's default)
	return clamp(depth, 0.0, 65504.0);
}

shared float g_scratchDepths[8][8];

void main() {
	const uvec2 dispatchThreadID = gl_GlobalInvocationID.xy;
	const uvec2 groupThreadID = gl_LocalInvocationID.xy;

	// MIP 0
	const ivec2 baseCoord = ivec2(dispatchThreadID);
	const ivec2 pixCoord = baseCoord * 2;
	vec4 depths4 = textureGatherOffset(g_srcRawDepth, vec2(pixCoord) * consts.ViewportPixelSize, ivec2(1, 1), 0);
	float depth0 = XeGTAO_ClampDepth(XeGTAO_ScreenSpaceToViewSpaceDepth(depths4.w));
	float depth1 = XeGTAO_ClampDepth(XeGTAO_ScreenSpaceToViewSpaceDepth(depths4.z));
	float depth2 = XeGTAO_ClampDepth(XeGTAO_ScreenSpaceToViewSpaceDepth(depths4.x));
	float depth3 = XeGTAO_ClampDepth(XeGTAO_ScreenSpaceToViewSpaceDepth(depths4.y));
	XE_GTAO_STORE(g_outWorkingDepthMIP0, pixCoord + ivec2(0, 0), depth0);
	XE_GTAO_STORE(g_outWorkingDepthMIP0, pixCoord + ivec2(1, 0), depth1);
	XE_GTAO_STORE(g_outWorkingDepthMIP0, pixCoord + ivec2(0, 1), depth2);
	XE_GTAO_STORE(g_outWorkingDepthMIP0, pixCoord + ivec2(1, 1), depth3);

	// MIP 1
	float dm1 = XeGTAO_DepthMIPFilter(depth0, depth1, depth2, depth3);
	XE_GTAO_STORE(g_outWorkingDepthMIP1, baseCoord, dm1);
	g_scratchDepths[groupThreadID.x][groupThreadID.y] = dm1;

	memoryBarrierShared();
	barrier();

	// MIP 2
	if (all(equal(groupThreadID.xy % uvec2(2), uvec2(0)))) {
		float inTL = g_scratchDepths[groupThreadID.x + 0][groupThreadID.y + 0];
		float inTR = g_scratchDepths[groupThreadID.x + 1][groupThreadID.y + 0];
		float inBL = g_scratchDepths[groupThreadID.x + 0][groupThreadID.y + 1];
		float inBR = g_scratchDepths[groupThreadID.x + 1][groupThreadID.y + 1];

		float dm2 = XeGTAO_DepthMIPFilter(inTL, inTR, inBL, inBR);
		XE_GTAO_STORE(g_outWorkingDepthMIP2, baseCoord / 2, dm2);
		g_scratchDepths[groupThreadID.x][groupThreadID.y] = dm2;
	}

	memoryBarrierShared();
	barrier();

	// MIP 3
	if (all(equal(groupThreadID.xy % uvec2(4), uvec2(0)))) {
		float inTL = g_scratchDepths[groupThreadID.x + 0][groupThreadID.y + 0];
		float inTR = g_scratchDepths[groupThreadID.x + 2][groupThreadID.y + 0];
		float inBL = g_scratchDepths[groupThreadID.x + 0][groupThreadID.y + 2];
		float inBR = g_scratchDepths[groupThreadID.x + 2][groupThreadID.y + 2];

		float dm3 = XeGTAO_DepthMIPFilter(inTL, inTR, inBL, inBR);
		XE_GTAO_STORE(g_outWorkingDepthMIP3, baseCoord / 4, dm3);
		g_scratchDepths[groupThreadID.x][groupThreadID.y] = dm3;
	}

	memoryBarrierShared();
	barrier();

	// MIP 4
	if (all(equal(groupThreadID.xy % uvec2(8), uvec2(0)))) {
		float inTL = g_scratchDepths[groupThreadID.x + 0][groupThreadID.y + 0];
		float inTR = g_scratchDepths[groupThreadID.x + 4][groupThreadID.y + 0];
		float inBL = g_scratchDepths[groupThreadID.x + 0][groupThreadID.y + 4];
		float inBR = g_scratchDepths[groupThreadID.x + 4][groupThreadID.y + 4];

		float dm4 = XeGTAO_DepthMIPFilter(inTL, inTR, inBL, inBR);
		XE_GTAO_STORE(g_outWorkingDepthMIP4, baseCoord / 8, dm4);
		//g_scratchDepths[ groupThreadID.x ][ groupThreadID.y ] = dm4;
	}
}
