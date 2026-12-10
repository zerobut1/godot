/**************************************************************************/
/*  yutrel_subsurface_profile.h                                           */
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

#include "core/io/resource.h"

class YutrelSubsurfaceProfile : public Resource {
	GDCLASS(YutrelSubsurfaceProfile, Resource);

	const uint8_t profile_id;
	Color mean_free_path_color = Color(1.0f, 0.25f, 0.12f).linear_to_srgb();
	float mean_free_path_distance = 1.2f;
	float world_unit_scale = 1.0f;
	Color scatter_tint = Color(1, 1, 1);
	Color transmission_tint = Color(1.0f, 0.18f, 0.08f).linear_to_srgb();
	float transmission_strength = 0.0f;

	void _publish();

protected:
	static void _bind_methods();

public:
	int get_profile_id() const { return profile_id; }
	void set_mean_free_path_color(Color p_value);
	Color get_mean_free_path_color() const { return mean_free_path_color; }
	void set_mean_free_path_distance(float p_value);
	float get_mean_free_path_distance() const { return mean_free_path_distance; }
	void set_world_unit_scale(float p_value);
	float get_world_unit_scale() const { return world_unit_scale; }
	void set_scatter_tint(Color p_value);
	Color get_scatter_tint() const { return scatter_tint; }
	void set_transmission_tint(Color p_value);
	Color get_transmission_tint() const { return transmission_tint; }
	void set_transmission_strength(float p_value);
	float get_transmission_strength() const { return transmission_strength; }

	YutrelSubsurfaceProfile();
	~YutrelSubsurfaceProfile();
};
