/**************************************************************************/
/*  fsr3.cpp                                                              */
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

#include "fsr3.h"

#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

#include <FidelityFX/host/ffx_fsr3upscaler.h>

#include <cwchar>

namespace RendererRD {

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

static_assert(FSR3Effect::PASSES == FFX_FSR3UPSCALER_PASS_COUNT);

} // namespace RendererRD

using namespace RendererRD;

static RD::DataFormat ffx_surface_format_to_rd_format(FfxSurfaceFormat p_format) {
	switch (p_format) {
		case FFX_SURFACE_FORMAT_R32G32B32A32_TYPELESS:
			return RD::DATA_FORMAT_R32G32B32A32_SFLOAT;
		case FFX_SURFACE_FORMAT_R32G32B32A32_FLOAT:
			return RD::DATA_FORMAT_R32G32B32A32_SFLOAT;
		case FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT:
			return RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		case FFX_SURFACE_FORMAT_R32G32_FLOAT:
			return RD::DATA_FORMAT_R32G32_SFLOAT;
		case FFX_SURFACE_FORMAT_R32_UINT:
			return RD::DATA_FORMAT_R32_UINT;
		case FFX_SURFACE_FORMAT_R8G8B8A8_TYPELESS:
			return RD::DATA_FORMAT_R8G8B8A8_UNORM;
		case FFX_SURFACE_FORMAT_R8G8B8A8_UNORM:
			return RD::DATA_FORMAT_R8G8B8A8_UNORM;
		case FFX_SURFACE_FORMAT_R11G11B10_FLOAT:
			return RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32;
		case FFX_SURFACE_FORMAT_R16G16_FLOAT:
			return RD::DATA_FORMAT_R16G16_SFLOAT;
		case FFX_SURFACE_FORMAT_R16G16_UINT:
			return RD::DATA_FORMAT_R16G16_UINT;
		case FFX_SURFACE_FORMAT_R16_FLOAT:
			return RD::DATA_FORMAT_R16_SFLOAT;
		case FFX_SURFACE_FORMAT_R16_UINT:
			return RD::DATA_FORMAT_R16_UINT;
		case FFX_SURFACE_FORMAT_R16_UNORM:
			return RD::DATA_FORMAT_R16_UNORM;
		case FFX_SURFACE_FORMAT_R16_SNORM:
			return RD::DATA_FORMAT_R16_SNORM;
		case FFX_SURFACE_FORMAT_R8_UNORM:
			return RD::DATA_FORMAT_R8_UNORM;
		case FFX_SURFACE_FORMAT_R8_UINT:
			return RD::DATA_FORMAT_R8_UINT;
		case FFX_SURFACE_FORMAT_R8G8_UNORM:
			return RD::DATA_FORMAT_R8G8_UNORM;
		case FFX_SURFACE_FORMAT_R32_FLOAT:
			return RD::DATA_FORMAT_R32_SFLOAT;
		default:
			return RD::DATA_FORMAT_MAX;
	}
}

static FfxSurfaceFormat rd_format_to_ffx_surface_format(RD::DataFormat p_format) {
	switch (p_format) {
		case RD::DATA_FORMAT_R32G32B32A32_SFLOAT:
			return FFX_SURFACE_FORMAT_R32G32B32A32_FLOAT;
		case RD::DATA_FORMAT_R16G16B16A16_SFLOAT:
			return FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT;
		case RD::DATA_FORMAT_R32G32_SFLOAT:
			return FFX_SURFACE_FORMAT_R32G32_FLOAT;
		case RD::DATA_FORMAT_R32_UINT:
			return FFX_SURFACE_FORMAT_R32_UINT;
		case RD::DATA_FORMAT_R8G8B8A8_UNORM:
			return FFX_SURFACE_FORMAT_R8G8B8A8_UNORM;
		case RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32:
			return FFX_SURFACE_FORMAT_R11G11B10_FLOAT;
		case RD::DATA_FORMAT_R16G16_SFLOAT:
			return FFX_SURFACE_FORMAT_R16G16_FLOAT;
		case RD::DATA_FORMAT_R16G16_UINT:
			return FFX_SURFACE_FORMAT_R16G16_UINT;
		case RD::DATA_FORMAT_R16_SFLOAT:
			return FFX_SURFACE_FORMAT_R16_FLOAT;
		case RD::DATA_FORMAT_R16_UINT:
			return FFX_SURFACE_FORMAT_R16_UINT;
		case RD::DATA_FORMAT_R16_UNORM:
			return FFX_SURFACE_FORMAT_R16_UNORM;
		case RD::DATA_FORMAT_R16_SNORM:
			return FFX_SURFACE_FORMAT_R16_SNORM;
		case RD::DATA_FORMAT_R8_UNORM:
			return FFX_SURFACE_FORMAT_R8_UNORM;
		case RD::DATA_FORMAT_R8_UINT:
			return FFX_SURFACE_FORMAT_R8_UINT;
		case RD::DATA_FORMAT_R8G8_UNORM:
			return FFX_SURFACE_FORMAT_R8G8_UNORM;
		case RD::DATA_FORMAT_R32_SFLOAT:
			return FFX_SURFACE_FORMAT_R32_FLOAT;
		default:
			return FFX_SURFACE_FORMAT_UNKNOWN;
	}
}

