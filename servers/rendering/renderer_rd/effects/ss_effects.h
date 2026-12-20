/**************************************************************************/
/*  ss_effects.h                                                          */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "servers/rendering/renderer_rd/pipeline_deferred_rd.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection_downsample.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection_filter.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection_hiz.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection_resolve.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_shadows.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ss_effects_downsample.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssil.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssil_blur.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssil_importance_map.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssil_interleave.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/subsurface_scattering.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/xe_gtao_denoise.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/xe_gtao_main.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/xe_gtao_prefilter_depths.glsl.gen.h"

#define RB_SCOPE_SSLF SNAME("rb_sslf")
#define RB_SCOPE_SSDS SNAME("rb_ssds")
#define RB_SCOPE_SSIL SNAME("rb_ssil")
#define RB_SCOPE_SSAO SNAME("rb_ssao")
#define RB_SCOPE_SSR SNAME("rb_ssr")
#define RB_SCOPE_SS_SHADOWS SNAME("rb_ss_shadows") // LONGSHOT patch #148: the screen-space shadows' term (RB_FINAL), a layer a light and view

#define RB_LINEAR_DEPTH SNAME("linear_depth")
#define RB_FINAL SNAME("final")
#define RB_LAST_FRAME SNAME("last_frame")
#define RB_DEINTERLEAVED SNAME("deinterleaved")
#define RB_DEINTERLEAVED_PONG SNAME("deinterleaved_pong")
#define RB_EDGES SNAME("edges")
#define RB_IMPORTANCE_MAP SNAME("importance_map")
#define RB_IMPORTANCE_PONG SNAME("importance_pong")
// LONGSHOT patch #147: XeGTAO's working textures (its edges are RB_EDGES, its output RB_FINAL)
#define RB_XE_GTAO_DEPTHS SNAME("xe_gtao_depths")
#define RB_XE_GTAO_AO_TERM SNAME("xe_gtao_ao_term")
#define RB_XE_GTAO_AO_TERM_PONG SNAME("xe_gtao_ao_term_pong")

#define RB_NORMAL_ROUGHNESS SNAME("normal_roughness")
#define RB_HIZ SNAME("hiz")
#define RB_SSR SNAME("ssr")
#define RB_MIP_LEVEL SNAME("mip_level")

class RenderSceneBuffersRD;

namespace RendererRD {

class CopyEffects;

class SSEffects {
private:
	static SSEffects *singleton;

public:
	static SSEffects *get_singleton() { return singleton; }

	SSEffects();
	~SSEffects();

	/* Last Frame */

	void allocate_last_frame_buffer(Ref<RenderSceneBuffersRD> p_render_buffers, bool p_use_ssil, bool p_use_ssr);
	void copy_internal_texture_to_last_frame(Ref<RenderSceneBuffersRD> p_render_buffers, CopyEffects &p_copy_effects);

	/* SS Downsampler */

	void downsample_depth(Ref<RenderSceneBuffersRD> p_render_buffers, uint32_t p_view, const Projection &p_projection);

	/* SSIL */
	void ssil_set_quality(RSE::EnvironmentSSILQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to);

	struct SSILRenderBuffers {
		bool half_size = false;
		int buffer_width;
		int buffer_height;
		int half_buffer_width;
		int half_buffer_height;
	};

	struct SSILSettings {
		float radius = 1.0;
		float intensity = 2.0;
		float sharpness = 0.98;
		float normal_rejection = 1.0;

		Size2i full_screen_size;
	};

	void ssil_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSILRenderBuffers &p_ssil_buffers, const SSILSettings &p_settings);
	void screen_space_indirect_lighting(Ref<RenderSceneBuffersRD> p_render_buffers, SSILRenderBuffers &p_ssil_buffers, uint32_t p_view, RID p_normal_buffer, const Projection &p_projection, const Projection &p_last_projection, const SSILSettings &p_settings);

