///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016-2021, Intel Corporation
//
// SPDX-License-Identifier: MIT
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
//
// XeGTAO is based on GTAO/GTSO "Jimenez et al. / Practical Real-Time Strategies for Accurate Indirect Occlusion",
// https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf
//
// Implementation:  Filip Strugar (filip.strugar@intel.com), Steve Mccalla <stephen.mccalla@intel.com>
// Version:         1.30
// Details:         https://github.com/GameTechDev/XeGTAO
//
// File changes (yyyy-mm-dd)
// 2026-12-20: LONGSHOT patch #147: XeGTAO.h and XeGTAO.hlsli (GameTechDev/XeGTAO at a5b1686) converted to Vulkan GLSL for
//             Godot's Forward+ renderer, one to one: the reference's names, constants and order are kept so this text reads
//             against it line by line. What is this engine's and no part of the method is marked "the engine's".
//             Not taken here: the bent normals (XE_GTAO_COMPUTE_BENT_NORMALS), the normals made from depth (the engine has
//             the surface's own) and the reference application's debug drawing.
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Global consts that need to be visible from both shader and cpp side (XeGTAO.h)
#define XE_GTAO_DEPTH_MIP_LEVELS 5 // this one is hard-coded to 5 for now

// some constants reduce performance if provided as dynamic values; if these constants are not required to be dynamic and they match default values,
// set XE_GTAO_USE_DEFAULT_CONSTANTS and the code will compile into a more efficient shader
#define XE_GTAO_USE_DEFAULT_CONSTANTS 1
// (the reference never defines this one: its preprocessor reads an undefined name as 0, and GLSL's refuses one)
#define XE_GTAO_DEFAULT_THIN_OBJECT_HEURISTIC 0

#define XE_GTAO_DEFAULT_RADIUS_MULTIPLIER (1.457) // allows us to use different value as compared to ground truth radius to counter inherent screen space biases
#define XE_GTAO_DEFAULT_FALLOFF_RANGE (0.615) // distant samples contribute less
#define XE_GTAO_DEFAULT_SAMPLE_DISTRIBUTION_POWER (2.0) // small crevices more important than big surfaces
#define XE_GTAO_DEFAULT_THIN_OCCLUDER_COMPENSATION (0.0) // the new 'thickness heuristic' approach
#define XE_GTAO_DEFAULT_FINAL_VALUE_POWER (2.2) // modifies the final ambient occlusion value using power function - this allows some of the above heuristics to do different things
#define XE_GTAO_DEFAULT_DEPTH_MIP_SAMPLING_OFFSET (3.30) // main trade-off between performance (memory bandwidth) and quality (temporal stability is the first affected, thin objects next)

// (XeGTAO's own is 1.5: "for packing in UNORM (because raw, pre-denoised occlusion term can overshoot 1 but will later average out
// to 1)". The visibility bitmask's term (LONGSHOT patch #149, xe_gtao_main.glsl) is a share of sectors and cannot overshoot: one)
#define XE_GTAO_OCCLUSION_TERM_SCALE (1.0)

#define XE_GTAO_PI (3.1415926535897932384626433832795)
#define XE_GTAO_PI_HALF (1.5707963267948966192313216916398)

#define saturate(x) clamp(x, 0.0, 1.0)

// struct GTAOConstants (XeGTAO.h), filled by SSEffects::generate_ssao as XeGTAO::GTAOUpdateConstants fills it
layout(push_constant, std430) uniform GTAOConstants {
	ivec2 ViewportSize;
	vec2 ViewportPixelSize; // .zw == 1.0 / ViewportSize.xy

	vec2 DepthUnpackConsts;
	vec2 CameraTanHalfFOV;

	vec2 NDCToViewMul;
	vec2 NDCToViewAdd;

	vec2 NDCToViewMul_x_PixelSize;
	float EffectRadius; // world (viewspace) maximum size of the shadow
	float EffectFalloffRange;

	float RadiusMultiplier;
	uint IsOrthogonal; // the engine's (the reference's Padding0): the camera is orthogonal
	float FinalValuePower;
	float DenoiseBlurBeta;

	float SampleDistributionPower;
	float Thickness; // LONGSHOT patch #149 (the reference's ThinOccluderCompensation, which its default path never read): the visibility bitmask's constant thickness behind a sample, in view-space units
	float DepthMIPSamplingOffset;
	int NoiseIndex; // frameIndex % 64 if using TAA or 0 otherwise
}
consts;