static uint32_t ffx_usage_to_rd_usage_flags(uint32_t p_flags) {
	uint32_t ret = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;

	if (p_flags & FFX_RESOURCE_USAGE_RENDERTARGET) {
		ret |= RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;
	}

	if (p_flags & FFX_RESOURCE_USAGE_UAV) {
		ret |= RD::TEXTURE_USAGE_STORAGE_BIT;
		ret |= RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
		ret |= RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	}

	return ret;
}

// -- THE BACKEND: what AMD's code asks of a renderer, answered by the RenderingDevice ------------------------------------------------

static FSR3Context *context_of(FfxInterface *p_interface) {
	return reinterpret_cast<FSR3Context *>(p_interface->scratchBuffer);
}

uint32_t FSR3Context::place(RID p_rid, const FfxResourceDescription &p_description, bool p_of_the_frame) {
	uint32_t at;
	if (free_places.is_empty()) {
		at = resources.size();
		resources.resize(at + 1);
	} else {
		at = free_places[free_places.size() - 1];
		free_places.resize(free_places.size() - 1);
	}
	Resource &r = resources[at];
	r.rid = p_rid;
	r.description = p_description;
	r.levels.clear();
	r.of_the_frame = p_of_the_frame;
	return at;
}

void FSR3Context::let_go(uint32_t p_place) {
	resources[p_place] = Resource();
	free_places.push_back(p_place);
}

static FfxVersionNumber sdk_version_rd(FfxInterface *p_interface) {
	return FFX_SDK_MAKE_VERSION(FFX_SDK_VERSION_MAJOR, FFX_SDK_VERSION_MINOR, FFX_SDK_VERSION_PATCH);
}

static FfxErrorCode create_backend_context_rd(FfxInterface *p_interface, FfxEffect p_effect, FfxEffectBindlessConfig *p_bindless, FfxUInt32 *r_effect_id) {
	for (RID &ubo : context_of(p_interface)->ubo_ring) {
		ubo = RD::get_singleton()->uniform_buffer_create(FSR3Context::CONSTANT_BYTES);
		ERR_FAIL_COND_V(ubo.is_null(), FFX_ERROR_BACKEND_API_ERROR);
	}
	*r_effect_id = 0;
	return FFX_OK;
}

static FfxErrorCode destroy_backend_context_rd(FfxInterface *p_interface, FfxUInt32 p_effect_id) {
	for (RID &ubo : context_of(p_interface)->ubo_ring) {
		if (ubo.is_valid()) {
			RD::get_singleton()->free_rid(ubo);
			ubo = RID();
		}
	}
	return FFX_OK;
}

static FfxErrorCode device_capabilities_rd(FfxInterface *p_interface, FfxDeviceCapabilities *r_capabilities) {
	*r_capabilities = {};
	r_capabilities->maximumSupportedShaderModel = FFX_SHADER_MODEL_5_1;
	r_capabilities->waveLaneCountMin = 32;
	r_capabilities->waveLaneCountMax = 32;
	r_capabilities->fp16Supported = context_of(p_interface)->effect->half_floats;
	return FFX_OK;
}

