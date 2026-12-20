/**************************************************************************/
/*  resource_importer_streamed_texture.cpp                                */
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

#include "resource_importer_streamed_texture.h"

#include "core/io/config_file.h"
#include "core/io/image_loader.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/import/resource_importer_texture.h" // THE STREAMED PICTURE IS THE SAME PICTURE (longshot patch #143): the fidelity measure
#include "editor/import/resource_importer_texture_settings.h"
#include "scene/resources/streamed_texture.h"

ResourceImporterStreamedTexture *ResourceImporterStreamedTexture::singleton = nullptr;

void ResourceImporterStreamedTexture::_texture_reimport_roughness(const Ref<StreamedTexture2D> &p_tex, const String &p_normal_path, RSE::TextureDetectRoughnessChannel p_channel) {
	ERR_FAIL_COND(p_tex.is_null());

	MutexLock lock(singleton->mutex);
	StringName path = p_tex->get_path();

	if (!singleton->make_flags.has(path)) {
		singleton->make_flags[path] = MakeInfo();
	}

	singleton->make_flags[path].flags |= MAKE_ROUGHNESS_FLAG;
	singleton->make_flags[path].channel_for_roughness = p_channel;
	singleton->make_flags[path].normal_path_for_roughness = p_normal_path;
}

void ResourceImporterStreamedTexture::_texture_reimport_normal(const Ref<StreamedTexture2D> &p_tex) {
	ERR_FAIL_COND(p_tex.is_null());

	MutexLock lock(singleton->mutex);
	StringName path = p_tex->get_path();

	if (!singleton->make_flags.has(path)) {
		singleton->make_flags[path] = MakeInfo();
	}

	singleton->make_flags[path].flags |= MAKE_NORMAL_FLAG;
}

String ResourceImporterStreamedTexture::get_importer_name() const {
	return "streamed_texture_2d";
}
String ResourceImporterStreamedTexture::get_visible_name() const {
	return "Texture2D Streamed";
}
void ResourceImporterStreamedTexture::get_recognized_extensions(List<String> *p_extensions) const {
	ImageLoader::get_recognized_extensions(p_extensions);
}

String ResourceImporterStreamedTexture::get_save_extension() const {
	return "stex";
}
String ResourceImporterStreamedTexture::get_resource_type() const {
	return "StreamedTexture2D";
}

void ResourceImporterStreamedTexture::get_import_options(const String &p_path, List<ImportOption> *r_options, int p_preset) const {
	r_options->push_back(ImportOption(PropertyInfo(Variant::BOOL, "compress/high_quality"), false));
	r_options->push_back(ImportOption(PropertyInfo(Variant::INT, "compress/hdr_compression", PROPERTY_HINT_ENUM, "Disabled,Opaque Only,Always"), 1));
	r_options->push_back(ImportOption(PropertyInfo(Variant::INT, "compress/normal_map", PROPERTY_HINT_ENUM, "Detect,Enable,Disabled"), 0));
	r_options->push_back(ImportOption(PropertyInfo(Variant::INT, "compress/channel_pack", PROPERTY_HINT_ENUM, "sRGB Friendly,Optimized"), 0));

	// THE STREAMED PICTURE IS THE SAME PICTURE (longshot patch #143): the two words of the texture importer that decide a picture's
	// texels and that this importer came without - the floor under the high-quality codec (patch #56) and the alpha border's fix -
	// with the texture importer's own defaults, so a picture turned from that importer to this one is stored as it was
	r_options->push_back(ImportOption(PropertyInfo(Variant::FLOAT, "compress/fidelity_floor_db", PROPERTY_HINT_RANGE, "0,60,0.5"), 40.0));
	r_options->push_back(ImportOption(PropertyInfo(Variant::BOOL, "process/fix_alpha_border"), true));

	r_options->push_back(ImportOption(PropertyInfo(Variant::INT, "roughness/mode", PROPERTY_HINT_ENUM, "Detect,Disabled,Red,Green,Blue,Alpha,Gray"), 0));
	r_options->push_back(ImportOption(PropertyInfo(Variant::STRING, "roughness/src_normal", PROPERTY_HINT_FILE, "*.bmp,*.exr,*.jpeg,*.jpg,*.hdr,*.png,*.svg,*.tga,*.webp"), ""));

	r_options->push_back(ImportOption(PropertyInfo(Variant::INT, "streaming/min_lod_override", PROPERTY_HINT_ENUM, "Settings,0,1,2,3,4,5,6,7,8,9,10,11,12,13"), 0));
	r_options->push_back(ImportOption(PropertyInfo(Variant::INT, "streaming/max_lod_override", PROPERTY_HINT_ENUM, "Settings,0,1,2,3,4,5,6,7,8,9,10,11,12,13"), 0));
}

