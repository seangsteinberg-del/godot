///////////////////////////////////////////////////////////////////////////////////
// Copyright(c) 2016-2022 Panos Karabelas
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and / or sell
// copies of the Software, and to permit persons to whom the Software is furnished
// to do so, subject to the following conditions :
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
// FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
// IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
// CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
///////////////////////////////////////////////////////////////////////////////////
// File changes (yyyy-mm-dd)
// 2026-11-28: LONGSHOT [patch] #133: the clip box is not shut by the motion (a shut box is the neighbourhood's mean: a turning eye saw a box blur); a moving pixel takes more of its frame
// 2026-11-28: LONGSHOT [patch] #132: a still pixel whose light goes back and forth with no net change keeps its history (a thing thinner than a pixel flashed); #113 leaves
// 2026-10-05: LONGSHOT [patch] #10: the flicker guard bounded so a steady input always converges (a bright point's centre drew black)
// 2025-11-05: Jakub Brzyski: Added dynamic variance, base variance value adjusted to reduce ghosting
// 2022-05-06: Panos Karabelas: first commit
// 2020-12-05: Joan Fons: convert to Vulkan and Godot
///////////////////////////////////////////////////////////////////////////////////

#[compute]

#version 450

#VERSION_DEFINES

// Based on Spartan Engine's TAA implementation (without TAA upscale).
// <https://github.com/PanosK92/SpartanEngine/blob/a8338d0609b85dc32f3732a5c27fb4463816a3b9/Data/shaders/temporal_antialiasing.hlsl>

#define GROUP_SIZE 8
#define FLT_MIN 0.00000001
#define FLT_MAX 32767.0
#define RPC_9 0.11111111111
#define RPC_16 0.0625

#define DISOCCLUSION_SCALE 0.01 // Scale the weight of this pixel calculated as (change in velocity - threshold) * scale.

layout(local_size_x = GROUP_SIZE, local_size_y = GROUP_SIZE, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 0) uniform restrict readonly image2D color_buffer;
layout(set = 0, binding = 1) uniform sampler2D depth_buffer;
layout(rg16f, set = 0, binding = 2) uniform restrict readonly image2D velocity_buffer;
layout(rg16f, set = 0, binding = 3) uniform restrict readonly image2D last_velocity_buffer;
layout(set = 0, binding = 4) uniform sampler2D history_buffer;
layout(rgba16f, set = 0, binding = 5) uniform restrict writeonly image2D output_buffer;
// LONGSHOT patch #25 THE SETTLED GAS STANDS: a layer settled by its own history before the transparent pass (the exhaust's gas), its
// opacity in alpha - the transparent default where none was handed over
layout(set = 0, binding = 6) uniform sampler2D settled_buffer;
// LONGSHOT [patch] #132 A STILL PIXEL THAT GOES BACK AND FORTH KEEPS ITS HISTORY: a pixel's state from the frame before - the
// (bounded) luminance it was handed, that luminance's travel over the last few frames and its net travel, and the frames it
// has been held - read where the history is read, written beside the resolved frame
layout(set = 0, binding = 7) uniform sampler2D sway_buffer; // (r the luminance handed, g its travel, b its net travel, a the frames of hold left and, in sixty-fourths, the frames held)
layout(rgba16f, set = 0, binding = 8) uniform restrict writeonly image2D sway_output;

layout(push_constant, std430) uniform Params {
	vec2 resolution;
	float disocclusion_threshold; // 0.1 / max(params.resolution.x, params.resolution.y)
	float variance_dynamic;
}
params;

const ivec2 kOffsets3x3[9] = {
	ivec2(-1, -1),
	ivec2(0, -1),
	ivec2(1, -1),
	ivec2(-1, 0),
	ivec2(0, 0),
	ivec2(1, 0),
	ivec2(-1, 1),
	ivec2(0, 1),
	ivec2(1, 1),
};

/*------------------------------------------------------------------------------
						THREAD GROUP SHARED MEMORY (LDS)
------------------------------------------------------------------------------*/