static RID texture_of(const FfxCreateResourceDescription &p_description, FfxResourceDescription &r_made) {
	r_made = p_description.resourceDescription;
	ERR_FAIL_COND_V(r_made.type != FFX_RESOURCE_TYPE_TEXTURE2D, RID());
	if (r_made.mipCount == 0) {
		r_made.mipCount = uint32_t(1 + std::floor(std::log2(MAX(r_made.width, r_made.height)))); // (nought: the whole chain)
	}

	RD::TextureFormat format;
	format.texture_type = RD::TEXTURE_TYPE_2D;
	format.format = ffx_surface_format_to_rd_format(r_made.format);
	ERR_FAIL_COND_V_MSG(format.format == RD::DATA_FORMAT_MAX, RID(), "FSR 3 asked for a texture format the glue does not know: " + itos(r_made.format));
	format.usage_bits = ffx_usage_to_rd_usage_flags(r_made.usage);
	format.width = r_made.width;
	format.height = r_made.height;
	format.mipmaps = r_made.mipCount;
	format.is_discardable = true;

	Vector<PackedByteArray> data;
	const FfxResourceInitData &init = p_description.initData;
	if (init.type == FFX_RESOURCE_INIT_DATA_TYPE_BUFFER || init.type == FFX_RESOURCE_INIT_DATA_TYPE_VALUE) {
		PackedByteArray bytes;
		bytes.resize(init.size);
		if (init.type == FFX_RESOURCE_INIT_DATA_TYPE_BUFFER) {
			memcpy(bytes.ptrw(), init.buffer, init.size);
		} else {
			memset(bytes.ptrw(), init.value, init.size);
		}
		data.push_back(bytes);
	}

	RID texture = RD::get_singleton()->texture_create(format, RD::TextureView(), data);
	ERR_FAIL_COND_V(texture.is_null(), RID());
	RD::get_singleton()->set_resource_name(texture, String(p_description.name));
	return texture;
}

static FfxErrorCode create_resource_rd(FfxInterface *p_interface, const FfxCreateResourceDescription *p_description, FfxUInt32 p_effect_id, FfxResourceInternal *r_resource) {
	FfxResourceDescription made;
	RID texture = texture_of(*p_description, made);
	ERR_FAIL_COND_V(texture.is_null(), FFX_ERROR_BACKEND_API_ERROR);
	r_resource->internalIndex = context_of(p_interface)->place(texture, made, false);
	return FFX_OK;
}

static FfxErrorCode destroy_resource_rd(FfxInterface *p_interface, FfxResourceInternal p_resource, FfxUInt32 p_effect_id) {
	// (asked at the end alone: of every identifier AMD's code has, its null one, nought, among them, and of the place after each texture made with
	// data - AMD's own backend keeps a copy there; here it is another of the filter's textures, which goes too. What has gone is passed by)
	FSR3Context *context = context_of(p_interface);
	if (p_resource.internalIndex > 0 && uint32_t(p_resource.internalIndex) < context->resources.size() && context->resources[p_resource.internalIndex].rid.is_valid()) {
		RD::get_singleton()->free_rid(context->resources[p_resource.internalIndex].rid);
		context->let_go(p_resource.internalIndex);
	}
	return FFX_OK;
}

static FfxErrorCode register_resource_rd(FfxInterface *p_interface, const FfxResource *p_resource, FfxUInt32 p_effect_id, FfxResourceInternal *r_resource) {
	if (p_resource->resource == nullptr) {
		r_resource->internalIndex = 0;
		return FFX_OK;
	}
	const RID &rid = *reinterpret_cast<const RID *>(p_resource->resource);
	r_resource->internalIndex = context_of(p_interface)->place(rid, p_resource->description, true);
	return FFX_OK;
}

static FfxErrorCode unregister_resources_rd(FfxInterface *p_interface, FfxCommandList p_command_list, FfxUInt32 p_effect_id) {
	FSR3Context *context = context_of(p_interface);
	for (uint32_t i = 0; i < context->resources.size(); i++) {
		if (context->resources[i].of_the_frame) {
			context->let_go(i);
		}
	}
	return FFX_OK;
}

static FfxResourceDescription resource_description_rd(FfxInterface *p_interface, FfxResourceInternal p_resource) {
	FSR3Context *context = context_of(p_interface);
	ERR_FAIL_INDEX_V(p_resource.internalIndex, int32_t(context->resources.size()), {});
	return context->resources[p_resource.internalIndex].description;
}

static FfxErrorCode stage_constants_rd(FfxInterface *p_interface, void *p_data, FfxUInt32 p_size, FfxConstantBuffer *r_constants) {
	FSR3Context *context = context_of(p_interface);
	ERR_FAIL_COND_V(p_size > FSR3Context::CONSTANT_BYTES, FFX_ERROR_OUT_OF_RANGE);
	uint32_t *at = context->staged[context->staged_next];
	context->staged_next = (context->staged_next + 1) % (FSR3Context::MOST_CONSTANTS * 2);
	memcpy(at, p_data, p_size);
	r_constants->data = at;
	r_constants->num32BitEntries = p_size / sizeof(uint32_t);
	return FFX_OK;
}

static uint32_t name_bindings(const LocalVector<FSR3Effect::Binding> &p_from, FfxResourceBinding *r_to) {
	for (uint32_t i = 0; i < p_from.size(); i++) {
		r_to[i].slotIndex = p_from[i].slot;
		wcsncpy(r_to[i].name, p_from[i].name, FFX_RESOURCE_NAME_SIZE - 1);
	}
	return p_from.size();
}

