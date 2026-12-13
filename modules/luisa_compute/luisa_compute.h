/**************************************************************************/
/*  luisa_compute.h                                                       */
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
/* "Software"), to deal in the Software without restriction, including  */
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

#include "core/object/object.h"
#include "core/templates/rid.h"

#include <memory>

namespace yutrel {
struct IndirectLightingInputs;
} // namespace yutrel

namespace luisa_pt {
class LuisaPathTracerProvider;
} // namespace luisa_pt

class LuisaCompute : public Object {
	GDCLASS(LuisaCompute, Object);

	struct State;
	State *state = nullptr;
	std::unique_ptr<luisa_pt::LuisaPathTracerProvider> pt_provider;
	static LuisaCompute *singleton;

protected:
	static void _bind_methods();

public:
	static LuisaCompute *get_singleton() { return singleton; }
	bool is_runtime_available() const;
	bool ensure_device();
	bool is_initialized() const { return state != nullptr; }
	void shutdown();
	bool run_buffer_self_test(RID p_buffer_rid, int64_t p_elem_count);
	bool dispatch_inline_tlas_test(RID p_out_texture_rid, RID p_tlas_rid, int p_width, int p_height);

	void register_path_tracer_provider();
	void unregister_path_tracer_provider();
	bool dispatch_path_tracer(uint64_t p_viewport_id, RID p_curr_surface, RID p_specular_hit_distance, const yutrel::IndirectLightingInputs &p_inputs);
	void erase_path_tracer_viewport(uint64_t p_viewport_id);
	void reset_path_tracer_viewport(uint64_t p_viewport_id);

	LuisaCompute();
	~LuisaCompute();
};