const int kBorderSize = 1;
const int kGroupSize = GROUP_SIZE;
const int kTileDimension = kGroupSize + kBorderSize * 2;
const int kTileDimension2 = kTileDimension * kTileDimension;

// LONGSHOT [patch] #108, #109 THE HISTORY IS HELD TO ITS NEIGHBOURHOOD'S OWN RANGE. The filter clipped the history by the neighbourhood's
// variance alone. Beside a sun's disc - sixty thousand against one - that box runs from far under nought to tens of thousands
// and admits anything: a history the bicubic sample's negative lobes had driven under nought (floored at nought) stood as a
// black pixel on the disc's edge, held there by every frame's sample, a ring of them wherever the eye turned (the director: "when
// moving the sun gets a black circle inside of it sometimes"; white points and dark squares along a hull's edge before a bright
// disc). THE LAW: the variance box is MET WITH the neighbourhood's own least and most, so no clipped history is darker than its
// darkest neighbour or brighter than its brightest. The neighbourhood is weighed IN LINEAR LIGHT (#109: #108 weighed it in the
// bounded space, and with the box shut by motion the history is the neighbourhood's mean - a mean of tonemapped values keeps a
// fifth of the light a point's linear mean keeps: the stars' peaks halved while the eye panned). Only the last blend stands in
// the bounded space, as it did; a value that is no number is nought, one past the buffer's top is the top, and the way back is
// kept under the top (the inverse is finite)
const float BOUNDED_TOP = 0.99998474; // the buffer's top, 65504, in the bounded space
vec3 finite_color(vec3 hdr) {
	vec3 c = min(max(hdr, vec3(0.0)), vec3(65504.0));
	return mix(c, vec3(0.0), isnan(hdr));
}
vec3 to_bounded(vec3 hdr) {
	return hdr / (hdr + 1.0);
}
vec3 from_bounded(vec3 sdr) {
	vec3 c = clamp(sdr, vec3(0.0), vec3(BOUNDED_TOP));
	return c / (1.0 - c);
}

float get_depth(ivec2 thread_id) {
	return texelFetch(depth_buffer, thread_id, 0).r;
}

shared vec3 tile_color[kTileDimension][kTileDimension];
shared float tile_depth[kTileDimension][kTileDimension];

vec3 load_color(uvec2 group_thread_id) {
	group_thread_id += kBorderSize;
	return tile_color[group_thread_id.x][group_thread_id.y];
}

void store_color(uvec2 group_thread_id, vec3 color) {
	tile_color[group_thread_id.x][group_thread_id.y] = color;
}

float load_depth(uvec2 group_thread_id) {
	group_thread_id += kBorderSize;
	return tile_depth[group_thread_id.x][group_thread_id.y];
}

void store_depth(uvec2 group_thread_id, float depth) {
	tile_depth[group_thread_id.x][group_thread_id.y] = depth;
}

void store_color_depth(uvec2 group_thread_id, ivec2 thread_id) {
	// out of bounds clamp
	thread_id = clamp(thread_id, ivec2(0, 0), ivec2(params.resolution) - ivec2(1, 1));

	store_color(group_thread_id, imageLoad(color_buffer, thread_id).rgb);
	store_depth(group_thread_id, get_depth(thread_id));
}

void populate_group_shared_memory(uvec2 group_id, uint group_index) {
	// Populate group shared memory
	ivec2 group_top_left = ivec2(group_id) * kGroupSize - kBorderSize;
	if (group_index < (kTileDimension2 >> 2)) {
		ivec2 group_thread_id_1 = ivec2(group_index % kTileDimension, group_index / kTileDimension);
		ivec2 group_thread_id_2 = ivec2((group_index + (kTileDimension2 >> 2)) % kTileDimension, (group_index + (kTileDimension2 >> 2)) / kTileDimension);
		ivec2 group_thread_id_3 = ivec2((group_index + (kTileDimension2 >> 1)) % kTileDimension, (group_index + (kTileDimension2 >> 1)) / kTileDimension);
		ivec2 group_thread_id_4 = ivec2((group_index + kTileDimension2 * 3 / 4) % kTileDimension, (group_index + kTileDimension2 * 3 / 4) / kTileDimension);

		store_color_depth(group_thread_id_1, group_top_left + group_thread_id_1);
		store_color_depth(group_thread_id_2, group_top_left + group_thread_id_2);
		store_color_depth(group_thread_id_3, group_top_left + group_thread_id_3);
		store_color_depth(group_thread_id_4, group_top_left + group_thread_id_4);
	}

	// Wait for group threads to load store data.
	groupMemoryBarrier();
	barrier();
}

