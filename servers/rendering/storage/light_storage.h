/**************************************************************************/
/*  light_storage.h                                                       */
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

#include "servers/rendering/rendering_server_enums.h"
#include "servers/rendering/storage/render_scene_buffers.h"

class RendererLightStorage {
public:
	virtual ~RendererLightStorage() {}

	/* Light API */

	virtual RID directional_light_allocate() = 0;
	virtual void directional_light_initialize(RID p_rid) = 0;

	virtual RID omni_light_allocate() = 0;
	virtual void omni_light_initialize(RID p_rid) = 0;

	virtual RID spot_light_allocate() = 0;
	virtual void spot_light_initialize(RID p_rid) = 0;

	virtual RID area_light_allocate() = 0;
	virtual void area_light_initialize(RID p_rid) = 0;

	virtual void light_free(RID p_rid) = 0;

	virtual void light_set_color(RID p_light, const Color &p_color) = 0;
	virtual void light_set_param(RID p_light, RSE::LightParam p_param, float p_value) = 0;
	virtual void light_set_shadow(RID p_light, bool p_enabled) = 0;
	virtual void light_set_projector(RID p_light, RID p_texture) = 0;
	virtual void light_set_negative(RID p_light, bool p_enable) = 0;
	virtual void light_set_cull_mask(RID p_light, uint32_t p_mask) = 0;
	virtual void light_set_distance_fade(RID p_light, bool p_enabled, float p_begin, float p_shadow, float p_length) = 0;
	virtual void light_set_reverse_cull_face_mode(RID p_light, bool p_enabled) = 0;
	virtual void light_set_shadow_caster_mask(RID p_light, uint32_t p_caster_mask) = 0;
	virtual uint32_t light_get_shadow_caster_mask(RID p_light) const = 0;
	virtual void light_set_bake_mode(RID p_light, RSE::LightBakeMode p_bake_mode) = 0;
	virtual void light_set_max_sdfgi_cascade(RID p_light, uint32_t p_cascade) = 0;

	virtual void light_omni_set_shadow_mode(RID p_light, RSE::LightOmniShadowMode p_mode) = 0;

	virtual void light_directional_set_shadow_mode(RID p_light, RSE::LightDirectionalShadowMode p_mode) = 0;
	virtual void light_directional_set_blend_splits(RID p_light, bool p_enable) = 0;
	virtual bool light_directional_get_blend_splits(RID p_light) const = 0;
	// LONGSHOT patch #148: a directional light asks for its screen-space shadows
	virtual void light_directional_set_screen_space_shadow(RID p_light, bool p_enable) = 0;
	virtual bool light_directional_get_screen_space_shadow(RID p_light) const = 0;
	virtual void light_directional_set_sky_mode(RID p_light, RSE::LightDirectionalSkyMode p_mode) = 0;
	virtual RSE::LightDirectionalSkyMode light_directional_get_sky_mode(RID p_light) const = 0;

	virtual RSE::LightDirectionalShadowMode light_directional_get_shadow_mode(RID p_light) = 0;
	virtual RSE::LightOmniShadowMode light_omni_get_shadow_mode(RID p_light) = 0;

	virtual void light_area_set_size(RID p_light, const Vector2 &p_size) = 0;
	virtual Vector2 light_area_get_size(RID p_light) const = 0;
	virtual void light_area_set_normalize_energy(RID p_light, bool p_enabled) = 0;
	virtual bool light_area_get_normalize_energy(RID p_light) const = 0;
	virtual void light_area_set_texture(RID p_light, RID p_texture) = 0;
	virtual RID light_area_get_texture(RID p_light) const = 0;

	virtual bool light_has_shadow(RID p_light) const = 0;

	virtual bool light_has_projector(RID p_light) const = 0;

	virtual RSE::LightType light_get_type(RID p_light) const = 0;
	virtual AABB light_get_aabb(RID p_light) const = 0;
	virtual float light_get_param(RID p_light, RSE::LightParam p_param) = 0;
	virtual Color light_get_color(RID p_light) = 0;
	virtual bool light_get_reverse_cull_face_mode(RID p_light) const = 0;
	virtual RSE::LightBakeMode light_get_bake_mode(RID p_light) = 0;
	virtual uint32_t light_get_max_sdfgi_cascade(RID p_light) = 0;
	virtual uint64_t light_get_version(RID p_light) const = 0;
	virtual uint32_t light_get_cull_mask(RID p_light) const = 0;

	/* LIGHT INSTANCE API */

