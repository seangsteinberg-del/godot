/**************************************************************************/
/*  fsr3.h                                                                */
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

// LONGSHOT patch #139 THE PICTURE'S ONE TEMPORAL FILTER IS AMD'S FSR 3.1.4, COPIED WHOLE (12-17; the director: "read the papers and copy it one
// to one"). The upscaler of FidelityFX SDK 1.1.4 stands in thirdparty/amd-fsr3 as AMD shipped it; this is the glue between it and the
// RenderingDevice, in the place of the engine's glue to FSR 2.2.1. At a scale of one it is AMD's Native AA: the filter of a full-size picture.

#include "servers/rendering/renderer_rd/shaders/effects/fsr3/fsr3_accumulate_pass.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/fsr3/fsr3_luma_instability_pass.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/fsr3/fsr3_luma_pyramid_pass.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/fsr3/fsr3_prepare_inputs_pass.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/fsr3/fsr3_prepare_reactivity_pass.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/fsr3/fsr3_rcas_pass.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/fsr3/fsr3_shading_change_pass.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/fsr3/fsr3_shading_change_pyramid_pass.glsl.gen.h"

#include <thirdparty/amd-fsr3/include/FidelityFX/host/ffx_fsr3upscaler.h>

namespace RendererRD {

class FSR3Effect;

class FSR3Context {
public:
	static constexpr uint32_t MOST_TEXTURES = 16; // the most textures a pass reads, and the most images it writes
	static constexpr uint32_t MOST_CONSTANTS = 3; // the constant blocks a frame stages: the filter's, the pyramid's, the sharpening's
	static constexpr uint32_t CONSTANT_BYTES = 256; // the room of each
	static constexpr uint32_t UBO_RING = 64; // the constant buffers in turn: a frame's passes take under twenty

	// a texture the filter knows by its place in this list: its own, or one of the frame's, let go when the frame is filtered
	struct Resource {
		RID rid;
		FfxResourceDescription description = {};
		LocalVector<RID> levels; // one view a mip level, where an image of several is written a level at a time
		bool of_the_frame = false;
	};

	struct Job {
		FfxGpuJobType type = FFX_GPU_JOB_COMPUTE;
		// a clear
		FfxResourceInternal target = {};
		Color color;
		// a dispatch
		uint32_t pass = 0;
		uint32_t groups[3] = {};
		FfxResourceInternal read[MOST_TEXTURES] = {};
		FfxResourceInternal written[MOST_TEXTURES] = {};
		uint32_t written_level[MOST_TEXTURES] = {};
		FfxConstantBuffer constants[MOST_CONSTANTS] = {};
	};

	FSR3Effect *effect = nullptr;
	LocalVector<Resource> resources;
	LocalVector<uint32_t> free_places;
	LocalVector<Job> jobs;
	uint32_t staged[MOST_CONSTANTS * 2][CONSTANT_BYTES / sizeof(uint32_t)] = {};
	uint32_t staged_next = 0;
	RID ubo_ring[UBO_RING];
	uint32_t ubo_next = 0;

	// the three textures AMD's frame generation would share: the application's to make
	RID dilated_depth;
	RID dilated_motion;
	RID previous_depth;

	FfxFsr3UpscalerContext context = {};
	bool made = false;

	uint32_t place(RID p_rid, const FfxResourceDescription &p_description, bool p_of_the_frame);
	void let_go(uint32_t p_place);

	~FSR3Context();
};

class FSR3Effect {
public:
	struct Binding {
		uint32_t slot = 0;
		const wchar_t *name = nullptr;
	};

	struct Pass {
		ShaderRD *shader = nullptr;
		RID version;
		uint32_t variant = 0;
		RID shader_rid;
		RID pipeline;
		LocalVector<Binding> read;
		LocalVector<Binding> written;
		LocalVector<Binding> constants;
	};

	struct Parameters {
		FSR3Context *context = nullptr;
		Size2i internal_size;
		Size2i target_size;
		RID color;
		RID depth;
		RID velocity;
		RID reactive; // the share of a pixel's old picture that is not to be trusted: what is see-through, by its opacity
		RID composition; // a weaker word for the same (AMD's transparency and composition mask); none where null
		RID output;
		float z_near = 0.0f;
		float z_far = 0.0f;
		float fovy_rad = 0.0f;
		Vector2 jitter; // in pixels of the internal size
		float delta_ms = 0.0f;
		float sharpness = 0.0f;
		float pre_exposure = 1.0f; // the lift every light of this frame was drawn at
		bool reset = false;
	};

	Pass passes[FFX_FSR3UPSCALER_PASS_COUNT];
	RID point_clamp;
	RID linear_clamp;
	bool half_floats = false;

	FSR3Context *create_context(Size2i p_internal_size, Size2i p_target_size);
	void upscale(const Parameters &p_params);

	FSR3Effect();
	~FSR3Effect();

private:
	void _add_pass(FfxFsr3UpscalerPass p_pass, ShaderRD *p_shader, bool p_halves, std::initializer_list<Binding> p_read, std::initializer_list<Binding> p_written, std::initializer_list<Binding> p_constants);

	struct {
		Fsr3PrepareInputsPassShaderRD prepare_inputs;
		Fsr3LumaPyramidPassShaderRD luma_pyramid;
		Fsr3ShadingChangePyramidPassShaderRD shading_change_pyramid;
		Fsr3ShadingChangePassShaderRD shading_change;
		Fsr3PrepareReactivityPassShaderRD prepare_reactivity;
		Fsr3LumaInstabilityPassShaderRD luma_instability;
		Fsr3AccumulatePassShaderRD accumulate;
		Fsr3RcasPassShaderRD rcas;
	} shaders;
};

} // namespace RendererRD
