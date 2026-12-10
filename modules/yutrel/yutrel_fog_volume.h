/**************************************************************************/
/*  yutrel_fog_volume.h                                                   */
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

#include "scene/3d/node_3d.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_fog_volume_settings.h"

class YutrelFogVolume : public Node3D {
	GDCLASS(YutrelFogVolume, Node3D);

public:
	enum Shape {
		SHAPE_BOX = 0,
		SHAPE_SPHERE = 1,
		SHAPE_CYLINDER = 2,
	};

	enum BlendMode {
		BLEND_ADD = 0,
		BLEND_MIX = 1,
		BLEND_MULTIPLY = 2,
	};

private:
	Shape shape = SHAPE_BOX;
	BlendMode blend_mode = BLEND_ADD;
	Vector3 size = Vector3(10.0f, 10.0f, 10.0f);
	float edge_fade = 0.25f;
	int priority = 0;

	float density = 0.05f;
	float height_falloff = 0.0f;
	float height_offset = 0.0f;
	Color albedo = Color(1.0f, 1.0f, 1.0f);
	Color absorption_color = Color(0.0f, 0.0f, 0.0f);
	float extinction_scale = 1.0f;
	Color emissive = Color(0.0f, 0.0f, 0.0f);
	float scattering_distribution = 0.2f;
	float main_light_scale = 1.0f;
	float light_function_weight = 1.0f;
	float noise_strength = 0.0f;

	RID scenario;

	void _publish();

protected:
	static void _bind_methods();
	void _notification(int p_what);

public:
	YutrelFogVolume();

	void set_shape(Shape p_value);
	Shape get_shape() const { return shape; }

	void set_blend_mode(BlendMode p_value);
	BlendMode get_blend_mode() const { return blend_mode; }

	void set_size(const Vector3 &p_value);
	Vector3 get_size() const { return size; }

	void set_edge_fade(float p_value);
	float get_edge_fade() const { return edge_fade; }

	void set_priority(int p_value);
	int get_priority() const { return priority; }

	void set_density(float p_value);
	float get_density() const { return density; }

	void set_height_falloff(float p_value);
	float get_height_falloff() const { return height_falloff; }

	void set_height_offset(float p_value);
	float get_height_offset() const { return height_offset; }

	void set_albedo(const Color &p_value);
	Color get_albedo() const { return albedo; }

	void set_absorption_color(const Color &p_value);
	Color get_absorption_color() const { return absorption_color; }

	void set_extinction_scale(float p_value);
	float get_extinction_scale() const { return extinction_scale; }

	void set_emissive(const Color &p_value);
	Color get_emissive() const { return emissive; }

	void set_scattering_distribution(float p_value);
	float get_scattering_distribution() const { return scattering_distribution; }

	void set_main_light_scale(float p_value);
	float get_main_light_scale() const { return main_light_scale; }

	void set_light_function_weight(float p_value);
	float get_light_function_weight() const { return light_function_weight; }

	void set_noise_strength(float p_value);
	float get_noise_strength() const { return noise_strength; }
};

VARIANT_ENUM_CAST(YutrelFogVolume::Shape);
VARIANT_ENUM_CAST(YutrelFogVolume::BlendMode);