bool ResourceImporterStreamedTexture::get_option_visibility(const String &p_path, const String &p_option, const HashMap<StringName, Variant> &p_options) const {
	return true;
}

// THE STREAMED PICTURE IS THE SAME PICTURE (longshot patch #143; the texture importer's patch #56, THE PICTURE SHIPS COMPRESSED ONLY
// WITHIN THE EYE'S STEP): the compressed picture, or - where it reads under the floor against its source as the device sees it - the
// picture WHOLE with its smaller levels, stored in the same file (the loader reads the file's own format) and said in the import's
// log in the texture importer's own words. A three-channel picture is stored with a fourth: the card holds it so, and a streamed
// texture is made anew at every change of its level, so the widening is paid once here and not at each
static Ref<Image> _within_the_floor(const Ref<Image> &p_source, const Ref<Image> &p_compressed, float p_floor_db, const String &p_name, Image::UsedChannels p_channels, Image::CompressMode p_mode) {
	if (!(p_floor_db > 0.0f) || p_source->get_format() >= Image::FORMAT_RF) {
		return p_compressed;
	}
	const float db = ResourceImporterTexture::fidelity_db(p_source, p_compressed);
	if (db >= p_floor_db) {
		return p_compressed;
	}
	// A NORMAL MAP UNDER THE FLOOR IS TRIED IN ITS OWN CODEC (longshot patch #146; the texture importer's own block, word for word in
	// what it does): BC5 first, measured over its two channels alone against the same floor
	if (p_channels == Image::USED_CHANNELS_RG && p_mode == Image::COMPRESS_BPTC) {
		Ref<Image> two = p_source->duplicate();
		two->compress_from_channels(Image::COMPRESS_S3TC, Image::USED_CHANNELS_RG);
		if (two->get_format() == Image::FORMAT_RGTC_RG) {
			const float db_two = ResourceImporterTexture::fidelity_db_two(p_source, two);
			if (db_two >= p_floor_db) {
				print_line(vformat("[import] %s kept in two channels (BC5): the high-quality codec reads %.1f dB, under the %.0f dB floor; its two channels in their own codec read %.1f (%dx%d)", p_name, db, p_floor_db, db_two, p_source->get_width(), p_source->get_height()));
				return two;
			}
		}
	}
	print_line(vformat("[import] %s kept lossless: compressed it reads %.1f dB, under the %.0f dB floor (%dx%d)", p_name, db, p_floor_db, p_source->get_width(), p_source->get_height()));
	Ref<Image> whole = p_source->duplicate();
	if (whole->get_format() == Image::FORMAT_RGB8) {
		whole->convert(Image::FORMAT_RGBA8);
	}
	return whole;
}