	virtual RID light_instance_create(RID p_light) = 0;
	virtual void light_instance_free(RID p_light_instance) = 0;
	virtual void light_instance_set_transform(RID p_light_instance, const Transform3D &p_transform) = 0;
	virtual void light_instance_set_aabb(RID p_light_instance, const AABB &p_aabb) = 0;
	virtual void light_instance_set_shadow_transform(RID p_light_instance, const Projection &p_projection, const Transform3D &p_transform, float p_far, float p_split, int p_pass, float p_shadow_texel_size, float p_bias_scale = 1.0, float p_range_begin = 0, const Vector2 &p_uv_scale = Vector2()) = 0;
	// LONGSHOT patch #61: a directional light instance's cascade as it last rendered - its far split and its texel (nought where a renderer keeps none)
	virtual float light_instance_directional_shadow_split(RID p_light_instance, int p_cascade) { return 0.0f; }
	virtual float light_instance_directional_shadow_texel(RID p_light_instance, int p_cascade) { return 0.0f; }
	// LONGSHOT patch #67: the cascade's window as it last rendered - its transform (the light's basis, the origin at the near plane) and
	// its orthographic projection (the half extents, the depth range), the frame a GPU-driven maker culls its casters in; false where a
	// renderer keeps none
	virtual bool light_instance_directional_shadow_window(RID p_light_instance, int p_cascade, Transform3D &r_transform, Projection &r_projection) { return false; }
	// LONGSHOT patch #65 (THE SHADOWS CACHED) and #66 (THE SCROLL): a directional cascade's static map kept across frames, in three
	// calls a frame. (1) Before the cascade's window is made, the kept map's FRAME: true when a map is kept for this render and the
	// light's axes stand within half a texel's angle of the kept ones over the depth range - the window is then made in the kept basis,
	// with the kept depth origin and range, so its snapped bounds fall on the kept texel grid and a move is whole texels. (2) The window
	// made, the word by geometry alone: SHADOW_CACHE_STANDS (the same window: the kept map blitted, the dynamic casters over it),
	// SHADOW_CACHE_SCROLL (the kept window moved by whole texels - r_shift: the new window's texel (i, j) was the kept (i + x, j + y) -
	// the overlap blitted with the shift, the static casters drawn in the uncovered strips, the map captured), SHADOW_CACHE_CAPTURE (the
	// window stands but no map is kept yet: the static casters drawn and the map captured) or SHADOW_CACHE_WHOLE (no map stands: drawn
	// whole, the window recorded for the next frame). (3) After the cull, the static casters' version against the kept map's: STANDS and
	// SCROLL become CAPTURE when it moved (a caster entered or left the map). A render with no buffers (p_owner 0) and a render other
	// than the one the map is kept for are served WHOLE and leave the cache alone. A storage keeping no maps answers false and WHOLE.
	enum ShadowCache {
		SHADOW_CACHE_WHOLE,
		SHADOW_CACHE_STANDS,
		SHADOW_CACHE_CAPTURE,
		SHADOW_CACHE_SCROLL,
	};
	virtual bool light_instance_directional_cache_frame(RID p_light_instance, int p_cascade, uint64_t p_owner, uint32_t p_light_index, const Basis &p_light_basis, Basis &r_basis, real_t &r_origin_z, real_t &r_far) { return false; }
	virtual int light_instance_directional_cache_window(RID p_light_instance, int p_cascade, uint64_t p_owner, uint32_t p_light_index, bool p_kept_frame, const Projection &p_projection, const Transform3D &p_transform, real_t p_far, real_t p_texel, const Vector2 &p_uv_scale, Vector2i &r_shift) { return SHADOW_CACHE_WHOLE; }
	virtual int light_instance_directional_cache_settle(RID p_light_instance, int p_cascade, uint64_t p_owner, uint64_t p_casters_version, real_t p_casters_reach) { return SHADOW_CACHE_WHOLE; } // LONGSHOT patch #70: the kept casters' reach along the light
	// LONGSHOT patch #75 (THE KEEPER MOVES THE VERSIONS): whether this render may keep the light's directional maps - no other render's map is
	// held for it. Only the keeper's cull moves a caster's static-cascade bits and the casters' versions; a render served whole leaves them
	virtual bool light_instance_directional_cache_keeper(RID p_light_instance, uint64_t p_owner) { return p_owner != 0; }
	// LONGSHOT patch #86 (THE KEEPER FOR THE LAMPS): a positional light's kept static map in its atlas slot. The cull hands the atlas, the
	// pass (an omni's two halves) and the static set's word - a hash of the light's own version and the static casters the pass lists;
	// the storage answers whether the slot's twin holds that word for this light (the same light, the same word, captured) and records
	// the word for the capture this frame makes. A storage keeping no maps answers false.
	// The answer: KEEP_NONE (no map kept: a storage keeping none, the light without a slot, a slot never captured for it), KEEP_STANDS (the
	// slot's twin holds this word for this light), KEEP_MOVED (it held another word: captured afresh)
	enum PositionalKeep {
		KEEP_NONE,
		KEEP_STANDS,
		KEEP_MOVED,
	};
	virtual int light_instance_positional_cache_keys(RID p_light_instance, RID p_atlas, int p_pass, uint64_t p_word) { return KEEP_NONE; }
	virtual void light_instance_mark_visible(RID p_light_instance) = 0;
	virtual bool light_instances_can_render_shadow_cube() const {
		return true;
	}
	virtual bool light_instance_is_shadow_visible_at_position(RID p_light, const Vector3 &p_position) const = 0;