	/* SSAO */
	// LONGSHOT patch #147, THE AMBIENT OCCLUSION IS XeGTAO: Intel's XeGTAO 1.30 (MIT; GameTechDev/XeGTAO at a5b1686), the
	// ground-truth ambient occlusion of Jimenez et al. 2016, pass for pass - the depths' five levels, the main pass at the
	// frame's full internal size, the edge-aware denoise - in the place of ASSAO. The quality is the reference's four levels
	// (Very Low and Low are both its Low), the denoise its zero to three passes.
	void ssao_set_quality(RSE::EnvironmentSSAOQuality p_quality, int p_denoise_passes);
	// the depths' five levels ask sixteen texels of the frame's longer side: a frame under that has no ambient occlusion
	static bool ssao_fits(const Size2i &p_size);

	struct SSAOSettings {
		float radius = 0.5; // XeGTAO's Radius: the world (view) space size of the occlusion sphere
		float power = 1.0; // a plain exponent on the final visibility (XeGTAO's FinalValuePower; the visibility bitmask needs none: one)
		float thickness = 0.25; // LONGSHOT patch #149: the visibility bitmask's constant thickness behind a sample, in view-space units
		bool temporal = false; // the frame has a temporal filter: the noise moves a frame (XeGTAO's NoiseIndex)
		uint64_t frame = 0; // the frame's number (the reference's frameCounter), read where the frame has a temporal filter

		Size2i full_screen_size;
	};

	void ssao_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, const SSAOSettings &p_settings);
	void generate_ssao(Ref<RenderSceneBuffersRD> p_render_buffers, uint32_t p_view, RID p_normal_buffer, const Projection &p_projection, const SSAOSettings &p_settings);

	/* Screen Space Reflection */
	void ssr_set_half_size(bool p_half_size);

	struct SSRRenderBuffers {
		Size2i size;
		uint32_t mipmaps = 1;
		bool half_size = false;
	};

	void ssr_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSRRenderBuffers &p_ssr_buffers, const RD::DataFormat p_color_format);
	void screen_space_reflection(Ref<RenderSceneBuffersRD> p_render_buffers, SSRRenderBuffers &p_ssr_buffers, const RID *p_normal_roughness_slices, int p_max_steps, float p_fade_in, float p_fade_out, float p_tolerance, const Projection *p_projections, const Projection *p_reprojections, const Vector3 *p_eye_offsets, RendererRD::CopyEffects &p_copy_effects);

	/* Screen Space Shadows */
	// LONGSHOT patch #148, SCREEN-SPACE SHADOWS: Bend Studio's (bend_sss_cpu.h, bend_sss_gpu.h; Sony Interactive Entertainment 2023,
	// Apache License 2.0), converted one to one. For a light: its dispatch list built from where it stands on the screen, and one
	// compute program run a dispatch - wavefronts of 64 threads walking the depth buffer toward the light - writing an 8-bit term
	// the scene shader takes with the light's shadow maps. The term is one array texture, a layer a light and view.
	void screen_space_shadows_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, uint32_t p_light_count);
	// p_light: the light's homogeneous place in the VIEW's space - a direction to it with w nought, a position with w one
	void screen_space_shadows(Ref<RenderSceneBuffersRD> p_render_buffers, uint32_t p_view, uint32_t p_layer, const Vector4 &p_light, const Projection &p_projection);

	/* subsurface scattering */
	void sss_set_quality(RSE::SubSurfaceScatteringQuality p_quality);
	RSE::SubSurfaceScatteringQuality sss_get_quality() const;
	void sss_set_scale(float p_scale, float p_depth_scale);

	void sub_surface_scattering(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_diffuse, RID p_depth, const Projection &p_camera, const Size2i &p_screen_size);