/*------------------------------------------------------------------------------
								VELOCITY
------------------------------------------------------------------------------*/

void depth_test_min(uvec2 pos, inout float min_depth, inout uvec2 min_pos) {
	float depth = load_depth(pos);

	if (depth < min_depth) {
		min_depth = depth;
		min_pos = pos;
	}
}

// Returns velocity with closest depth (3x3 neighborhood)
void get_closest_pixel_velocity_3x3(in uvec2 group_pos, uvec2 group_top_left, out vec2 velocity) {
	float min_depth = 1.0;
	uvec2 min_pos = group_pos;

	depth_test_min(group_pos + kOffsets3x3[0], min_depth, min_pos);
	depth_test_min(group_pos + kOffsets3x3[1], min_depth, min_pos);
	depth_test_min(group_pos + kOffsets3x3[2], min_depth, min_pos);
	depth_test_min(group_pos + kOffsets3x3[3], min_depth, min_pos);
	depth_test_min(group_pos + kOffsets3x3[4], min_depth, min_pos);
	depth_test_min(group_pos + kOffsets3x3[5], min_depth, min_pos);
	depth_test_min(group_pos + kOffsets3x3[6], min_depth, min_pos);
	depth_test_min(group_pos + kOffsets3x3[7], min_depth, min_pos);
	depth_test_min(group_pos + kOffsets3x3[8], min_depth, min_pos);

	// Velocity out
	velocity = imageLoad(velocity_buffer, ivec2(group_top_left + min_pos)).xy;
}

/*------------------------------------------------------------------------------
							  HISTORY SAMPLING
------------------------------------------------------------------------------*/

vec3 sample_catmull_rom_9(sampler2D stex, vec2 uv, vec2 resolution) {
	// Source: https://gist.github.com/TheRealMJP/c83b8c0f46b63f3a88a5986f4fa982b1
	// License: https://gist.github.com/TheRealMJP/bc503b0b87b643d3505d41eab8b332ae

	// We're going to sample a 4x4 grid of texels surrounding the target UV coordinate. We'll do this by rounding
	// down the sample location to get the exact center of our "starting" texel. The starting texel will be at
	// location [1, 1] in the grid, where [0, 0] is the top left corner.
	vec2 sample_pos = uv * resolution;
	vec2 texPos1 = floor(sample_pos - 0.5f) + 0.5f;

	// Compute the fractional offset from our starting texel to our original sample location, which we'll
	// feed into the Catmull-Rom spline function to get our filter weights.
	vec2 f = sample_pos - texPos1;

	// Compute the Catmull-Rom weights using the fractional offset that we calculated earlier.
	// These equations are pre-expanded based on our knowledge of where the texels will be located,
	// which lets us avoid having to evaluate a piece-wise function.
	vec2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
	vec2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
	vec2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
	vec2 w3 = f * f * (-0.5f + 0.5f * f);

	// Work out weighting factors and sampling offsets that will let us use bilinear filtering to
	// simultaneously evaluate the middle 2 samples from the 4x4 grid.
	vec2 w12 = w1 + w2;
	vec2 offset12 = w2 / (w1 + w2);

	// Compute the final UV coordinates we'll use for sampling the texture
	vec2 texPos0 = texPos1 - 1.0f;
	vec2 texPos3 = texPos1 + 2.0f;
	vec2 texPos12 = texPos1 + offset12;

	texPos0 /= resolution;
	texPos3 /= resolution;
	texPos12 /= resolution;

	vec3 result = vec3(0.0f, 0.0f, 0.0f);

	result += textureLod(stex, vec2(texPos0.x, texPos0.y), 0.0).xyz * w0.x * w0.y;
	result += textureLod(stex, vec2(texPos12.x, texPos0.y), 0.0).xyz * w12.x * w0.y;
	result += textureLod(stex, vec2(texPos3.x, texPos0.y), 0.0).xyz * w3.x * w0.y;

	result += textureLod(stex, vec2(texPos0.x, texPos12.y), 0.0).xyz * w0.x * w12.y;
	result += textureLod(stex, vec2(texPos12.x, texPos12.y), 0.0).xyz * w12.x * w12.y;
	result += textureLod(stex, vec2(texPos3.x, texPos12.y), 0.0).xyz * w3.x * w12.y;

	result += textureLod(stex, vec2(texPos0.x, texPos3.y), 0.0).xyz * w0.x * w3.y;
	result += textureLod(stex, vec2(texPos12.x, texPos3.y), 0.0).xyz * w12.x * w3.y;
	result += textureLod(stex, vec2(texPos3.x, texPos3.y), 0.0).xyz * w3.x * w3.y;

	return max(result, 0.0f);
}