Error ResourceImporterStreamedTexture::import(ResourceUID::ID p_source_id, const String &p_source_file, const String &p_save_path, const HashMap<StringName, Variant> &p_options, List<String> *r_platform_variants, List<String> *r_gen_files, Variant *r_metadata) {
	Ref<Image> image;
	Error err;
	image.instantiate();

	uint32_t save_flags = 0;
	Image::UsedChannels used_channels = Image::USED_CHANNELS_RGBA;

	// Compression options.
	const bool high_quality = p_options.has("compress/high_quality") && bool(p_options["compress/high_quality"]);
	const int hdr_compression = p_options.has("compress/hdr_compression") ? int(p_options["compress/hdr_compression"]) : 1;
	const int pack_channels = p_options.has("compress/channel_pack") ? int(p_options["compress/channel_pack"]) : 0;
	const bool srgb_friendly_pack = pack_channels == 0;
	// THE STREAMED PICTURE IS THE SAME PICTURE (longshot patch #143): the floor governs the high-quality codec, as in the texture
	// importer (patch #56); the alpha border is fixed where the import says so, before the smaller levels are made of it
	const float fidelity_floor = (high_quality && p_options.has("compress/fidelity_floor_db")) ? float(p_options["compress/fidelity_floor_db"]) : 0.0f;
	const bool fix_alpha_border = p_options.has("process/fix_alpha_border") && bool(p_options["process/fix_alpha_border"]);

	Image::CompressSource comp_source = srgb_friendly_pack ? Image::COMPRESS_SOURCE_SRGB : Image::COMPRESS_SOURCE_GENERIC;

	err = ImageLoader::load_image(p_source_file, image);
	if (err == OK && fix_alpha_border) {
		image->fix_alpha_edges();
	}

	// Roughness.
	const int roughness = p_options["roughness/mode"];
	const bool detect_roughness = roughness == 0;

	// Normal map.
	const String normal_map = p_options["roughness/src_normal"];
	const int normal = p_options["compress/normal_map"];
	const bool detect_normal = normal == 0; // Normal is set to Detect
	const bool force_normal = normal == 1; // Normal is set to Enable

	if (detect_normal || force_normal) {
		save_flags |= StreamedTexture2D::FORMAT_BIT_DETECT_NORMAL;
	}

	if (detect_roughness) {
		save_flags |= StreamedTexture2D::FORMAT_BIT_DETECT_ROUGHNESS;
	}

	if (force_normal) {
		comp_source = Image::COMPRESS_SOURCE_NORMAL;
	}

	// Load the normal image.
	Ref<Image> normal_image;
	Image::RoughnessChannel roughness_channel = Image::ROUGHNESS_CHANNEL_R;

	if (roughness > 1 && FileAccess::exists(normal_map)) {
		normal_image.instantiate();
		if (ImageLoader::load_image(normal_map, normal_image) == OK) {
			roughness_channel = Image::RoughnessChannel(roughness - 2);
		}
	}

	if (!image->has_mipmaps() || force_normal) {
		image->generate_mipmaps(force_normal);
	}

	// Generate roughness mipmaps from normal texture.
	if (image->has_mipmaps() && normal_image.is_valid()) {
		image->generate_mipmap_roughness(roughness_channel, normal_image);
	}

	if (err != OK || image.is_null() || image->is_empty()) {
		return ERR_CANT_OPEN;
	}

	// Detect used channels for optimal compression (after image is fully loaded/processed).
	if (!image->is_compressed()) {
		used_channels = image->detect_used_channels(comp_source);
	}

	Array formats_imported;

	// Streaming lod range overrides.
	const uint32_t streaming_min = p_options.has("streaming/min_lod_override") ? uint32_t(p_options["streaming/min_lod_override"]) : 0;
	const uint32_t streaming_max = p_options.has("streaming/max_lod_override") ? uint32_t(p_options["streaming/max_lod_override"]) : 0;

	const bool can_s3tc_bptc = ResourceImporterTextureSettings::should_import_s3tc_bptc();
	const bool can_etc2_astc = ResourceImporterTextureSettings::should_import_etc2_astc();
	ERR_FAIL_COND_V_MSG(!can_s3tc_bptc && !can_etc2_astc, FAILED, "No supported compression formats are enabled in the project settings for streamed textures.");

	// HDR handling.
	const bool is_hdr = (image->get_format() >= Image::FORMAT_RF && image->get_format() <= Image::FORMAT_RGBE9995);
	bool can_compress_hdr = hdr_compression > 0;
	bool force_uncompressed = false;

	if (is_hdr) {
		bool has_alpha = image->detect_alpha() != Image::ALPHA_NONE;
		if (has_alpha) {
			// HDR with alpha is not compressible to BC6H/ASTC-HDR.
			if (hdr_compression == 2) {
				// User selected "Always", so force an alpha-less format.
				if (image->get_format() == Image::FORMAT_RGBAF) {
					image->convert(Image::FORMAT_RGBF);
				} else if (image->get_format() == Image::FORMAT_RGBAH) {
					image->convert(Image::FORMAT_RGBH);
				}
			} else {
				can_compress_hdr = false;
			}
		}

		// Fall back to RGBE9995 uncompressed if HDR compression is disabled.
		if (!can_compress_hdr && image->get_format() != Image::FORMAT_RGBE9995) {
			image->convert(Image::FORMAT_RGBE9995);
			force_uncompressed = true;
		}
	}

	if (force_uncompressed) {
		// Save uncompressed (no platform variants needed).
		Error err_unc = StreamedTexture2D::_save_data(p_save_path + ".stex", image, save_flags, streaming_min, streaming_max);
		ERR_FAIL_COND_V_MSG(err_unc != OK, err_unc, "Failed to save uncompressed HDR streamed texture.");
	} else {
		if (can_s3tc_bptc) {
			formats_imported.push_back("s3tc_bptc");
			Image::CompressMode image_compress_mode;
			String image_compress_format;
			if (high_quality || is_hdr) {
				image_compress_mode = Image::COMPRESS_BPTC;
				image_compress_format = "bptc";
			} else {
				image_compress_mode = Image::COMPRESS_S3TC;
				image_compress_format = "s3tc";
			}
			Ref<Image> image_s3tc_bptc = image->duplicate();
			image_s3tc_bptc->compress_from_channels(image_compress_mode, used_channels);
			image_s3tc_bptc = _within_the_floor(image, image_s3tc_bptc, fidelity_floor, p_source_file.get_file(), used_channels, image_compress_mode);
			Error err_s3tc = StreamedTexture2D::_save_data(p_save_path + "." + image_compress_format + ".stex", image_s3tc_bptc, save_flags, streaming_min, streaming_max);
			ERR_FAIL_COND_V_MSG(err_s3tc != OK, err_s3tc, "Failed to save S3TC/BPTC streamed texture.");
			if (err_s3tc == OK) {
				r_platform_variants->push_back(image_compress_format);
			}
		}

		if (can_etc2_astc) {
			formats_imported.push_back("etc2_astc");
			Image::CompressMode image_compress_mode;
			String image_compress_format;
			if (high_quality || is_hdr) {
				image_compress_mode = Image::COMPRESS_ASTC;
				image_compress_format = "astc";
			} else {
				image_compress_mode = Image::COMPRESS_ETC2;
				image_compress_format = "etc2";
			}
			Ref<Image> image_etc2_astc = image->duplicate();
			image_etc2_astc->compress_from_channels(image_compress_mode, used_channels);
			image_etc2_astc = _within_the_floor(image, image_etc2_astc, fidelity_floor, p_source_file.get_file(), used_channels, image_compress_mode);
			Error err_etc2 = StreamedTexture2D::_save_data(p_save_path + "." + image_compress_format + ".stex", image_etc2_astc, save_flags, streaming_min, streaming_max);
			ERR_FAIL_COND_V_MSG(err_etc2 != OK, err_etc2, "Failed to save ETC2/ASTC streamed texture.");
			if (err_etc2 == OK) {
				r_platform_variants->push_back(image_compress_format);
			}
		}
	}

	if (r_metadata) {
		Dictionary meta;
		meta["vram_texture"] = true;

		if (formats_imported.size()) {
			meta["imported_formats"] = formats_imported;
		}

		*r_metadata = meta;
	}

	return OK;
}