private:
	/* Settings */

	RSE::EnvironmentSSAOQuality ssao_quality = RSE::ENV_SSAO_QUALITY_MEDIUM;
	int ssao_denoise_passes = 1;

	RSE::EnvironmentSSILQuality ssil_quality = RSE::ENV_SSIL_QUALITY_MEDIUM;
	bool ssil_half_size = false;
	float ssil_adaptive_target = 0.5;
	int ssil_blur_passes = 4;
	float ssil_fadeout_from = 50.0;
	float ssil_fadeout_to = 300.0;

	bool ssr_half_size = false;

	RSE::SubSurfaceScatteringQuality sss_quality = RSE::SUB_SURFACE_SCATTERING_QUALITY_MEDIUM;
	float sss_scale = 0.05;
	float sss_depth_scale = 0.01;

	/* SS Downsampler */

	struct SSEffectsDownsamplePushConstant {
		float pixel_size[2];
		float z_far;
		float z_near;
		uint32_t orthogonal;
		float radius_sq;
		uint32_t pad[2];
	};

	enum SSEffectsMode {
		SS_EFFECTS_DOWNSAMPLE,
		SS_EFFECTS_DOWNSAMPLE_HALF_RES,
		SS_EFFECTS_DOWNSAMPLE_MIPMAP,
		SS_EFFECTS_DOWNSAMPLE_MIPMAP_HALF_RES,
		SS_EFFECTS_DOWNSAMPLE_HALF,
		SS_EFFECTS_DOWNSAMPLE_HALF_RES_HALF,
		SS_EFFECTS_MAX
	};

	struct SSEffectsGatherConstants {
		float rotation_matrices[80]; //5 vec4s * 4
	};

	struct SSEffectsShader {
		SSEffectsDownsamplePushConstant downsample_push_constant;
		SsEffectsDownsampleShaderRD downsample_shader;
		RID downsample_shader_version;
		bool used_half_size_last_frame = false;
		bool used_mips_last_frame = false;

		RID gather_constants_buffer;

		RID mirror_sampler;

		PipelineDeferredRD pipelines[SS_EFFECTS_MAX];
	} ss_effects;

	/* SSIL */

	enum SSILMode {
		SSIL_GATHER,
		SSIL_GATHER_BASE,
		SSIL_GATHER_ADAPTIVE,
		SSIL_GENERATE_IMPORTANCE_MAP,
		SSIL_PROCESS_IMPORTANCE_MAPA,
		SSIL_PROCESS_IMPORTANCE_MAPB,
		SSIL_BLUR_PASS,
		SSIL_BLUR_PASS_SMART,
		SSIL_BLUR_PASS_WIDE,
		SSIL_INTERLEAVE,
		SSIL_INTERLEAVE_SMART,
		SSIL_INTERLEAVE_HALF,
		SSIL_MAX
	};

	struct SSILGatherPushConstant {
		int32_t screen_size[2];
		int pass;
		int quality;

		float half_screen_pixel_size[2];
		float half_screen_pixel_size_x025[2];

		float NDC_to_view_mul[2];
		float NDC_to_view_add[2];

		float pad2[2];
		float z_near;
		float z_far;

		float radius;
		float intensity;
		int size_multiplier;
		int pad;

		float fade_out_mul;
		float fade_out_add;
		float normal_rejection_amount;
		float inv_radius_near_limit;

		uint32_t is_orthogonal;
		float neg_inv_radius;
		float load_counter_avg_div;
		float adaptive_sample_limit;

		int32_t pass_coord_offset[2];
		float pass_uv_offset[2];
	};

	struct SSILImportanceMapPushConstant {
		float half_screen_pixel_size[2];
		float intensity;
		float pad;
	};

	struct SSILBlurPushConstant {
		float edge_sharpness;
		float pad;
		float half_screen_pixel_size[2];
	};

	struct SSILInterleavePushConstant {
		float inv_sharpness;
		uint32_t size_modifier;
		float pixel_size[2];
	};

	struct SSILProjectionUniforms {
		float inv_last_frame_projection_matrix[16];
	};

	struct SSIL {
		SSILGatherPushConstant gather_push_constant;
		SsilShaderRD gather_shader;
		RID gather_shader_version;
		RID projection_uniform_buffer;

		SSILImportanceMapPushConstant importance_map_push_constant;
		SsilImportanceMapShaderRD importance_map_shader;
		RID importance_map_shader_version;
		RID importance_map_load_counter;
		RID counter_uniform_set;

		SSILBlurPushConstant blur_push_constant;
		SsilBlurShaderRD blur_shader;
		RID blur_shader_version;

		SSILInterleavePushConstant interleave_push_constant;
		SsilInterleaveShaderRD interleave_shader;
		RID interleave_shader_version;

		PipelineDeferredRD pipelines[SSIL_MAX];
	} ssil;

	void gather_ssil(RD::ComputeListID p_compute_list, const RID *p_ssil_slices, const RID *p_edges_slices, const SSILSettings &p_settings, bool p_adaptive_base_pass, RID p_gather_uniform_set, RID p_importance_map_uniform_set, RID p_projection_uniform_set);

	/* SSAO: XeGTAO (LONGSHOT patch #147) */

	enum XeGTAOMode {
		XE_GTAO_PREFILTER_DEPTHS,
		XE_GTAO_MAIN_LOW,
		XE_GTAO_MAIN_MEDIUM,
		XE_GTAO_MAIN_HIGH,
		XE_GTAO_MAIN_ULTRA,
		XE_GTAO_DENOISE,
		XE_GTAO_DENOISE_LAST,
		XE_GTAO_MAX
	};

	// XeGTAO.h's struct GTAOConstants, member for member (shaders/effects/xe_gtao_inc.glsl holds the shader's side);
	// the reference's Padding0 carries the engine's own word for an orthogonal camera
	struct XeGTAOConstants {
		int32_t viewport_size[2];
		float viewport_pixel_size[2];

		float depth_unpack_consts[2];
		float camera_tan_half_fov[2];

		float ndc_to_view_mul[2];
		float ndc_to_view_add[2];

		float ndc_to_view_mul_x_pixel_size[2];
		float effect_radius;
		float effect_falloff_range;

		float radius_multiplier;
		uint32_t is_orthogonal;
		float final_value_power;
		float denoise_blur_beta;

		float sample_distribution_power;
		float thickness; // (the reference's ThinOccluderCompensation: LONGSHOT patch #149, the visibility bitmask's thickness)
		float depth_mip_sampling_offset;
		int32_t noise_index;
	};

	struct XeGTAO {
		XeGTAOConstants constants;

		XeGtaoPrefilterDepthsShaderRD prefilter_shader;
		RID prefilter_shader_version;

		XeGtaoMainShaderRD main_shader;
		RID main_shader_version;

		XeGtaoDenoiseShaderRD denoise_shader;
		RID denoise_shader_version;

		RID point_clamp_sampler; // the reference's g_samplerPointClamp
		RID hilbert_lut; // the reference's 64 x 64 table of XeGTAO::HilbertIndex

		PipelineDeferredRD pipelines[XE_GTAO_MAX];
	} ssao;

	/* Screen Space Shadows (LONGSHOT patch #148) */

	// bend_sss_gpu.h's DispatchParameters, as shaders/effects/screen_space_shadows.glsl declares them
	struct ScreenSpaceShadowsPushConstant {
		float light_coordinate[4];

		int32_t wave_offset[2];
		float inv_depth_texture_size[2];

		float surface_thickness;
		float bilinear_threshold;
		float shadow_contrast;
		float far_depth_value;

		float near_depth_value;
		uint32_t ignore_edge_pixels;
		uint32_t use_precision_offset;
		uint32_t bilinear_sampling_offset_mode;
	};

	struct ScreenSpaceShadows {
		ScreenSpaceShadowsPushConstant push_constant;

		ScreenSpaceShadowsShaderRD shader;
		RID shader_version;
		PipelineDeferredRD pipeline;

		RID point_border_sampler; // the original's PointBorderSampler: point, clamped to a border of the far depth

		// the original's three numbers that "will require manual tuning" (rendering/lights_and_shadows/screen_space_shadows/)
		float surface_thickness = 0.005;
		float bilinear_threshold = 0.02;
		float shadow_contrast = 4.0;
	} ss_shadows;

	/* Screen Space Reflection */

	enum ScreenSpaceReflectionDownsampleMode {
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_DEFAULT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_WIDTH,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_HEIGHT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_WIDTH_AND_HEIGHT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MAX
	};

	struct ScreenSpaceReflectionDownsamplePushConstant {
		int32_t screen_size[2];
		int32_t pad[2];
	};

	enum ScreenSpaceReflectionHizMode {
		SCREEN_SPACE_REFLECTION_HIZ_DEFAULT,
		SCREEN_SPACE_REFLECTION_HIZ_ODD_WIDTH,
		SCREEN_SPACE_REFLECTION_HIZ_ODD_HEIGHT,
		SCREEN_SPACE_REFLECTION_HIZ_ODD_WIDTH_AND_HEIGHT,
		SCREEN_SPACE_REFLECTION_HIZ_MAX
	};

	struct ScreenSpaceReflectionHizPushConstant {
		int32_t screen_size[2];
		int32_t pad[2];
	};

	struct ScreenSpaceReflectionSceneData {
		float projection[2][16];
		float inv_projection[2][16];
		float reprojection[2][16];
		float eye_offset[2][4];
	};

	struct ScreenSpaceReflectionPushConstant {
		int32_t screen_size[2];
		int32_t mipmaps;
		int32_t num_steps;
		float distance_fade;
		float curve_fade_in;
		float depth_tolerance;
		int32_t orthogonal;
		uint32_t view_index;
		int32_t pad[3];
	};

	struct ScreenSpaceReflectionFilterPushConstant {
		int32_t screen_size[2];
		uint32_t mip_level;
		int32_t pad;
	};

	struct ScreenSpaceReflectionResolvePushConstant {
		int32_t screen_size[2];
		int32_t pad[2];
	};

	struct ScreenSpaceReflection {
		ScreenSpaceReflectionDownsampleShaderRD downsample_shader;
		RID downsample_shader_version;
		PipelineDeferredRD downsample_pipelines[SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MAX];

		ScreenSpaceReflectionHizShaderRD hiz_shader;
		RID hiz_shader_version;
		PipelineDeferredRD hiz_pipelines[SCREEN_SPACE_REFLECTION_HIZ_MAX];

		ScreenSpaceReflectionShaderRD ssr_shader;
		RID ssr_shader_version;
		PipelineDeferredRD ssr_pipeline;
		RID ubo;

		ScreenSpaceReflectionFilterShaderRD filter_shader;
		RID filter_shader_version;
		PipelineDeferredRD filter_pipeline;

		ScreenSpaceReflectionResolveShaderRD resolve_shader;
		RID resolve_shader_version;
		PipelineDeferredRD resolve_pipeline;
	} ssr;

	/* Subsurface scattering */

	enum SSSMode {
		SUBSURFACE_SCATTERING_MODE_LOW_QUALITY,
		SUBSURFACE_SCATTERING_MODE_MEDIUM_QUALITY,
		SUBSURFACE_SCATTERING_MODE_HIGH_QUALITY,
		SUBSURFACE_SCATTERING_MODE_MAX
	};

	struct SubSurfaceScatteringPushConstant {
		int32_t screen_size[2];
		float camera_z_far;
		float camera_z_near;

		uint32_t vertical;
		uint32_t orthogonal;
		float unit_size;
		float scale;

		float depth_scale;
		uint32_t pad[3];
	};

	struct SubSurfaceScattering {
		SubSurfaceScatteringPushConstant push_constant;
		SubsurfaceScatteringShaderRD shader;
		RID shader_version;
		PipelineDeferredRD pipelines[SUBSURFACE_SCATTERING_MODE_MAX];
	} sss;
};

} // namespace RendererRD