static FfxErrorCode create_pipeline_rd(FfxInterface *p_interface, FfxEffect p_effect, FfxPass p_pass, uint32_t p_permutation, const FfxPipelineDescription *p_description, FfxUInt32 p_effect_id, FfxPipelineState *r_pipeline) {
	memset(r_pipeline, 0, sizeof(FfxPipelineState));
	r_pipeline->passId = p_pass;
	FSR3Effect::Pass &pass = context_of(p_interface)->effect->passes[p_pass];
	if (pass.shader == nullptr) {
		return FFX_OK; // (the passes the engine never runs: the mask made from two pictures, and AMD's own debug view)
	}
	if (pass.pipeline.is_null()) {
		pass.shader_rid = pass.shader->version_get_shader(pass.version, pass.variant);
		ERR_FAIL_COND_V(pass.shader_rid.is_null(), FFX_ERROR_BACKEND_API_ERROR);
		pass.pipeline = RD::get_singleton()->compute_pipeline_create(pass.shader_rid);
		ERR_FAIL_COND_V(pass.pipeline.is_null(), FFX_ERROR_BACKEND_API_ERROR);
	}
	r_pipeline->srvTextureCount = name_bindings(pass.read, r_pipeline->srvTextureBindings);
	r_pipeline->uavTextureCount = name_bindings(pass.written, r_pipeline->uavTextureBindings);
	r_pipeline->constCount = name_bindings(pass.constants, r_pipeline->constantBufferBindings);
	return FFX_OK;
}

static FfxErrorCode destroy_pipeline_rd(FfxInterface *p_interface, FfxPipelineState *p_pipeline, FfxUInt32 p_effect_id) {
	return FFX_OK; // (the pipelines are the effect's, shared by every view's context)
}

static FfxErrorCode schedule_job_rd(FfxInterface *p_interface, const FfxGpuJobDescription *p_job) {
	FSR3Context::Job job;
	job.type = p_job->jobType;
	switch (p_job->jobType) {
		case FFX_GPU_JOB_CLEAR_FLOAT: {
			const FfxClearFloatJobDescription &clear = p_job->clearJobDescriptor;
			job.target = clear.target;
			job.color = Color(clear.color[0], clear.color[1], clear.color[2], clear.color[3]);
		} break;
		case FFX_GPU_JOB_COMPUTE: {
			const FfxComputeJobDescription &compute = p_job->computeJobDescriptor;
			ERR_FAIL_COND_V(compute.pipeline.srvTextureCount > FSR3Context::MOST_TEXTURES || compute.pipeline.uavTextureCount > FSR3Context::MOST_TEXTURES || compute.pipeline.constCount > FSR3Context::MOST_CONSTANTS, FFX_ERROR_OUT_OF_RANGE);
			job.pass = compute.pipeline.passId;
			for (uint32_t i = 0; i < 3; i++) {
				job.groups[i] = compute.dimensions[i];
			}
			for (uint32_t i = 0; i < compute.pipeline.srvTextureCount; i++) {
				job.read[i] = compute.srvTextures[i].resource;
			}
			for (uint32_t i = 0; i < compute.pipeline.uavTextureCount; i++) {
				job.written[i] = compute.uavTextures[i].resource;
				job.written_level[i] = compute.uavTextures[i].mip;
			}
			for (uint32_t i = 0; i < compute.pipeline.constCount; i++) {
				job.constants[i] = compute.cbs[i];
			}
		} break;
		case FFX_GPU_JOB_DISCARD:
			return FFX_OK; // (a word to the driver that a texture's old content is not needed: the RenderingDevice has none)
		default:
			ERR_FAIL_V_MSG(FFX_ERROR_INVALID_ARGUMENT, "FSR 3 asked for a kind of work the glue does not know: " + itos(p_job->jobType));
	}
	context_of(p_interface)->jobs.push_back(job);
	return FFX_OK;
}

static FfxErrorCode clear_rd(FSR3Context *p_context, const FSR3Context::Job &p_job) {
	const FSR3Context::Resource &target = p_context->resources[p_job.target.internalIndex];
	RD::get_singleton()->texture_clear(target.rid, p_job.color, 0, target.description.mipCount, 0, 1);
	return FFX_OK;
}

