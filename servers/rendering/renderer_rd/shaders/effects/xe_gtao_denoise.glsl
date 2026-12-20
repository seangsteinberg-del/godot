///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016-2021, Intel Corporation
//
// SPDX-License-Identifier: MIT
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// XeGTAO's third pass (XeGTAO.hlsli XeGTAO_Denoise; vaGTAO.hlsl CSDenoisePass, CSDenoiseLastPass): the edge-aware spatial
// filter. The version with XE_GTAO_FINAL_APPLY is the last pass, which writes the term the scene reads.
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
layout(set = 0, binding = 0) uniform sampler2D g_srcWorkingAOTerm; // coming from previous pass
layout(set = 0, binding = 1) uniform sampler2D g_srcWorkingEdges; // coming from previous pass

layout(r8, set = 1, binding = 0) uniform restrict writeonly image2D g_outFinalAOTerm; // final AO term - just 'visibility'

#define AOTermType float // .x is visibility term

void XeGTAO_AddSample(AOTermType ssaoValue, float edgeValue, inout AOTermType sum, inout float sumWeight) {
	float weight = edgeValue;

	sum += (weight * ssaoValue);
	sumWeight += weight;
}

void XeGTAO_Output(ivec2 pixCoord, AOTermType outputValue, const bool finalApply) {
	outputValue *= (finalApply) ? (XE_GTAO_OCCLUSION_TERM_SCALE) : (1.0);
	// (the reference stores uint(outputValue * 255.0 + 0.5) in an R8_UINT; an R8_UNORM takes the same eight bits by the device's own rounding)
	// the engine's: a pair's second pixel past the frame's last column writes nothing
	if (all(lessThan(pixCoord, consts.ViewportSize))) {
		imageStore(g_outFinalAOTerm, pixCoord, vec4(outputValue));
	}
}

void XeGTAO_DecodeGatherPartial(const vec4 packedValue, out AOTermType outDecoded[4]) {
	// (the reference divides an R8_UINT's four values by 255; an R8_UNORM's gather hands them divided)
	for (int i = 0; i < 4; i++) {
		outDecoded[i] = packedValue[i];
	}
}

void XeGTAO_Denoise(const ivec2 pixCoordBase, const bool finalApply) {
	const float blurAmount = (finalApply) ? (consts.DenoiseBlurBeta) : (consts.DenoiseBlurBeta / 5.0);
	const float diagWeight = 0.85 * 0.5;

	AOTermType aoTerm[2]; // pixel pixCoordBase and pixel pixCoordBase + int2( 1, 0 )
	vec4 edgesC_LRTB[2];
	float weightTL[2];
	float weightTR[2];
	float weightBL[2];
	float weightBR[2];

	// gather edge and visibility quads, used later
	const vec2 gatherCenter = vec2(pixCoordBase.x, pixCoordBase.y) * consts.ViewportPixelSize;
	vec4 edgesQ0 = textureGatherOffset(g_srcWorkingEdges, gatherCenter, ivec2(0, 0), 0);
	vec4 edgesQ1 = textureGatherOffset(g_srcWorkingEdges, gatherCenter, ivec2(2, 0), 0);
	vec4 edgesQ2 = textureGatherOffset(g_srcWorkingEdges, gatherCenter, ivec2(1, 2), 0);

	AOTermType visQ0[4];
	XeGTAO_DecodeGatherPartial(textureGatherOffset(g_srcWorkingAOTerm, gatherCenter, ivec2(0, 0), 0), visQ0);
	AOTermType visQ1[4];
	XeGTAO_DecodeGatherPartial(textureGatherOffset(g_srcWorkingAOTerm, gatherCenter, ivec2(2, 0), 0), visQ1);
	AOTermType visQ2[4];
	XeGTAO_DecodeGatherPartial(textureGatherOffset(g_srcWorkingAOTerm, gatherCenter, ivec2(0, 2), 0), visQ2);
	AOTermType visQ3[4];
	XeGTAO_DecodeGatherPartial(textureGatherOffset(g_srcWorkingAOTerm, gatherCenter, ivec2(2, 2), 0), visQ3);

	for (int side = 0; side < 2; side++) {
		const ivec2 pixCoord = ivec2(pixCoordBase.x + side, pixCoordBase.y);

		vec4 edgesL_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ0.x) : (edgesQ0.y));
		vec4 edgesT_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ0.z) : (edgesQ1.w));
		vec4 edgesR_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ1.x) : (edgesQ1.y));
		vec4 edgesB_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ2.w) : (edgesQ2.z));

		edgesC_LRTB[side] = XeGTAO_UnpackEdges((side == 0) ? (edgesQ0.y) : (edgesQ1.x));

		// Edges aren't perfectly symmetrical: edge detection algorithm does not guarantee that a left edge on the right pixel will match the right edge on the left pixel (although
		// they will match in majority of cases). This line further enforces the symmetricity, creating a slightly sharper blur. Works real nice with TAA.
		edgesC_LRTB[side] *= vec4(edgesL_LRTB.y, edgesR_LRTB.x, edgesT_LRTB.w, edgesB_LRTB.z);