/*------------------------------------------------------------------------------
							  HISTORY CLIPPING
------------------------------------------------------------------------------*/

// Based on "Temporal Reprojection Anti-Aliasing" - https://github.com/playdeadgames/temporal
vec3 clip_aabb(vec3 aabb_min, vec3 aabb_max, vec3 p, vec3 q) {
	vec3 r = q - p;
	vec3 rmax = (aabb_max - p.xyz);
	vec3 rmin = (aabb_min - p.xyz);

	if (r.x > rmax.x + FLT_MIN) {
		r *= (rmax.x / r.x);
	}
	if (r.y > rmax.y + FLT_MIN) {
		r *= (rmax.y / r.y);
	}
	if (r.z > rmax.z + FLT_MIN) {
		r *= (rmax.z / r.z);
	}

	if (r.x < rmin.x - FLT_MIN) {
		r *= (rmin.x / r.x);
	}
	if (r.y < rmin.y - FLT_MIN) {
		r *= (rmin.y / r.y);
	}
	if (r.z < rmin.z - FLT_MIN) {
		r *= (rmin.z / r.z);
	}

	return p + r;
}

const vec3 lumCoeff = vec3(0.299f, 0.587f, 0.114f);

float luminance(vec3 color) {
	return max(dot(color, lumCoeff), 0.0001f);
}

float lum_bounded(vec3 hdr) {
	return luminance(to_bounded(finite_color(hdr)));
}

// Clip history to the neighbourhood of the current sample, in linear light, within the neighbourhood's own range ([patch] #108, #109)
vec3 clip_history_3x3(uvec2 group_pos, vec3 color_history) {
	// Sample a 3x3 neighbourhood
	vec3 s1 = finite_color(load_color(group_pos + kOffsets3x3[0]));
	vec3 s2 = finite_color(load_color(group_pos + kOffsets3x3[1]));
	vec3 s3 = finite_color(load_color(group_pos + kOffsets3x3[2]));
	vec3 s4 = finite_color(load_color(group_pos + kOffsets3x3[3]));
	vec3 s5 = finite_color(load_color(group_pos + kOffsets3x3[4]));
	vec3 s6 = finite_color(load_color(group_pos + kOffsets3x3[5]));
	vec3 s7 = finite_color(load_color(group_pos + kOffsets3x3[6]));
	vec3 s8 = finite_color(load_color(group_pos + kOffsets3x3[7]));
	vec3 s9 = finite_color(load_color(group_pos + kOffsets3x3[8]));

	// Compute min and max (with an adaptive box size, which greatly reduces ghosting)
	vec3 color_avg = (s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8 + s9) * RPC_9;
	vec3 color_avg2 = ((s1 * s1) + (s2 * s2) + (s3 * s3) + (s4 * s4) + (s5 * s5) + (s6 * s6) + (s7 * s7) + (s8 * s8) + (s9 * s9)) * RPC_9;
	// Use variance clipping as described in https://developer.download.nvidia.com/gameworks/events/GDC2016/msalvi_temporal_supersampling.pdf
	// LONGSHOT [patch] #133 THE CLIP BOX IS NOT SHUT BY THE MOTION (the law below, at A MOVING PIXEL): upstream's dynamic variance
	// (2025-11-05) shrank the box to nought as the closest pixel's motion rose to two hundredths of the picture a frame - and a
	// shut box makes the history the neighbourhood's MEAN: the frame was a box blur for as long as the eye swung
	float box_size = params.variance_dynamic;
	vec3 dev = sqrt(abs(color_avg2 - (color_avg * color_avg))) * box_size;
	// ... MET WITH the neighbourhood's own range ([patch] #108): one outlier widens the variance past every sample there is
	vec3 near_min = min(min(min(s1, s2), min(s3, s4)), min(min(s5, s6), min(min(s7, s8), s9)));
	vec3 near_max = max(max(max(s1, s2), max(s3, s4)), max(max(s5, s6), max(max(s7, s8), s9)));
	vec3 color_min = max(color_avg - dev, near_min);
	vec3 color_max = min(color_avg + dev, near_max);

	// Variance clipping
	vec3 color = clip_aabb(color_min, color_max, clamp(color_avg, color_min, color_max), color_history);

	// the clip's own rounding never leaves the box (and the box is numbers: the samples are)
	color = clamp(color, color_min, color_max);

	return color;
}

