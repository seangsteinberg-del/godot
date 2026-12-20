// Copyright 2023 Sony Interactive Entertainment.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// If you have feedback, or found this code useful, we'd love to hear from you.
// https://www.bendstudio.com
// https://www.twitter.com/bendstudio

// Common screen space shadow projection code (GPU):
//--------------------------------------------------------------
//
// THIS FILE WAS CHANGED (2026-12-20, LONGSHOT patch #148): Bend Studio's bend_sss_gpu.h (the "code_final_candidate" published with
// "Inside Bend: Screen Space Shadows", https://www.bendstudio.com/blog/inside-bend-screen-space-shadows/) converted from HLSL to
// Vulkan GLSL for Godot's Forward+ renderer, one to one: its names, constants and order are kept so this text reads against the
// original line by line. The parameters are a push constant (DispatchParameters); the engine's own additions are marked
// "the engine's". Not converted: the optional early-out (UseEarlyOut, off in the original's own defaults: its optimal path is
// written on HLSL's wave intrinsics) and the three debug outputs.

#[compute]

#version 450

#VERSION_DEFINES

// The following Macros must be defined in the compute shader file before including this header:
#define WAVE_SIZE 64 // Wavefront size of the compute shader running this code.
// numthreads[WAVE_SIZE, 1, 1]
// Only tested with 64.

#define SAMPLE_COUNT 60 // Number of shadow samples per-pixel.
// Determines overall cost, as this value controls the length of the shadow (in pixels).
// The number of texture-reads performed per-thread will be (SAMPLE_COUNT / WAVE_SIZE + 2) * 2.
// Recommended starting value is 60 (This would be 4 reads per thread if WAVE_SIZE is 64). A value of 64 would require 6 reads.

// Not all shadow samples are treated the same:
//	The bulk of samples will average together in to groups of 4, to produce a slightly smoothed result (so one sample cannot fully show the pixel)
//	However, the samples very close to the start pixel can optionally be forced to disable this averaging, so a single sample can fully shadow the pixel (HardShadowSamples)
//	Plus, a number of the last (most distant) samples can (for a small cost) apply a fade-out effect to soften a hash shadow cutoff (FadeOutSamples)

#define HARD_SHADOW_SAMPLES 4 // Number of initial shadow samples that will produce a hard shadow, and not perform sample-averaging.
// This trades aliasing for grounding pixels very close to the shadow caster.
// Recommended starting value: 4

#define FADE_OUT_SAMPLES 8 // Number of samples that will fade out at the end of the shadow (for a minor cost).
// Recommended starting value: 8

#define USE_HALF_PIXEL_OFFSET 1 // Apply a 0.5 texel offset when sampling a texture. Toggle this macro if the output shadow has odd, regular grid-like artefacts.

// HLSL enforces that a pixel offset in a Sample() call must be a compile time constant, which isn't always required - and in some cases can give a small perf boost if used.
#define USE_UV_PIXEL_BIAS 1 // Use Sample(uv + bias) instead of Sample(uv, bias)

#define saturate(x) clamp(x, 0.0, 1.0)

layout(local_size_x = WAVE_SIZE, local_size_y = 1, local_size_z = 1) in;

// Depth Buffer Texture (rasterized non-linear depth), through the PointBorderSampler:
// A point sampler, with Wrap Mode set to Clamp-To-Border-Color, and Border Color set to "FarDepthValue" (typically zero), or some other far-depth value out of DepthBounds.
// If you have issues where invalid shadows are appearing from off-screen, it is likely that this sampler is not correctly setup
layout(set = 0, binding = 0) uniform sampler2D DepthTexture;

// Output screen-space shadow buffer (typically single-channel, 8bit)
layout(r8, set = 1, binding = 0) uniform restrict writeonly image2D OutputTexture;