	/* PROBE API */

	virtual RID reflection_probe_allocate() = 0;
	virtual void reflection_probe_initialize(RID p_rid) = 0;
	virtual void reflection_probe_free(RID p_rid) = 0;

	virtual void reflection_probe_set_update_mode(RID p_probe, RSE::ReflectionProbeUpdateMode p_mode) = 0;
	virtual void reflection_probe_set_resolution(RID p_probe, int p_resolution) = 0;
	virtual void reflection_probe_set_intensity(RID p_probe, float p_intensity) = 0;
	virtual void reflection_probe_set_blend_distance(RID p_probe, float p_blend_distance) = 0;
	virtual void reflection_probe_set_ambient_mode(RID p_probe, RSE::ReflectionProbeAmbientMode p_mode) = 0;
	virtual void reflection_probe_set_ambient_color(RID p_probe, const Color &p_color) = 0;
	virtual void reflection_probe_set_ambient_energy(RID p_probe, float p_energy) = 0;
	virtual void reflection_probe_set_max_distance(RID p_probe, float p_distance) = 0;
	virtual void reflection_probe_set_size(RID p_probe, const Vector3 &p_size) = 0;
	virtual void reflection_probe_set_origin_offset(RID p_probe, const Vector3 &p_offset) = 0;
	virtual void reflection_probe_set_as_interior(RID p_probe, bool p_enable) = 0;
	virtual void reflection_probe_set_enable_box_projection(RID p_probe, bool p_enable) = 0;
	virtual void reflection_probe_set_enable_shadows(RID p_probe, bool p_enable) = 0;
	virtual void reflection_probe_set_cull_mask(RID p_probe, uint32_t p_layers) = 0;
	virtual void reflection_probe_set_reflection_mask(RID p_probe, uint32_t p_layers) = 0;
	virtual void reflection_probe_set_mesh_lod_threshold(RID p_probe, float p_ratio) = 0;

	virtual AABB reflection_probe_get_aabb(RID p_probe) const = 0;
	virtual RSE::ReflectionProbeUpdateMode reflection_probe_get_update_mode(RID p_probe) const = 0;
	virtual uint32_t reflection_probe_get_cull_mask(RID p_probe) const = 0;
	virtual uint32_t reflection_probe_get_reflection_mask(RID p_probe) const = 0;
	virtual Vector3 reflection_probe_get_size(RID p_probe) const = 0;
	virtual Vector3 reflection_probe_get_origin_offset(RID p_probe) const = 0;
	virtual float reflection_probe_get_origin_max_distance(RID p_probe) const = 0;
	virtual bool reflection_probe_renders_shadows(RID p_probe) const = 0;
	virtual float reflection_probe_get_mesh_lod_threshold(RID p_probe) const = 0;

	/* REFLECTION ATLAS */

	virtual RID reflection_atlas_create() = 0;
	virtual void reflection_atlas_free(RID p_ref_atlas) = 0;
	virtual void reflection_atlas_set_size(RID p_ref_atlas, int p_reflection_size, int p_reflection_count) = 0;
	virtual int reflection_atlas_get_size(RID p_ref_atlas) const = 0;

	/* REFLECTION PROBE INSTANCE */