/*------------------------------------------------------------------------------
									TAA
------------------------------------------------------------------------------*/

// LONGSHOT [patch] #132 A STILL PIXEL THAT GOES BACK AND FORTH KEEPS ITS HISTORY. The clip above holds the history to what its
// 3x3 neighbourhood shows IN THIS FRAME - and a thing thinner than a pixel is in no frame whose one jittered sample misses it.
// Measured (11-28, game/tests/court_glints.gd, a craft held before a gas giant with the sun 23 degrees off straight behind it,
// nothing moving): every rounded edge carries a sunlit sliver a tenth of a pixel wide; the pixel it crosses is handed
// 0 0 4.2 0 0 4.2 0 0 whites over the jitter's frames and was shown 0 0 56 2 1 57 0 0 (of 255) - let in by the frame that met it
// and TAKEN OUT WHOLE BY THE NEXT FRAME'S CLIP: the director's "glitchy lights ... constantly flickering". No version of the
// craft's geometry changed it (its hero 9.2 flicks a frame, its coarsest level 10.8: the sliver is the shape's and the light's).
// THE LAW: where a pixel is STILL and the light it is handed GOES BACK AND FORTH WITH NO NET CHANGE, the change is the jitter's
// - the scene under the pixel seen a sample at a time - and the history is this pixel's own: it is kept as it was, unclipped.
// Still: on the screen, not uncovered, and neither the pixel nor its history moving a quarter of a texel a frame. Back and
// forth: the handed luminance's travel over the last few frames (the sum of its steps, each frame keeping three quarters of
// the sum before) against its net travel (the same sum, signed) - a thing met by a sample and missed by the next has travelled
// and gone nowhere; A LIGHT SWITCHED ON, A SHADOW CROSSING, a puff passing in has travelled one way, and is clipped as it
// always was. A held pixel is averaged over as many frames as it has been held (sixteen at the least, sixty-three at the
// most), so the line a thing thinner than a pixel draws is steady.
// THE HOLD IS BEGUN, ENDED, AND LAPSES. Begun by a step that brings the luminance STRAIGHT BACK (this frame's step a large
// share of a travel that has gone nowhere: a smooth change - a wave, a drift, a thing passing with no motion written - makes
// no such step, its turns being its smallest steps). Ended by a step ONE WAY that explains what is held (as large as half the
// history's distance outside this frame's box: the scene changed), or by the pixel moving. And it LAPSES when no step has
// brought the luminance back for a jitter cycle and a half: a thin thing gone - a light put out, with the pixel handed the
// same dark as on every frame that missed it - leaves no line fading behind it.
// ITS FIRST WRITING (the range a history is held to is the cycle's: the least and the most the neighbourhood had shown over
// thirty-two frames, carried by the reprojection) held the flash - 12.2 flicks a frame to 3.4 - and GHOSTED IN A TURN (a
// doubled dome, a tank in stripes: a moving pixel's remembered range is stale), measured the same night. A moving pixel is
// held by nothing here: it is drawn exactly as before this patch.
// IT STANDS IN #113'S PLACE (A THIN THING SEEN IS HELD UNTIL IT IS SEEN AGAIN, 11-15): that held a pixel's history unclipped
// for twenty-four frames where the sample met geometry proud of its neighbours' plane IN DEPTH - never a bright sliver on a
// smooth rim, which is what flashed - and held it through motion.
#define SWAY_KEEP 0.75 // each frame keeps three quarters of the travel before it: a memory of about four frames
#define STILL_TEXELS 0.25 // a pixel moving this far a frame, or its history, is not still
#define SWAY_SHARE 0.4 // a step is the luminance's own doing where it is this share of the travel
#define HOLD_FRAMES 24.0 // a step straight back holds the pixel this many frames: a jitter cycle and a half
#define HELD_FRAMES_MOST 63.0 // a held pixel is averaged over as many frames as it has been held, up to this

