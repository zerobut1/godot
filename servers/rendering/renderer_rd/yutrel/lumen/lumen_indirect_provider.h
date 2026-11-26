/**************************************************************************/
/*  lumen_indirect_provider.h                                             */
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

#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"

#include <memory>

namespace RendererSceneRenderImplementation {

class LumenMeshCardsCache;

class LumenIndirectProvider {
	struct SharedResources;
	struct Resources;
	// Scene caches are shared. Screen probes and their history belong to the viewport.
	ObjectID shared_resources;
	std::unique_ptr<LumenMeshCardsCache> mesh_cards_cache;

public:
	LumenIndirectProvider();
	~LumenIndirectProvider();

	class History {
		friend class LumenIndirectProvider;
		Ref<Resources> resources;

	public:
		void begin_frame(const IndirectLightingInputs &p_inputs);
		void clear();
		~History() { clear(); }
	};

	class Requirements {
		friend class LumenIndirectProvider;
		bool lighting = false;

	public:
		bool needs_rt_scene() const { return lighting; }
		bool needs_sky() const { return lighting; }
		bool needs_hzb() const { return lighting; }
		bool needs_frame_history() const { return lighting; }
		bool needs_half_geo() const { return false; }
		bool needs_full_geo() const { return false; }
	};

	Requirements get_requirements(const IndirectLightingInputs &p_inputs) const;
	IndirectLightingOutputs prepare_indirect(History &r_history, const IndirectLightingInputs &p_inputs, const Requirements &p_requirements);
	void composite_opaque(const History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs);
	bool render_debug_view(const History &p_history, const IndirectLightingInputs &p_inputs);
	void draw_debug_overlay(const History &p_history, const IndirectLightingInputs &p_inputs, const IndirectLightingOutputs &p_outputs);
};

} // namespace RendererSceneRenderImplementation