ResourceImporterStreamedTexture::ResourceImporterStreamedTexture(bool p_singleton) {
	// This should only be set through the EditorNode.
	if (p_singleton) {
		singleton = this;
	}

	StreamedTexture2D::request_roughness_callback = _texture_reimport_roughness;
	StreamedTexture2D::request_normal_callback = _texture_reimport_normal;
}

void ResourceImporterStreamedTexture::update_imports() {
	if (EditorFileSystem::get_singleton()->is_scanning() || EditorFileSystem::get_singleton()->is_importing()) {
		return; // Don't update when EditorFileSystem is doing something else.
	}

	MutexLock lock(mutex);
	Vector<String> to_reimport;

	if (make_flags.is_empty()) {
		return;
	}

	for (const KeyValue<StringName, MakeInfo> &E : make_flags) {
		Ref<ConfigFile> cf;
		cf.instantiate();
		String src_path = String(E.key) + ".import";

		Error err = cf->load(src_path);
		ERR_CONTINUE(err != OK);

		bool changed = false;

		if (E.value.flags & MAKE_NORMAL_FLAG && int(cf->get_value("params", "compress/normal_map")) == 0) {
			print_line(
					vformat("%s: Texture detected as used as a normal map in 3D. Enabling red-green texture compression to reduce memory usage (blue channel is discarded).",
							String(E.key)));

			cf->set_value("params", "compress/normal_map", 1);
			changed = true;
		}

		if (E.value.flags & MAKE_ROUGHNESS_FLAG && int(cf->get_value("params", "roughness/mode")) == 0) {
			print_line(
					vformat("%s: Texture detected as used as a roughness map in 3D. Enabling roughness limiter based on the detected associated normal map at %s.",
							String(E.key), E.value.normal_path_for_roughness));

			cf->set_value("params", "roughness/mode", E.value.channel_for_roughness + 2);
			cf->set_value("params", "roughness/src_normal", E.value.normal_path_for_roughness);
			changed = true;
		}

		if (changed) {
			cf->save(src_path);
			to_reimport.push_back(E.key);
		}
	}

	make_flags.clear();

	if (!to_reimport.is_empty()) {
		EditorFileSystem::get_singleton()->reimport_files(to_reimport);
	}
}