// LONGSHOT [patch] #133 A MOVING PIXEL IS NOT BOX-BLURRED (11-28; the director: "sometimes when i move my camera quicly btw i see
// enitre thing blur like ships"). Measured (game/tests/court_glints.gd THE TURN at three speeds, takes turn0 and turn1: the eye
// swung about a craft at 2, 6 and 12 degrees a frame, the last moving frame's detail on the craft's own pixels against the same
// pose at rest): the filter kept 0.75 / 0.91 / 0.82 of the still picture's detail. Two things, read apart in one take:
// THE CLIP BOX WAS SHUT BY THE MOTION (in clip_history_3x3, above): with it never shut the middle and the quick swing keep
// 1.00 and 1.08. AND A MOVING PIXEL TOOK NO MORE OF ITS FRAME THAN A STILL ONE - a sixteenth, and a quarter of that where it
// disagreed with its history (the flicker guard, which in motion reads the motion itself as flicker): with the frame's share
// rising from the sixteenth to a quarter as the pixel's motion rises from half a texel to eight a frame, and the guard a still
// pixel's alone, the slow swing keeps 0.83 where it kept 0.75. Both: 0.83 / 1.00 / 1.06, no trail in the frames (unfiltered
// the measure reads 1.4: what is over one is an edge's stair in motion). A still pixel is drawn as [patch] #132 left it.
#define MOVING_SHARE_MOST 0.25 // the frame's share of a pixel moving MOVING_TEXELS a frame or more
#define MOVING_TEXELS 8.0

// This is "velocity disocclusion" as described by https://www.elopezr.com/temporal-aa-and-the-quest-for-the-holy-trail/.
// We use texel space, so our scale and threshold differ.
float get_factor_disocclusion(vec2 uv_reprojected, vec2 velocity) {
	vec2 velocity_previous = imageLoad(last_velocity_buffer, ivec2(uv_reprojected * params.resolution)).xy;
	vec2 velocity_texels = velocity * params.resolution;
	vec2 prev_velocity_texels = velocity_previous * params.resolution;
	float disocclusion = length(prev_velocity_texels - velocity_texels) - params.disocclusion_threshold;
	return clamp(disocclusion * DISOCCLUSION_SCALE, 0.0, 1.0);
}

