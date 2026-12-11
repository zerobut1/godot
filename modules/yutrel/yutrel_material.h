/**************************************************************************/
/*  yutrel_material.h                                                     */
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

#include "yutrel_shader.h"
#include "yutrel_subsurface_profile.h"

#include "scene/resources/material.h"
#include "scene/resources/texture.h"

class YutrelMaterial : public Material {
	GDCLASS(YutrelMaterial, Material);

public:
	enum ShaderType {
		SHADER_STANDARD_PBR = 0,
		SHADER_CUSTOM = 100,
	};

	enum AlphaMode {
		ALPHA_MODE_OPAQUE,
		ALPHA_MODE_MASK,
		ALPHA_MODE_BLEND,
	};

	enum BlendMode {
		BLEND_MODE_MIX,
		BLEND_MODE_ADD,
		BLEND_MODE_SUB,
		BLEND_MODE_MUL,
	};

	enum CullMode {
		CULL_MODE_BACK,
		CULL_MODE_FRONT,
		CULL_MODE_DISABLED,
	};

	enum CullOverride {
		CULL_OVERRIDE_INHERIT,
		CULL_OVERRIDE_BACK,
		CULL_OVERRIDE_FRONT,
		CULL_OVERRIDE_DISABLED,
	};

private:
	ShaderType shader_type = SHADER_STANDARD_PBR;
	Ref<YutrelShader> shader;
	Ref<YutrelShader> connected_shader;
	Ref<YutrelSubsurfaceProfile> subsurface_profile;
	HashMap<StringName, Variant> overrides;
	uint64_t revision = 0;
	Color rt_base_color = Color(1, 1, 1);
	float rt_roughness = 0.5;
	float rt_metallic = 0;
	AlphaMode alpha_mode = ALPHA_MODE_OPAQUE;
	float alpha_cutoff = 0.5f;
	BlendMode blend_mode = BLEND_MODE_MIX;
	CullMode cull_mode = CULL_MODE_BACK;
	CullOverride cull_mode_override = CULL_OVERRIDE_INHERIT;
	int stencil_ref_override = -1;

	Ref<YutrelShader> _get_effective_shader() const;
	void _sync_shader_connection();
	const YutrelShader::ParamDef *_find(const StringName &p_name) const;
	void _shader_changed();
	void _subsurface_profile_changed();
	void _publish();

protected:
	bool _get(const StringName &p_name, Variant &r_value) const;
	bool _set(const StringName &p_name, const Variant &p_value);
	void _get_property_list(List<PropertyInfo> *p_list) const;
	void _validate_property(PropertyInfo &p_property) const;
	bool _property_can_revert(const StringName &p_name) const;
	bool _property_get_revert(const StringName &p_name, Variant &r_value) const;
	static void _bind_methods();
	bool _can_use_render_priority() const override { return true; }
	bool _can_do_next_pass() const override { return true; }

public:
	Shader::Mode get_shader_mode() const override { return (is_light_function() || is_sky() || is_volumetric_fog()) ? Shader::MODE_MAX : Shader::MODE_SPATIAL; }
	RID get_shader_rid() const override { return RID(); }
	void set_render_priority(int p_priority) override;

	void set_alpha_mode(AlphaMode p_value);
	AlphaMode get_alpha_mode() const { return alpha_mode; }
	void set_alpha_cutoff(float p_value);
	float get_alpha_cutoff() const { return alpha_cutoff; }
	void set_blend_mode(BlendMode p_value);
	BlendMode get_blend_mode() const { return blend_mode; }
	void set_cull_mode(CullMode p_value);
	CullMode get_cull_mode() const { return cull_mode; }
	void set_cull_mode_override(CullOverride p_value);
	CullOverride get_cull_mode_override() const { return cull_mode_override; }
	void set_stencil_ref_override(int p_value);
	int get_stencil_ref_override() const { return stencil_ref_override; }

	void set_shader_type(ShaderType p_type);
	ShaderType get_shader_type() const { return shader_type; }
	void set_shader(const Ref<YutrelShader> &p_shader);
	Ref<YutrelShader> get_shader() const { return shader; }
	bool is_standard_shader() const;
	bool is_light_function() const;
	bool is_sky() const;
	bool is_volumetric_fog() const;
	bool is_decal() const;
	void set_subsurface_profile(const Ref<YutrelSubsurfaceProfile> &p_profile);
	Ref<YutrelSubsurfaceProfile> get_subsurface_profile() const { return subsurface_profile; }
	void set_shader_parameter(const StringName &p_name, const Variant &p_value);
	Variant get_shader_parameter(const StringName &p_name) const;
	void set_rt_base_color(Color p_color);
	Color get_rt_base_color() const { return rt_base_color; }
	void set_rt_roughness(float p_value);
	float get_rt_roughness() const { return rt_roughness; }
	void set_rt_metallic(float p_value);
	float get_rt_metallic() const { return rt_metallic; }
	YutrelMaterial();
	~YutrelMaterial();
};

VARIANT_ENUM_CAST(YutrelMaterial::ShaderType);
VARIANT_ENUM_CAST(YutrelMaterial::AlphaMode);
VARIANT_ENUM_CAST(YutrelMaterial::BlendMode);
VARIANT_ENUM_CAST(YutrelMaterial::CullMode);
VARIANT_ENUM_CAST(YutrelMaterial::CullOverride);