static FfxErrorCode dispatch_rd(FSR3Context *p_context, const FSR3Context::Job &p_job) {
	RenderingDevice *rd = RD::get_singleton();
	const FSR3Effect *effect = p_context->effect;
	const FSR3Effect::Pass &pass = effect->passes[p_job.pass];

	thread_local LocalVector<RD::Uniform> uniforms;
	uniforms.clear();
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1000, effect->point_clamp));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1001, effect->linear_clamp));

	for (uint32_t i = 0; i < pass.read.size(); i++) {
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, pass.read[i].slot, p_context->resources[p_job.read[i].internalIndex].rid));
	}
	for (uint32_t i = 0; i < pass.written.size(); i++) {
		FSR3Context::Resource &image = p_context->resources[p_job.written[i].internalIndex];
		RID view = image.rid;
		if (image.description.mipCount > 1) {
			// (a picture too small for the pyramid's every level has its last bound for the rest, which the pass leaves alone)
			const uint32_t level = MIN(p_job.written_level[i], image.description.mipCount - 1);
			if (image.levels.is_empty()) {
				image.levels.resize(image.description.mipCount);
			}
			if (image.levels[level].is_null()) {
				image.levels[level] = rd->texture_create_shared_from_slice(RD::TextureView(), image.rid, 0, level);
			}
			view = image.levels[level];
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, pass.written[i].slot, view));
	}
	for (uint32_t i = 0; i < pass.constants.size(); i++) {
		RID ubo = p_context->ubo_ring[p_context->ubo_next];
		p_context->ubo_next = (p_context->ubo_next + 1) % FSR3Context::UBO_RING;
		rd->buffer_update(ubo, 0, p_job.constants[i].num32BitEntries * sizeof(uint32_t), p_job.constants[i].data);
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, pass.constants[i].slot, ubo));
	}

	RID set = UniformSetCacheRD::get_singleton()->get_cache_vec(pass.shader_rid, 0, uniforms);
	ERR_FAIL_COND_V(set.is_null(), FFX_ERROR_BACKEND_API_ERROR);
	RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, pass.pipeline);
	rd->compute_list_bind_uniform_set(list, set, 0);
	rd->compute_list_dispatch(list, p_job.groups[0], p_job.groups[1], p_job.groups[2]);
	rd->compute_list_end();
	return FFX_OK;
}

static FfxErrorCode execute_jobs_rd(FfxInterface *p_interface, FfxCommandList p_command_list, FfxUInt32 p_effect_id) {
	FSR3Context *context = context_of(p_interface);
	FfxErrorCode error = FFX_OK;
	for (const FSR3Context::Job &job : context->jobs) {
		error = job.type == FFX_GPU_JOB_CLEAR_FLOAT ? clear_rd(context, job) : dispatch_rd(context, job);
		if (error != FFX_OK) {
			break;
		}
	}
	context->jobs.clear();
	return error;
}

// -- THE CONTEXT: one a view, its sizes the view's ----------------------------------------------------------------------------------------

FSR3Context::~FSR3Context() {
	if (made) {
		ffxFsr3UpscalerContextDestroy(&context);
	}
	for (RID rid : { dilated_depth, dilated_motion, previous_depth }) {
		if (rid.is_valid()) {
			RD::get_singleton()->free_rid(rid);
		}
	}
}

FSR3Context *FSR3Effect::create_context(Size2i p_internal_size, Size2i p_target_size) {
	FSR3Context *context = memnew(FSR3Context);
	context->effect = this;
	context->place(RID(), {}, false); // (AMD's nought is "no texture")

	FfxFsr3UpscalerContextDescription description = {};
	// the picture's light is linear and unbounded, its depth runs from one at the eye to nought; the filter weighs the picture's brightness
	// for itself, as AMD asks of every game without a reason of its own
	description.flags = FFX_FSR3UPSCALER_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR3UPSCALER_ENABLE_DEPTH_INVERTED | FFX_FSR3UPSCALER_ENABLE_AUTO_EXPOSURE;
	description.maxRenderSize = { uint32_t(p_internal_size.x), uint32_t(p_internal_size.y) };
	description.maxUpscaleSize = { uint32_t(p_target_size.x), uint32_t(p_target_size.y) };

	FfxInterface &backend = description.backendInterface;
	backend.fpGetSDKVersion = sdk_version_rd;
	backend.fpCreateBackendContext = create_backend_context_rd;
	backend.fpGetDeviceCapabilities = device_capabilities_rd;
	backend.fpDestroyBackendContext = destroy_backend_context_rd;
	backend.fpCreateResource = create_resource_rd;
	backend.fpRegisterResource = register_resource_rd;
	backend.fpUnregisterResources = unregister_resources_rd;
	backend.fpGetResourceDescription = resource_description_rd;
	backend.fpDestroyResource = destroy_resource_rd;
	backend.fpStageConstantBufferDataFunc = stage_constants_rd;
	backend.fpCreatePipeline = create_pipeline_rd;
	backend.fpDestroyPipeline = destroy_pipeline_rd;
	backend.fpScheduleGpuJob = schedule_job_rd;
	backend.fpExecuteGpuJobs = execute_jobs_rd;
	backend.scratchBuffer = context;
	backend.scratchBufferSize = sizeof(FSR3Context);
	backend.device = RD::get_singleton(); // (AMD's code asks that there be one, and hands it to nobody but the backend)

	const FfxErrorCode error = ffxFsr3UpscalerContextCreate(&context->context, &description);
	if (error != FFX_OK) {
		memdelete(context);
		ERR_FAIL_V_MSG(nullptr, vformat("FSR 3 could not be made ready (error %x).", uint32_t(error)));
	}
	context->made = true;

	FfxFsr3UpscalerSharedResourceDescriptions shared = {};
	ffxFsr3UpscalerGetSharedResourceDescriptions(&context->context, &shared);
	FfxResourceDescription made;
	context->dilated_depth = texture_of(shared.dilatedDepth, made);
	context->dilated_motion = texture_of(shared.dilatedMotionVectors, made);
	context->previous_depth = texture_of(shared.reconstructedPrevNearestDepth, made);

	// A SEE-THROUGH PIXEL KEEPS A TENTH OF ITS PAST, at the most opaque: the mask is the opacity, and AMD asks an application to hold it under
	// nine tenths
	float reactive_most = 0.9f;
	ffxFsr3UpscalerSetConstant(&context->context, FFX_FSR3UPSCALER_CONFIGURE_UPSCALE_KEY_FREACTIVENESSSCALE, &reactive_most);
	return context;
}