	virtual RID reflection_probe_instance_create(RID p_probe) = 0;
	virtual void reflection_probe_instance_free(RID p_instance) = 0;
	virtual void reflection_probe_instance_set_transform(RID p_instance, const Transform3D &p_transform) = 0;
	virtual bool reflection_probe_has_atlas_index(RID p_instance) = 0;
	virtual void reflection_probe_release_atlas_index(RID p_instance) = 0;
	virtual bool reflection_probe_instance_needs_redraw(RID p_instance) = 0;
	virtual bool reflection_probe_instance_has_reflection(RID p_instance) = 0;
	virtual bool reflection_probe_instance_begin_render(RID p_instance, RID p_reflection_atlas) = 0;
	// LONGSHOT #103 (THE SLICED REALTIME PROBE): the faces of its cube the probe renders this frame, a bit a face (+X -X +Y -Y +Z -Z);
	// all six unless the backend slices a realtime probe. Asked once a frame, after begin_render.
	virtual uint32_t reflection_probe_instance_faces_to_render(RID p_instance) { return 0x3F; }
	virtual bool reflection_probe_instance_end_render(RID p_instance, RID p_reflection_atlas) = 0;
	virtual Ref<RenderSceneBuffers> reflection_probe_atlas_get_render_buffers(RID p_reflection_atlas) = 0;
	virtual bool reflection_probe_instance_postprocess_step(RID p_instance) = 0;

	/* LIGHTMAP  */

	virtual RID lightmap_allocate() = 0;
	virtual void lightmap_initialize(RID p_rid) = 0;
	virtual void lightmap_free(RID p_rid) = 0;

	virtual void lightmap_set_textures(RID p_lightmap, RID p_light, bool p_uses_spherical_haromics) = 0;
	virtual void lightmap_set_probe_bounds(RID p_lightmap, const AABB &p_bounds) = 0;
	virtual void lightmap_set_probe_interior(RID p_lightmap, bool p_interior) = 0;
	virtual void lightmap_set_probe_capture_data(RID p_lightmap, const PackedVector3Array &p_points, const PackedColorArray &p_point_sh, const PackedInt32Array &p_tetrahedra, const PackedInt32Array &p_bsp_tree) = 0;
	virtual void lightmap_set_baked_exposure_normalization(RID p_lightmap, float p_exposure) = 0;
	virtual PackedVector3Array lightmap_get_probe_capture_points(RID p_lightmap) const = 0;
	virtual PackedColorArray lightmap_get_probe_capture_sh(RID p_lightmap) const = 0;
	virtual PackedInt32Array lightmap_get_probe_capture_tetrahedra(RID p_lightmap) const = 0;
	virtual PackedInt32Array lightmap_get_probe_capture_bsp_tree(RID p_lightmap) const = 0;
	virtual AABB lightmap_get_aabb(RID p_lightmap) const = 0;
	virtual void lightmap_tap_sh_light(RID p_lightmap, const Vector3 &p_point, Color *r_sh) = 0;
	virtual bool lightmap_is_interior(RID p_lightmap) const = 0;
	virtual void lightmap_set_probe_capture_update_speed(float p_speed) = 0;
	virtual float lightmap_get_probe_capture_update_speed() const = 0;

	virtual void lightmap_set_shadowmask_textures(RID p_lightmap, RID p_shadow) = 0;
	virtual RSE::ShadowmaskMode lightmap_get_shadowmask_mode(RID p_lightmap) = 0;
	virtual void lightmap_set_shadowmask_mode(RID p_lightmap, RSE::ShadowmaskMode p_mode) = 0;

	/* LIGHTMAP INSTANCE */

	virtual RID lightmap_instance_create(RID p_lightmap) = 0;
	virtual void lightmap_instance_free(RID p_lightmap) = 0;
	virtual void lightmap_instance_set_transform(RID p_lightmap, const Transform3D &p_transform) = 0;

	/* SHADOW ATLAS */

	virtual RID shadow_atlas_create() = 0;
	virtual void shadow_atlas_free(RID p_atlas) = 0;

	virtual void shadow_atlas_set_size(RID p_atlas, int p_size, bool p_use_16_bits = true) = 0;
	virtual void shadow_atlas_set_quadrant_subdivision(RID p_atlas, int p_quadrant, int p_subdivision) = 0;
	virtual bool shadow_atlas_update_light(RID p_atlas, RID p_light_instance, float p_coverage, uint64_t p_light_version) = 0;

	virtual void shadow_atlas_update(RID p_atlas) = 0;

	virtual void directional_shadow_atlas_set_size(int p_size, bool p_16_bits = true) = 0;
	virtual int get_directional_light_shadow_size(RID p_light_instance) = 0;
	virtual void set_directional_shadow_count(int p_count) = 0;
};