// This is the list of runtime properties to pass to the shader
// Wherever possible, it is highly recommended to have these values be compile-time constants
layout(push_constant, std430) uniform DispatchParameters {
	// Runtime data returned from BuildDispatchList():
	vec4 LightCoordinate; // Values stored in DispatchList::LightCoordinate_Shader by BuildDispatchList()
	ivec2 WaveOffset; // Values stored in DispatchData::WaveOffset_Shader by BuildDispatchList()

	// Sampling data:
	vec2 InvDepthTextureSize; // Inverse of the texture dimensions for 'DepthTexture' (used to convert from pixel coordinates to UVs)

	// Visual configuration:
	// These values will require manual tuning.
	// All shadow computation is performed in non-linear depth space (not in world space), so tuned value choices will depend on scene depth distribution (as determined by the Projection Matrix setup).

	float SurfaceThickness; // This is the assumed thickness of each pixel for shadow-casting, measured as a percentage of the difference in non-linear depth between the sample and FarDepthValue.
	// Recommended starting value: 0.005 (0.5%)

	float BilinearThreshold; // Percentage threshold for determining if the difference between two depth values represents an edge, and should not perform interpolation.
	// Recommended starting value: 0.02 (2%)

	float ShadowContrast; // A contrast boost is applied to the transition in/out of shadow.
	// Recommended starting value: 2 or 4. Values >= 1 are valid.

	// Renderer Specific Values:
	float FarDepthValue; // Set to the Depth Buffer Value for the far clip plane, as determined by renderer projection matrix setup (typically 0).

	float NearDepthValue; // Set to the Depth Buffer Value for the near clip plane, as determined by renderer projection matrix setup (typically 1).

	bool IgnoreEdgePixels; // If an edge is detected, the edge pixel will not contribute to the shadow.
	// Recommended starting value: false, unless typical scenes have numerous large flat surfaces, in which case true.

	bool UsePrecisionOffset; // A small offset is applied to account for an imprecise depth buffer (recommend off)

	bool BilinearSamplingOffsetMode; // There are two modes to compute bilinear samples for shadow depth:
	// true = sampling points for pixels are offset to the wavefront shared ray, shadow depths and starting depths are the same. Can project more jagged/aliased shadow lines in some cases.
	// false = sampling points for pixels are not offset and start from pixel centers. Shadow depths are biased based on depth gradient across the current pixel bilinear sample. Has more issues in back-face / grazing areas.
	// Recommended starting value: false
}
inParameters;

// Gets the start pixel coordinates for the pixels in the wavefront
// Also returns the delta to get to the next pixel after WAVE_COUNT pixels along the ray
void ComputeWavefrontExtents(ivec3 inGroupID, uint inGroupThreadID, out vec2 outDeltaXY, out vec2 outPixelXY, out float outPixelDistance, out bool outMajorAxisX) {
	ivec2 xy = inGroupID.yz * WAVE_SIZE + inParameters.WaveOffset.xy;

	//integer light position / fractional component
	vec2 light_xy = floor(inParameters.LightCoordinate.xy) + 0.5;
	vec2 light_xy_fraction = inParameters.LightCoordinate.xy - light_xy;
	bool reverse_direction = inParameters.LightCoordinate.w > 0.0f;

	ivec2 sign_xy = sign(xy);
	bool horizontal = abs(xy.x + sign_xy.y) < abs(xy.y - sign_xy.x);

	ivec2 axis;
	axis.x = horizontal ? (+sign_xy.y) : (0);
	axis.y = horizontal ? (0) : (-sign_xy.x);

	// Apply wave offset
	xy = axis * int(inGroupID.x) + xy;
	vec2 xy_f = vec2(xy);

	// For interpolation to the light center, we only really care about the larger of the two axis
	bool x_axis_major = abs(xy_f.x) > abs(xy_f.y);
	float major_axis = x_axis_major ? xy_f.x : xy_f.y;

	float major_axis_start = abs(major_axis);
	float major_axis_end = abs(major_axis) - float(WAVE_SIZE);

	float ma_light_frac = x_axis_major ? light_xy_fraction.x : light_xy_fraction.y;
	ma_light_frac = major_axis > 0 ? -ma_light_frac : ma_light_frac;

	// back in to screen direction
	vec2 start_xy = xy_f + light_xy;

	// For the very inner most ring, we need to interpolate to a pixel centered UV, so the UV->pixel rounding doesn't skip output pixels
	vec2 end_xy = mix(inParameters.LightCoordinate.xy, start_xy, (major_axis_end + ma_light_frac) / (major_axis_start + ma_light_frac));

	// The major axis should be a round number
	vec2 xy_delta = (start_xy - end_xy);

	// Inverse the read order when reverse direction is true
	float thread_step = float(inGroupThreadID ^ (reverse_direction ? 0u : uint(WAVE_SIZE - 1)));

	vec2 pixel_xy = mix(start_xy, end_xy, thread_step / float(WAVE_SIZE));
	float pixel_distance = major_axis_start - thread_step + ma_light_frac;

	outPixelXY = pixel_xy;
	outPixelDistance = pixel_distance;
	outDeltaXY = xy_delta;
	outMajorAxisX = x_axis_major;
}