void FSR3Effect::free_context(FSR3Context *p_context) {
	memdelete(p_context);
}

static FfxResource resource_rd(RID *p_rid) {
	FfxResource resource = {};
	if (p_rid->is_null()) {
		return resource;
	}
	const RD::TextureFormat format = RD::get_singleton()->texture_get_format(*p_rid);
	resource.resource = p_rid;
	resource.description.type = FFX_RESOURCE_TYPE_TEXTURE2D;
	resource.description.format = rd_format_to_ffx_surface_format(format.format);
	resource.description.width = format.width;
	resource.description.height = format.height;
	resource.description.depth = format.depth;
	resource.description.mipCount = format.mipmaps;
	return resource;
}

void FSR3Effect::upscale(const Parameters &p_params) {
	FSR3Context *context = p_params.context;
	ERR_FAIL_NULL(context);
	RID color = p_params.color;
	RID depth = p_params.depth;
	RID velocity = p_params.velocity;
	RID reactive = p_params.reactive;
	RID composition = p_params.composition;
	RID output = p_params.output;

	FfxFsr3UpscalerDispatchDescription dispatch = {};
	dispatch.color = resource_rd(&color);
	dispatch.depth = resource_rd(&depth);
	dispatch.motionVectors = resource_rd(&velocity);
	dispatch.reactive = resource_rd(&reactive);
	dispatch.transparencyAndComposition = resource_rd(&composition);
	dispatch.dilatedDepth = resource_rd(&context->dilated_depth);
	dispatch.dilatedMotionVectors = resource_rd(&context->dilated_motion);
	dispatch.reconstructedPrevNearestDepth = resource_rd(&context->previous_depth);
	dispatch.output = resource_rd(&output);
	dispatch.jitterOffset = { float(p_params.jitter.x), float(p_params.jitter.y) };
	dispatch.motionVectorScale = { float(p_params.internal_size.width), float(p_params.internal_size.height) };
	dispatch.renderSize = { uint32_t(p_params.internal_size.width), uint32_t(p_params.internal_size.height) };
	dispatch.upscaleSize = { uint32_t(p_params.target_size.width), uint32_t(p_params.target_size.height) };
	dispatch.enableSharpening = p_params.sharpness > 1e-6f;
	dispatch.sharpness = p_params.sharpness;
	dispatch.frameTimeDelta = p_params.delta_ms;
	dispatch.preExposure = p_params.pre_exposure;
	dispatch.reset = p_params.reset;
	dispatch.cameraNear = p_params.z_near;
	dispatch.cameraFar = p_params.z_far;
	dispatch.cameraFovAngleVertical = p_params.fovy_rad;
	dispatch.viewSpaceToMetersFactor = 1.0f;

	const FfxErrorCode error = ffxFsr3UpscalerContextDispatch(&context->context, &dispatch);
	ERR_FAIL_COND_MSG(error != FFX_OK, vformat("FSR 3 did not filter the frame (error %x).", uint32_t(error)));
}

// -- THE PASSES: AMD's shaders, their bindings as each pass's own file numbers them ---------------------------------------------------------