// (the resolved colour, and the pixel's state for the frame after: [patch] #132)
vec3 temporal_antialiasing(uvec2 pos_group_top_left, uvec2 pos_group, uvec2 pos_screen, vec2 uv, sampler2D tex_history, out vec4 r_sway) {
	// Get the velocity of the current pixel
	vec2 velocity = imageLoad(velocity_buffer, ivec2(pos_screen)).xy;

	// Get reprojected uv
	vec2 uv_reprojected = uv + velocity;

	// Get input color (a number of the buffer: [patch] #108)
	vec3 color_input = finite_color(load_color(pos_group));

	// Get history color (catmull-rom reduces a lot of the blurring that you get under motion)
	vec3 color_history = finite_color(sample_catmull_rom_9(tex_history, uv_reprojected, params.resolution).rgb);

	// Clip history to the neighbourhood of the current sample (fixes a lot of the ghosting).
	// (The closest pixel's velocity was fetched here for the box's size alone: read for nothing since [patch] #133.)
	vec3 color_history_kept = color_history; // (the history as it was kept: what a held pixel keeps, [patch] #132)
	color_history = clip_history_3x3(pos_group, color_history);

	// If re-projected UV is out of screen, converge to current color immediately.
	float factor_screen = any(lessThan(uv_reprojected, vec2(0.0))) || any(greaterThan(uv_reprojected, vec2(1.0))) ? 1.0 : 0.0;

	// Increase blend factor when there is disocclusion (fixes a lot of the remaining ghosting).
	float factor_disocclusion = get_factor_disocclusion(uv_reprojected, velocity);

	// LONGSHOT [patch] #132 A STILL PIXEL THAT GOES BACK AND FORTH KEEPS ITS HISTORY (the law above).
	// STILL: on the screen, not uncovered, a state kept for it, and neither this pixel nor its history moving. (The state is read
	// at its own texel, never between two: it is a still pixel's, and two of its numbers share a channel)
	vec4 sway_was = texelFetch(sway_buffer, clamp(ivec2(uv_reprojected * params.resolution), ivec2(0), ivec2(params.resolution) - ivec2(1)), 0);
	vec2 velocity_was = imageLoad(last_velocity_buffer, ivec2(uv_reprojected * params.resolution)).xy;
	float moved = max(length(velocity * params.resolution), length(velocity_was * params.resolution));
	float at_rest = 1.0 - smoothstep(STILL_TEXELS * 0.2, STILL_TEXELS, moved);
	float still = (1.0 - factor_screen) * (1.0 - factor_disocclusion) * at_rest * step(0.00005, sway_was.r);
	// THE HANDED LUMINANCE'S TRAVEL over the last few frames, its net travel, and this frame's share of the travel
	float lum_now = lum_bounded(color_input);
	float step_now = (lum_now - sway_was.r) * still;
	float travel = sway_was.g * SWAY_KEEP * still + abs(step_now);
	float net = sway_was.b * SWAY_KEEP * still + step_now;
	float share = travel > 1.0e-6 ? abs(step_now) / travel : 0.0;
	float nowhere = travel > 1.0e-6 ? 1.0 - abs(net) / travel : 0.0;
	// (what is held: how far the history as it was kept lies outside this frame's box)
	float held_excess = abs(lum_bounded(color_history_kept) - lum_bounded(color_history));
	// THE HOLD begun, ended, lapsing (the law above); the frames it has stood, for the average
	float hold_left = floor(sway_was.a);
	float held_frames = fract(sway_was.a) * 64.0;
	if (still < 0.5) {
		hold_left = 0.0;
		held_frames = 0.0;
	} else if (share >= SWAY_SHARE && nowhere >= 0.4) {
		hold_left = HOLD_FRAMES;
	} else if (share >= SWAY_SHARE && nowhere < 0.2 && abs(step_now) >= 0.5 * held_excess) {
		hold_left = 0.0;
	} else {
		hold_left = max(hold_left - 1.0, 0.0);
	}
	float hold = hold_left > 0.5 ? still : 0.0;
	color_history = mix(color_history, color_history_kept, hold);
	held_frames = min(held_frames + (hold > 0.5 ? 1.0 : 0.0), HELD_FRAMES_MOST);
	r_sway = vec4(lum_now, travel, net, hold_left + held_frames / 64.0);

	// Compute blend factor
	// We want to be able to accumulate as many jitter samples as we generated, that is, 16 - and a held pixel as many frames as
	// it has been held ([patch] #132: at a sixteenth a frame the line a thing thinner than a pixel draws rose and fell with the
	// jitter's cycle, 39 to 71 of 255)
	float blend_factor = 1.0 / clamp(held_frames, 16.0, HELD_FRAMES_MOST);
	{
		// Add to the blend factor
		blend_factor = clamp(blend_factor + factor_screen + factor_disocclusion, 0.0, 1.0);
	}

	// Resolve
	vec3 color_resolved = vec3(0.0);
	{
		// Tonemap (the clipped history lies within its neighbourhood's own range: [patch] #108)
		color_history = to_bounded(color_history);
		color_input = to_bounded(color_input);

		// Reduce flickering
		float lum_color = luminance(color_input);
		float lum_history = luminance(color_history);
		float diff = abs(lum_color - lum_history) / max(lum_color, max(lum_history, 1.001));
		// LONGSHOT [patch] #10 THE STEADY LIGHT CONVERGES: the guard weighed the blend by (1 - diff)^2, nought for a total
		// disagreement, so a pixel whose history was dark never took a bright input and kept not taking it every frame -
		// the centre of every bright point (a star, a sun's point under a pixel, a glint on a hull) drew black while its
		// skirt, a small disagreement, converged. A one-frame outlier is what the guard is for, and the variance clipping
		// above already pulls such a history back into its neighbourhood on the next frame. A half-way disagreement is
		// flicker (a thin bright feature alternating under the jitter: the same quarter weight at diff 0.5 as before); a
		// total one is a change, and a change converges at the blend's own rate
		float steady = 1.0 - 0.75 * 4.0 * diff * (1.0 - diff);
		// (IT IS WHAT KEEPS A LINE THINNER THAN A PIXEL STILL, [patch] #132: a sample that meets it, a half-way disagreement with
		// the line's own running mean, enters at a quarter of the blend. Without it, every sample at the blend's whole
		// sixteenth, such lines swung with the jitter's cycle - measured 11-15 on #113's held pixels: the worst tiles 5.6, 7.3
		// and 10.4 per cent against 1.8 and 2.5 with it.)
		// LONGSHOT [patch] #133 A MOVING PIXEL TAKES MORE OF ITS FRAME (the law above the function): the guard is a still pixel's
		// - a moving pixel's disagreement with its history is the motion's, never a flicker - and the frame's share rises with
		// the motion
		steady = mix(1.0, steady, at_rest);
		blend_factor *= steady;
		blend_factor = max(blend_factor, mix(RPC_16, MOVING_SHARE_MOST, smoothstep(0.5, MOVING_TEXELS, moved)) * (1.0 - at_rest));

		// LONGSHOT [patch] #25 THE SETTLED GAS STANDS: a layer settled by its own history on the pixels' centres (the exhaust's gas: its
		// own motion, its own jitter undone) is kept as it stands, its share of the pixel its opacity - settled again here by the motion
		// of the surface behind it, it smeared over the ground and the sky as it moved across them, sixteen frames deep
		blend_factor = max(blend_factor, clamp(textureLod(settled_buffer, uv, 0.0).a, 0.0, 1.0));

		// Lerp/blend
		color_resolved = mix(color_history, color_input, blend_factor);

		// Out of the bounded space, under the buffer's top
		color_resolved = from_bounded(color_resolved);
	}

	return color_resolved;
}

void main() {
	populate_group_shared_memory(gl_WorkGroupID.xy, gl_LocalInvocationIndex);

	// Out of bounds check
	if (any(greaterThanEqual(vec2(gl_GlobalInvocationID.xy), params.resolution))) {
		return;
	}

	const uvec2 pos_group = gl_LocalInvocationID.xy;
	const uvec2 pos_group_top_left = gl_WorkGroupID.xy * kGroupSize - kBorderSize;
	const uvec2 pos_screen = gl_GlobalInvocationID.xy;
	const vec2 uv = (gl_GlobalInvocationID.xy + 0.5f) / params.resolution;

	vec4 sway;
	vec3 result = temporal_antialiasing(pos_group_top_left, pos_group, pos_screen, uv, history_buffer, sway);
	imageStore(output_buffer, ivec2(gl_GlobalInvocationID.xy), vec4(result, 1.0));
	imageStore(sway_output, ivec2(gl_GlobalInvocationID.xy), sway); // ([patch] #132)
}