// Inputs are screen XY and viewspace depth, output is viewspace position
vec3 XeGTAO_ComputeViewspacePosition(const vec2 screenPos, const float viewspaceDepth) {
	vec3 ret;
	if (consts.IsOrthogonal != 0u) {
		// the engine's: an orthogonal camera's rays are parallel (SSEffects' own rule before this pass)
		ret.xy = consts.NDCToViewMul * screenPos.xy + consts.NDCToViewAdd;
	} else {
		ret.xy = (consts.NDCToViewMul * screenPos.xy + consts.NDCToViewAdd) * viewspaceDepth;
	}
	ret.z = viewspaceDepth;
	return ret;
}

float XeGTAO_ScreenSpaceToViewSpaceDepth(const float screenDepth) {
	if (consts.IsOrthogonal != 0u) {
		// the engine's: DepthUnpackConsts hold the near and the far plane of an orthogonal camera (ss_effects_downsample.glsl's own text)
		float depth = screenDepth * 2.0 - 1.0;
		return -(depth * (consts.DepthUnpackConsts.y - consts.DepthUnpackConsts.x) - (consts.DepthUnpackConsts.y + consts.DepthUnpackConsts.x)) / 2.0;
	}
	float depthLinearizeMul = consts.DepthUnpackConsts.x;
	float depthLinearizeAdd = consts.DepthUnpackConsts.y;
	// Optimised version of "-cameraClipNear / (cameraClipFar - projDepth * (cameraClipFar - cameraClipNear)) * cameraClipFar"
	return depthLinearizeMul / (depthLinearizeAdd - screenDepth);
}

vec4 XeGTAO_CalculateEdges(const float centerZ, const float leftZ, const float rightZ, const float topZ, const float bottomZ) {
	vec4 edgesLRTB = vec4(leftZ, rightZ, topZ, bottomZ) - centerZ;

	float slopeLR = (edgesLRTB.y - edgesLRTB.x) * 0.5;
	float slopeTB = (edgesLRTB.w - edgesLRTB.z) * 0.5;
	vec4 edgesLRTBSlopeAdjusted = edgesLRTB + vec4(slopeLR, -slopeLR, slopeTB, -slopeTB);
	edgesLRTB = min(abs(edgesLRTB), abs(edgesLRTBSlopeAdjusted));
	return vec4(saturate((1.25 - edgesLRTB / (centerZ * 0.011))));
}

// packing/unpacking for edges; 2 bits per edge mean 4 gradient values (0, 0.33, 0.66, 1) for smoother transitions!
float XeGTAO_PackEdges(vec4 edgesLRTB) {
	// integer version:
	// edgesLRTB = saturate(edgesLRTB) * 2.9.xxxx + 0.5.xxxx;
	// return (((uint)edgesLRTB.x) << 6) + (((uint)edgesLRTB.y) << 4) + (((uint)edgesLRTB.z) << 2) + (((uint)edgesLRTB.w));
	//
	// optimized, should be same as above
	edgesLRTB = round(saturate(edgesLRTB) * 2.9);
	return dot(edgesLRTB, vec4(64.0 / 255.0, 16.0 / 255.0, 4.0 / 255.0, 1.0 / 255.0));
}

vec4 XeGTAO_UnpackEdges(float _packedVal) {
	uint packedVal = uint(_packedVal * 255.5);
	vec4 edgesLRTB;
	edgesLRTB.x = float((packedVal >> 6) & 0x03u) / 3.0; // there's really no need for mask (as it's an 8 bit input) but I'll leave it in so it doesn't cause any trouble in the future
	edgesLRTB.y = float((packedVal >> 4) & 0x03u) / 3.0;
	edgesLRTB.z = float((packedVal >> 2) & 0x03u) / 3.0;
	edgesLRTB.w = float((packedVal >> 0) & 0x03u) / 3.0;

	return saturate(edgesLRTB);
}

// http://h14s.p5r.org/2012/09/0x5f3759df.html, [Drobot2014a] Low Level Optimizations for GCN, https://blog.selfshadow.com/publications/s2016-shading-course/activision/s2016_pbs_activision_occlusion.pdf slide 63
float XeGTAO_FastSqrt(float x) {
	return intBitsToFloat(0x1fbd1df5 + (floatBitsToInt(x) >> 1));
}

// input [-1, 1] and output [0, PI], from https://seblagarde.wordpress.com/2014/12/01/inverse-trigonometric-functions-gpu-optimization-for-amd-gcn-architecture/
float XeGTAO_FastACos(float inX) {
	const float PI = 3.141593;
	const float HALF_PI = 1.570796;
	float x = abs(inX);
	float res = -0.156583 * x + HALF_PI;
	res *= XeGTAO_FastSqrt(1.0 - x);
	return (inX >= 0.0) ? res : PI - res;
}