void FSR3Effect::_add_pass(uint32_t p_pass, ShaderRD *p_shader, bool p_halves, std::initializer_list<Binding> p_read, std::initializer_list<Binding> p_written, std::initializer_list<Binding> p_constants) {
	// the words AMD's own build gives its compiler (CMakeCompileFSR3UpscalerShaders.txt, CMakeShadersFSR3Upscaler.txt), and the permutation the
	// context's flags stand for: a picture in linear light, motion at the picture's own size without the jitter, a depth of one at the eye
	const String defines =
			"\n#define FFX_GPU 1\n"
			"#define FFX_GLSL 1\n"
			"#define FFX_FSR3UPSCALER_OPTION_UPSAMPLE_SAMPLERS_USE_DATA_HALF 0\n"
			"#define FFX_FSR3UPSCALER_OPTION_ACCUMULATE_SAMPLERS_USE_DATA_HALF 0\n"
			"#define FFX_FSR3UPSCALER_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF 1\n"
			"#define FFX_FSR3UPSCALER_OPTION_POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF 0\n"
			"#define FFX_FSR3UPSCALER_OPTION_UPSAMPLE_USE_LANCZOS_TYPE 2\n"
			"#define FFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE 0\n"
			"#define FFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT 1\n"
			"#define FFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS 1\n"
			"#define FFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS 0\n"
			"#define FFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH 1\n";
	// WHICH PASSES RUN IN HALF FLOATS IS AMD'S OWN TABLE (ffx_fsr3upscaler_shaderblobs.cpp): the reactivity, the shading change and the accumulation
	// take the card's half floats; the inputs, the two pyramids and the luma's instability are given the whole-float shader whatever the card has -
	// the pyramids' half-float road is a stub that stores nothing (ffx_fsr3upscaler_luma_pyramid.h SpdStoreH), and so built the exposure stood at
	// its clear value, -1, and the farthest depth was never written: every frame was taken as it came, its edges inked
	const String precision = half_floats && p_halves ? "\n#define FFX_HALF 1\n" : "\n#define FFX_HALF 0\n";
	Vector<String> variants;
	variants.push_back(precision + "#define FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING 0\n");
	if (p_pass == FFX_FSR3UPSCALER_PASS_ACCUMULATE) {
		variants.push_back(precision + "#define FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING 1\n");
	}
	p_shader->initialize(variants, defines);

	Pass &pass = passes[p_pass];
	pass.shader = p_shader;
	pass.version = p_shader->version_create();
	for (const Binding &b : p_read) {
		pass.read.push_back(b);
	}
	for (const Binding &b : p_written) {
		pass.written.push_back(b);
	}
	for (const Binding &b : p_constants) {
		pass.constants.push_back(b);
	}
}