// Number of bilinear sample reads performed per-thread
#define READ_COUNT (SAMPLE_COUNT / WAVE_SIZE + 2)

// Common shared data
shared float DepthData[READ_COUNT * WAVE_SIZE];

// Generate the shadow
//	Call this function from a compute shader with thread dimensions: numthreads[WAVE_SIZE, 1, 1]
//
//	(int3)	inGroupID:			Compute shader group id register (SV_GroupID)
//	(int)	inGroupThreadId:	Compute shader group thread id register (SV_GroupThreadID)
void WriteScreenSpaceShadow(ivec3 inGroupID, int inGroupThreadID) {
	vec2 xy_delta;
	vec2 pixel_xy;
	float pixel_distance;
	bool x_axis_major; // major axis is x axis? abs(xy_delta.x) > abs(xy_delta.y).

	ComputeWavefrontExtents(inGroupID, uint(inGroupThreadID), xy_delta, pixel_xy, pixel_distance, x_axis_major);

	// Read in the depth values
	float sampling_depth[READ_COUNT];
	float shadowing_depth[READ_COUNT];
	float depth_thickness_scale[READ_COUNT];
	float sample_distance[READ_COUNT];

	const float direction = -inParameters.LightCoordinate.w;
	const float z_sign = inParameters.NearDepthValue > inParameters.FarDepthValue ? -1 : +1;

	int i;
	bool is_edge = false;
	bool skip_pixel = false;
	vec2 write_xy = floor(pixel_xy);

	for (i = 0; i < READ_COUNT; i++) {
		// We sample depth twice per pixel per sample, and interpolate with an edge detect filter
		// Interpolation should only occur on the minor axis of the ray - major axis coordinates should be at pixel centers
		vec2 read_xy = floor(pixel_xy);
		float minor_axis = x_axis_major ? pixel_xy.y : pixel_xy.x;

		// If a pixel has been detected as an edge, then optionally (inParameters.IgnoreEdgePixels) don't include it in the shadow
		const float edge_skip = 1e20; // if edge skipping is enabled, apply an extreme value/blend on edge samples to push the value out of range

		vec2 depths;
		float bilinear = fract(minor_axis) - 0.5;

#if USE_HALF_PIXEL_OFFSET
		read_xy += 0.5;
#endif

#if USE_UV_PIXEL_BIAS
		float bias = bilinear > 0 ? 1 : -1;
		vec2 offset_xy = vec2(x_axis_major ? 0 : bias, x_axis_major ? bias : 0);

		// HLSL enforces that a pixel offset is a compile-time constant, which isn't strictly required (and can sometimes be a bit faster)
		// So this fallback will use a manual uv offset instead
		depths.x = textureLod(DepthTexture, read_xy * inParameters.InvDepthTextureSize, 0.0).x;
		depths.y = textureLod(DepthTexture, (read_xy + offset_xy) * inParameters.InvDepthTextureSize, 0.0).x;
#else
		int bias = bilinear > 0 ? 1 : -1;
		ivec2 offset_xy = ivec2(x_axis_major ? 0 : bias, x_axis_major ? bias : 0);

		depths.x = textureLod(DepthTexture, read_xy * inParameters.InvDepthTextureSize, 0.0).x;
		depths.y = textureLodOffset(DepthTexture, read_xy * inParameters.InvDepthTextureSize, 0.0, offset_xy).x;
#endif

		// Depth thresholds (bilinear/shadow thickness) are based on a fractional ratio of the difference between sampled depth and the far clip depth
		depth_thickness_scale[i] = abs(inParameters.FarDepthValue - depths.x);

		// If depth variance is more than a specific threshold, then just use point filtering
		bool use_point_filter = abs(depths.x - depths.y) > depth_thickness_scale[i] * inParameters.BilinearThreshold;

		// Store for debug output when inParameters.DebugOutputEdgeMask is true
		if (i == 0) {
			is_edge = use_point_filter;
		}

		if (inParameters.BilinearSamplingOffsetMode) {
			bilinear = use_point_filter ? 0 : bilinear;
			//both shadow depth and starting depth are the same in this mode, unless shadow skipping edges
			sampling_depth[i] = mix(depths.x, depths.y, abs(bilinear));
			shadowing_depth[i] = (inParameters.IgnoreEdgePixels && use_point_filter) ? edge_skip : sampling_depth[i];
		} else {
			// The pixel starts sampling at this depth
			sampling_depth[i] = depths.x;

			float edge_depth = inParameters.IgnoreEdgePixels ? edge_skip : depths.x;
			// Any sample in this wavefront is possibly interpolated towards the bilinear sample
			// So use should use a shadowing depth that is further away, based on the difference between the two samples
			float shadow_depth = depths.x + abs(depths.x - depths.y) * z_sign;

			// Shadows cast from this depth
			shadowing_depth[i] = use_point_filter ? edge_depth : shadow_depth;
		}

		// Store for later
		sample_distance[i] = pixel_distance + (WAVE_SIZE * i) * direction;

		// Iterate to the next pixel along the ray. This will be WAVE_SIZE pixels along the ray...
		pixel_xy += xy_delta * direction;
	}

	// (the original's early-out stands here: "Using early out, and no debug mode is enabled?" - off in its own defaults, not converted)

	// Write the shadow depths to LDS
	for (i = 0; i < READ_COUNT; i++) {
		// Perspective correct the shadowing depth, in this space, all light rays are parallel
		float stored_depth = (shadowing_depth[i] - inParameters.LightCoordinate.z) / sample_distance[i];

		if (i != 0) {
			// For pixels within sampling distance of the light, it is possible that sampling will
			// overshoot the light coordinate for extended reads. We want to ignore these samples
			stored_depth = sample_distance[i] > 0 ? stored_depth : 1e10;
		}

		// Store the depth values in groupshared
		int idx = (i * WAVE_SIZE) + inGroupThreadID;
		DepthData[idx] = stored_depth;
	}

	// Sync wavefronts now groupshared DepthData is written
	memoryBarrierShared();
	barrier();

	// If the starting depth isn't in depth bounds, then we don't need a shadow
	if (skip_pixel) {
		return;
	}

	float start_depth = sampling_depth[0];

	// lerp away from far depth by a tiny fraction?
	if (inParameters.UsePrecisionOffset) {
		start_depth = mix(start_depth, inParameters.FarDepthValue, -1.0 / float(0xFFFF));
	}

	// perspective correct the depth
	start_depth = (start_depth - inParameters.LightCoordinate.z) / sample_distance[0];

	// Start by reading the next value
	int sample_index = inGroupThreadID + 1;

	vec4 shadow_value = vec4(1.0);
	float hard_shadow = 1;

	// This is the inverse of how large the shadowing window is for the projected sample data.
	// All values in the LDS sample list are scaled by 1.0 / sample_distance, such that all light directions become parallel.
	// The multiply by sample_distance[0] here is to compensate for the projection divide in the data.
	// The 1.0 / inParameters.SurfaceThickness is to adjust user selected thickness. So a 0.5% thickness will scale depth values from [0,1] to [0,200]. The shadow window is always 1 wide.
	// 1.0 / depth_thickness_scale[0] is because SurfaceThickness is percentage of remaining depth between the sample and the far clip - not a percentage of the full depth range.
	// The min() function is to make sure the window is a minimum width when very close to the light. The +direction term will bias the result so the pixel at the very center of the light is either fully lit or shadowed
	float depth_scale = min(sample_distance[0] + direction, 1.0 / inParameters.SurfaceThickness) * sample_distance[0] / depth_thickness_scale[0];

	start_depth = start_depth * depth_scale - z_sign;

	// The first number of hard shadow samples, a single pixel can produce a full shadow
	for (i = 0; i < HARD_SHADOW_SAMPLES; i++) {
		float depth_delta = abs(start_depth - DepthData[sample_index + i] * depth_scale);

		// We want to find the distance of the sample that is closest to the reference depth
		hard_shadow = min(hard_shadow, depth_delta);
	}

	// Brute force go!
	// The main shadow samples, averaged in to a set of 4 shadow values
	for (i = HARD_SHADOW_SAMPLES; i < SAMPLE_COUNT - FADE_OUT_SAMPLES; i++) {
		float depth_delta = abs(start_depth - DepthData[sample_index + i] * depth_scale);

		// Do the same as the hard_shadow code above, but this will accumulate to 4 separate values.
		// By using 4 values, the average shadow can be taken, which can help soften single-pixel shadows.
		shadow_value[i & 3] = min(shadow_value[i & 3], depth_delta);
	}

	// Final fade out samples
	for (i = SAMPLE_COUNT - FADE_OUT_SAMPLES; i < SAMPLE_COUNT; i++) {
		float depth_delta = abs(start_depth - DepthData[sample_index + i] * depth_scale);

		// Add the fade value to these samples
		const float fade_out = float(i + 1 - (SAMPLE_COUNT - FADE_OUT_SAMPLES)) / float(FADE_OUT_SAMPLES + 1) * 0.75;

		shadow_value[i & 3] = min(shadow_value[i & 3], depth_delta + fade_out);
	}

	// Apply the contrast value.
	// A value of 0 indicates a sample was exactly matched to the reference depth (and the result is fully shadowed)
	// We want some boost to this range, so samples don't have to exactly match to produce a full shadow.
	shadow_value = saturate(shadow_value * (inParameters.ShadowContrast) + (1 - inParameters.ShadowContrast));
	hard_shadow = saturate(hard_shadow * (inParameters.ShadowContrast) + (1 - inParameters.ShadowContrast));

	float result = 0;

	// Take the average of 4 samples, this is useful to reduces aliasing noise in the source depth, especially with long shadows.
	result = dot(shadow_value, vec4(0.25));

	// If the first samples are always producing a hard shadow, then compute this value separately.
	result = min(hard_shadow, result);

	//write the result
	{
		// Asking the GPU to write scattered single-byte pixels isn't great,
		// But thankfully the latency is hidden by all the work we're doing...
		// the engine's: a write past the frame's edge is dropped (the wavefronts overhang it by up to two waves, by the original's own note)
		ivec2 write = ivec2(write_xy);
		if (all(greaterThanEqual(write, ivec2(0))) && all(lessThan(write, imageSize(OutputTexture)))) {
			imageStore(OutputTexture, write, vec4(result));
		}
	}
}

void main() {
	WriteScreenSpaceShadow(ivec3(gl_WorkGroupID), int(gl_LocalInvocationID.x));
}
