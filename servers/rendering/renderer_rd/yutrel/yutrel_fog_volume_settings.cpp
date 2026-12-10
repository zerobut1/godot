/**************************************************************************/
/*  yutrel_fog_volume_settings.cpp                                        */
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

#include "yutrel_fog_volume_settings.h"

#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/templates/sort_array.h"
#include "core/templates/vector.h"

namespace RendererSceneRenderImplementation {

namespace {

struct ScenarioFogVolumes {
	Vector<YutrelFogVolumeSettings> entries;
	uint64_t revision = 1;
};

struct FogVolumePriorityCompare {
	bool operator()(const YutrelFogVolumeSettings &p_a, const YutrelFogVolumeSettings &p_b) const {
		if (p_a.priority != p_b.priority) {
			return p_a.priority < p_b.priority;
		}
		return p_a.owner < p_b.owner;
	}
};

Mutex registry_mutex;
HashMap<RID, ScenarioFogVolumes> volumes_by_scenario;
uint64_t next_revision = 1;

} // namespace

void YutrelFogVolumeSettings::get_all(RID p_scenario, LocalVector<YutrelFogVolumeSettings> &r_volumes, uint64_t &r_revision) {
	r_volumes.clear();
	r_revision = 0;
	if (p_scenario.is_null()) {
		return;
	}
	MutexLock lock(registry_mutex);
	const ScenarioFogVolumes *scenario_data = volumes_by_scenario.getptr(p_scenario);
	if (!scenario_data || scenario_data->entries.is_empty()) {
		return;
	}
	r_revision = scenario_data->revision;
	const uint32_t count = MIN(uint32_t(scenario_data->entries.size()), MAX_ACTIVE_VOLUMES);
	r_volumes.resize(count);
	for (uint32_t i = 0; i < count; i++) {
		r_volumes[i] = scenario_data->entries[i];
	}
	if (count > 1) {
		SortArray<YutrelFogVolumeSettings, FogVolumePriorityCompare> sorter;
		sorter.sort(r_volumes.ptr(), count);
	}
}

void YutrelFogVolumeSettings::publish(RID p_scenario, const YutrelFogVolumeSettings &p_settings) {
	if (p_scenario.is_null()) {
		return;
	}
	MutexLock lock(registry_mutex);
	ScenarioFogVolumes &scenario_data = volumes_by_scenario[p_scenario];
	scenario_data.revision = ++next_revision;
	for (int i = 0; i < scenario_data.entries.size(); i++) {
		if (scenario_data.entries[i].owner == p_settings.owner) {
			scenario_data.entries.write[i] = p_settings;
			return;
		}
	}
	scenario_data.entries.push_back(p_settings);
}

void YutrelFogVolumeSettings::erase(RID p_scenario, ObjectID p_owner) {
	if (p_scenario.is_null()) {
		return;
	}
	MutexLock lock(registry_mutex);
	ScenarioFogVolumes *scenario_data = volumes_by_scenario.getptr(p_scenario);
	if (!scenario_data) {
		return;
	}
	for (int i = 0; i < scenario_data->entries.size(); i++) {
		if (scenario_data->entries[i].owner == p_owner) {
			scenario_data->entries.remove_at(i);
			scenario_data->revision = ++next_revision;
			if (scenario_data->entries.is_empty()) {
				volumes_by_scenario.erase(p_scenario);
			}
			return;
		}
	}
}

} // namespace RendererSceneRenderImplementation