FSR3Effect::FSR3Effect() {
	half_floats = RD::get_singleton()->has_feature(RD::SUPPORTS_HALF_FLOAT);

	const wchar_t *FILTER = L"cbFSR3Upscaler";
	_add_pass(FFX_FSR3UPSCALER_PASS_PREPARE_INPUTS, &shaders.prepare_inputs, false,
			{ { 0, L"r_input_motion_vectors" }, { 1, L"r_input_depth" }, { 2, L"r_input_color_jittered" } },
			{ { 3, L"rw_dilated_motion_vectors" }, { 4, L"rw_dilated_depth" }, { 5, L"rw_reconstructed_previous_nearest_depth" }, { 6, L"rw_farthest_depth" }, { 7, L"rw_current_luma" } },
			{ { 8, FILTER } });
	_add_pass(FFX_FSR3UPSCALER_PASS_LUMA_PYRAMID, &shaders.luma_pyramid, false,
			{ { 0, L"r_current_luma" }, { 1, L"r_farthest_depth" } },
			{ { 2, L"rw_spd_global_atomic" }, { 3, L"rw_frame_info" }, { 4, L"rw_spd_mip0" }, { 5, L"rw_spd_mip1" }, { 6, L"rw_spd_mip2" }, { 7, L"rw_spd_mip3" }, { 8, L"rw_spd_mip4" }, { 9, L"rw_spd_mip5" }, { 10, L"rw_farthest_depth_mip1" } },
			{ { 11, FILTER }, { 12, L"cbSPD" } });
	_add_pass(FFX_FSR3UPSCALER_PASS_SHADING_CHANGE_PYRAMID, &shaders.shading_change_pyramid, false,
			{ { 0, L"r_current_luma" }, { 1, L"r_previous_luma" }, { 2, L"r_dilated_motion_vectors" }, { 3, L"r_input_exposure" } },
			{ { 4, L"rw_spd_global_atomic" }, { 5, L"rw_spd_mip0" }, { 6, L"rw_spd_mip1" }, { 7, L"rw_spd_mip2" }, { 8, L"rw_spd_mip3" }, { 9, L"rw_spd_mip4" }, { 10, L"rw_spd_mip5" } },
			{ { 11, FILTER }, { 12, L"cbSPD" } });
	_add_pass(FFX_FSR3UPSCALER_PASS_SHADING_CHANGE, &shaders.shading_change, true,
			{ { 0, L"r_spd_mips" } },
			{ { 1, L"rw_shading_change" } },
			{ { 2, FILTER } });
	_add_pass(FFX_FSR3UPSCALER_PASS_PREPARE_REACTIVITY, &shaders.prepare_reactivity, true,
			{ { 0, L"r_reconstructed_previous_nearest_depth" }, { 1, L"r_dilated_motion_vectors" }, { 2, L"r_dilated_depth" }, { 3, L"r_reactive_mask" }, { 4, L"r_transparency_and_composition_mask" }, { 5, L"r_accumulation" }, { 6, L"r_shading_change" }, { 7, L"r_current_luma" }, { 8, L"r_input_exposure" } },
			{ { 9, L"rw_dilated_reactive_masks" }, { 10, L"rw_new_locks" }, { 11, L"rw_accumulation" } },
			{ { 12, FILTER } });
	_add_pass(FFX_FSR3UPSCALER_PASS_LUMA_INSTABILITY, &shaders.luma_instability, false,
			{ { 0, L"r_input_exposure" }, { 1, L"r_dilated_reactive_masks" }, { 2, L"r_dilated_motion_vectors" }, { 3, L"r_frame_info" }, { 4, L"r_luma_history" }, { 5, L"r_farthest_depth_mip1" }, { 6, L"r_current_luma" } },
			{ { 7, L"rw_luma_history" }, { 8, L"rw_luma_instability" } },
			{ { 9, FILTER } });
	_add_pass(FFX_FSR3UPSCALER_PASS_ACCUMULATE, &shaders.accumulate, true,
			{ { 0, L"r_input_exposure" }, { 1, L"r_dilated_reactive_masks" }, { 2, L"r_dilated_motion_vectors" }, { 3, L"r_internal_upscaled_color" }, { 4, L"r_lanczos_lut" }, { 5, L"r_farthest_depth_mip1" }, { 6, L"r_current_luma" }, { 7, L"r_luma_instability" }, { 8, L"r_input_color_jittered" } },
			{ { 9, L"rw_internal_upscaled_color" }, { 10, L"rw_upscaled_output" }, { 11, L"rw_new_locks" } },
			{ { 12, FILTER } });
	_add_pass(FFX_FSR3UPSCALER_PASS_RCAS, &shaders.rcas, false,
			{ { 0, L"r_input_exposure" }, { 1, L"r_rcas_input" } },
			{ { 2, L"rw_upscaled_output" } },
			{ { 3, FILTER }, { 4, L"cbRCAS" } });
	// the filter that leaves its last step to the sharpening is the same pass, its second variant
	passes[FFX_FSR3UPSCALER_PASS_ACCUMULATE_SHARPEN] = passes[FFX_FSR3UPSCALER_PASS_ACCUMULATE];
	passes[FFX_FSR3UPSCALER_PASS_ACCUMULATE_SHARPEN].variant = 1;

	RD::SamplerState state;
	state.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	state.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	state.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	state.min_lod = -1000.0f;
	state.max_lod = 1000.0f;
	state.mag_filter = RD::SAMPLER_FILTER_NEAREST;
	state.min_filter = RD::SAMPLER_FILTER_NEAREST;
	state.mip_filter = RD::SAMPLER_FILTER_NEAREST;
	point_clamp = RD::get_singleton()->sampler_create(state);
	state.mag_filter = RD::SAMPLER_FILTER_LINEAR;
	state.min_filter = RD::SAMPLER_FILTER_LINEAR;
	state.mip_filter = RD::SAMPLER_FILTER_LINEAR;
	linear_clamp = RD::get_singleton()->sampler_create(state);
}

FSR3Effect::~FSR3Effect() {
	RD::get_singleton()->free_rid(point_clamp);
	RD::get_singleton()->free_rid(linear_clamp);
	passes[FFX_FSR3UPSCALER_PASS_ACCUMULATE_SHARPEN].shader = nullptr; // (the accumulation's own version: freed once)
	for (Pass &pass : passes) {
		if (pass.shader != nullptr) {
			pass.shader->version_free(pass.version);
		}
	}
}