#if 1 // this allows some small amount of AO leaking from neighbours if there are 3 or 4 edges; this reduces both spatial and temporal aliasing
		const float leak_threshold = 2.5;
		const float leak_strength = 0.5;
		float edginess = (saturate(4.0 - leak_threshold - dot(edgesC_LRTB[side], vec4(1.0))) / (4.0 - leak_threshold)) * leak_strength;
		edgesC_LRTB[side] = saturate(edgesC_LRTB[side] + edginess);
#endif

		// for diagonals; used by first and second pass
		weightTL[side] = diagWeight * (edgesC_LRTB[side].x * edgesL_LRTB.z + edgesC_LRTB[side].z * edgesT_LRTB.x);
		weightTR[side] = diagWeight * (edgesC_LRTB[side].z * edgesT_LRTB.y + edgesC_LRTB[side].y * edgesR_LRTB.z);
		weightBL[side] = diagWeight * (edgesC_LRTB[side].w * edgesB_LRTB.x + edgesC_LRTB[side].x * edgesL_LRTB.w);
		weightBR[side] = diagWeight * (edgesC_LRTB[side].y * edgesR_LRTB.w + edgesC_LRTB[side].w * edgesB_LRTB.y);

		// first pass
		AOTermType ssaoValue = (side == 0) ? (visQ0[1]) : (visQ1[0]);
		AOTermType ssaoValueL = (side == 0) ? (visQ0[0]) : (visQ0[1]);
		AOTermType ssaoValueT = (side == 0) ? (visQ0[2]) : (visQ1[3]);
		AOTermType ssaoValueR = (side == 0) ? (visQ1[0]) : (visQ1[1]);
		AOTermType ssaoValueB = (side == 0) ? (visQ2[2]) : (visQ3[3]);
		AOTermType ssaoValueTL = (side == 0) ? (visQ0[3]) : (visQ0[2]);
		AOTermType ssaoValueBR = (side == 0) ? (visQ3[3]) : (visQ3[2]);
		AOTermType ssaoValueTR = (side == 0) ? (visQ1[3]) : (visQ1[2]);
		AOTermType ssaoValueBL = (side == 0) ? (visQ2[3]) : (visQ2[2]);

		float sumWeight = blurAmount;
		AOTermType sum = ssaoValue * sumWeight;

		XeGTAO_AddSample(ssaoValueL, edgesC_LRTB[side].x, sum, sumWeight);
		XeGTAO_AddSample(ssaoValueR, edgesC_LRTB[side].y, sum, sumWeight);
		XeGTAO_AddSample(ssaoValueT, edgesC_LRTB[side].z, sum, sumWeight);
		XeGTAO_AddSample(ssaoValueB, edgesC_LRTB[side].w, sum, sumWeight);

		XeGTAO_AddSample(ssaoValueTL, weightTL[side], sum, sumWeight);
		XeGTAO_AddSample(ssaoValueTR, weightTR[side], sum, sumWeight);
		XeGTAO_AddSample(ssaoValueBL, weightBL[side], sum, sumWeight);
		XeGTAO_AddSample(ssaoValueBR, weightBR[side], sum, sumWeight);

		aoTerm[side] = sum / sumWeight;

		XeGTAO_Output(pixCoord, aoTerm[side], finalApply);
	}
}

// Engine-specific entry point for the third pass
void main() {
	const ivec2 pixCoordBase = ivec2(gl_GlobalInvocationID.xy) * ivec2(2, 1); // we're computing 2 horizontal pixels at a time (performance optimization)
	// the engine's: the dispatch is whole groups, and a thread past the frame's last texel writes nothing
	if (any(greaterThanEqual(pixCoordBase, consts.ViewportSize))) {
		return;
	}
	// g_samplerPointClamp is a sampler with D3D12_FILTER_MIN_MAG_MIP_POINT filter and D3D12_TEXTURE_ADDRESS_MODE_CLAMP addressing mode
#ifdef XE_GTAO_FINAL_APPLY
	XeGTAO_Denoise(pixCoordBase, true);
#else
	XeGTAO_Denoise(pixCoordBase, false);
#endif
}
