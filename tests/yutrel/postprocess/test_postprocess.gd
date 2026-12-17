extends SceneTree

const FLOAT_PROPERTIES := {
	"auto_exposure_min_ev": [-2, -12, 12],
	"auto_exposure_max_ev": [2, -12, 12],
	"auto_exposure_compensation": [0, -8, 8],
	"auto_exposure_low_percent": [50, 0, 99],
	"auto_exposure_high_percent": [95, 1, 100],
	"auto_exposure_speed_up": [3, 0.01, 20],
	"auto_exposure_speed_down": [1.5, 0.01, 20],
	"bloom_intensity": [0.15, 0, 4],
	"bloom_threshold": [1, 0, 64],
	"bloom_soft_knee": [0.5, 0, 1],
	"bloom_scatter": [0.65, 0.05, 0.95],
	"grading_temperature": [0, -1, 1],
	"grading_tint": [0, -1, 1],
	"grading_contrast": [1, 0, 2],
	"grading_saturation": [1, 0, 2],
	"grading_lut_intensity": [1, 0, 1],
	"subject_grading_lut_intensity": [1, 0, 1],
	"subject_grading_log_min_ev": [-8.55017757, -64, 64],
	"subject_grading_log_max_ev": [5.44982243, -64, 64],
	"lens_vignette_intensity": [0, 0, 1],
	"lens_vignette_smoothness": [0.5, 0.05, 1],
}
const BOOL_PROPERTIES := {"auto_exposure_enabled": false, "bloom_enabled": false, "output_debanding_enabled": true}
const COLOR_PROPERTIES := ["grading_shadows", "grading_midtones", "grading_highlights"]

var view: SubViewport
var env: YutrelEnvironment
var camera: Camera3D
var failures := 0
var digest := HashingContext.new()


func _initialize() -> void:
	run.call_deferred()


func check(condition: bool, message: String) -> void:
	if not condition:
		failures += 1
		push_error(message)


func snapshot(frames := 2) -> Image:
	for i in frames:
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func center(frames := 2) -> Color:
	var image := await snapshot(frames)
	return image.get_pixelv(view.size / 2)


func close_rgb(a: Color, b: Color, tolerance: float, label: String) -> void:
	var error := maxf(absf(a.r - b.r), maxf(absf(a.g - b.g), absf(a.b - b.b)))
	check(error <= tolerance, "%s: measured %s, expected %s (error %.7f)" % [label, a, b, error])


func make_strip(swap: bool) -> Image:
	var image := Image.create_empty(256, 16, false, Image.FORMAT_RGBA8)
	for b in 16:
		for g in 16:
			for r in 16:
				image.set_pixel(b * 16 + r, g, Color((b if swap else r) / 15.0, g / 15.0, (r if swap else b) / 15.0))
	return image


func properties() -> void:
	var node := YutrelEnvironment.new()
	for key in FLOAT_PROPERTIES:
		var spec: Array = FLOAT_PROPERTIES[key]
		check(is_equal_approx(node.get(key), spec[0]), key + " default")
		node.set(key, -1000.0)
		check(is_equal_approx(node.get(key), spec[1]), key + " lower bound")
		node.set(key, 1000.0)
		check(is_equal_approx(node.get(key), spec[2]), key + " upper bound")
		node.set(key, NAN)
		check(is_equal_approx(node.get(key), spec[2]), key + " rejects NaN")
		node.set(key, lerpf(spec[1], spec[2], 0.37))
	for key in BOOL_PROPERTIES:
		check(node.get(key) == BOOL_PROPERTIES[key], key + " default")
		node.set(key, not BOOL_PROPERTIES[key])
	for key in COLOR_PROPERTIES:
		check(node.get(key) == Color.WHITE, key + " default")
		node.set(key, Color(0.3, 0.55, 0.7))
	check(node.grading_lut == null, "Optional LUT defaults to null")
	check(node.subject_grading_lut == null, "Optional subject LUT defaults to null")
	check(node.subject_grading_shaper == YutrelEnvironment.SUBJECT_GRADING_SHAPER_TONEMAPPED_SRGB, "Subject grading shaper defaults to Tonemapped sRGB")
	node.grading_lut = ImageTexture.create_from_image(make_strip(true))
	node.subject_grading_lut = ImageTexture.create_from_image(make_strip(true))
	node.subject_grading_shaper = YutrelEnvironment.SUBJECT_GRADING_SHAPER_LINEAR_HDR_LOG2
	var packed := PackedScene.new()
	check(packed.pack(node) == OK, "Pack environment")
	const PATH := "user://postprocess_environment.tscn"
	check(ResourceSaver.save(packed, PATH) == OK, "Save environment")
	var loaded := ResourceLoader.load(PATH, "PackedScene", ResourceLoader.CACHE_MODE_IGNORE) as PackedScene
	var copy := loaded.instantiate() as YutrelEnvironment
	for key in FLOAT_PROPERTIES.keys() + BOOL_PROPERTIES.keys() + COLOR_PROPERTIES:
		check(property_matches(copy.get(key), node.get(key)), key + " serialization")
	check(copy.grading_lut.get_image().get_data() == node.grading_lut.get_image().get_data(), "Serialize strip LUT")
	check(copy.subject_grading_shaper == node.subject_grading_shaper, "Serialize subject grading shaper")
	check((copy.subject_grading_lut as Texture2D).get_image().get_data() == (node.subject_grading_lut as Texture2D).get_image().get_data(), "Serialize subject strip LUT")
	# Verify dynamic Inspector visibility & read-only hints preserve storage.
	var usage_of := func(target: Object, prop_name: String) -> int:
		for info: Dictionary in target.get_property_list():
			if info["name"] == prop_name:
				return int(info["usage"])
		return 0
	var fresh := YutrelEnvironment.new()
	check(fresh.gi_mode == YutrelEnvironment.GI_MODE_LUMEN, "D-019 default GI mode is Lumen")
	check(fresh.shadow_mode == YutrelEnvironment.SHADOW_MODE_RAY_TRACED, "D-019 default shadow mode is Ray Traced")
	check((usage_of.call(fresh, "exposure_multiplier") & PROPERTY_USAGE_READ_ONLY) == 0, "Manual exposure editable when auto exposure off")
	check((usage_of.call(fresh, "auto_exposure_low_percent") & PROPERTY_USAGE_EDITOR) == 0, "Auto exposure sub-properties hidden when off")
	check((usage_of.call(fresh, "auto_exposure_low_percent") & PROPERTY_USAGE_STORAGE) != 0, "Hidden sub-properties keep storage")
	fresh.auto_exposure_enabled = true
	check((usage_of.call(fresh, "exposure_multiplier") & PROPERTY_USAGE_READ_ONLY) != 0, "Manual exposure read-only when auto exposure on")
	check((usage_of.call(fresh, "auto_exposure_low_percent") & PROPERTY_USAGE_EDITOR) != 0, "Auto exposure sub-properties visible when on")
	check((usage_of.call(fresh, "lens_vignette_smoothness") & PROPERTY_USAGE_EDITOR) == 0, "Vignette smoothness hidden when intensity is 0")
	fresh.lens_vignette_intensity = 0.25
	check((usage_of.call(fresh, "lens_vignette_smoothness") & PROPERTY_USAGE_EDITOR) != 0, "Vignette smoothness visible when intensity > 0")
	check((usage_of.call(fresh, "lens_film_grain_size") & PROPERTY_USAGE_EDITOR) == 0, "Film grain size hidden when intensity is 0")
	fresh.lens_film_grain_intensity = 0.25
	check((usage_of.call(fresh, "lens_film_grain_size") & PROPERTY_USAGE_EDITOR) != 0, "Film grain size visible when intensity > 0")
	fresh.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	check((usage_of.call(fresh, "lumen_indirect_intensity") & PROPERTY_USAGE_EDITOR) != 0, "Lumen properties visible in Lumen GI mode")
	check((usage_of.call(fresh, "rtao_enabled") & PROPERTY_USAGE_EDITOR) == 0, "RTAO hidden in Lumen GI mode")
	fresh.lumen_reflection_enabled = false
	check((usage_of.call(fresh, "lumen_reflection_enabled") & PROPERTY_USAGE_EDITOR) != 0, "lumen_reflection_enabled toggle stays visible when off")
	check((usage_of.call(fresh, "lumen_reflection_max_roughness") & PROPERTY_USAGE_EDITOR) == 0, "Lumen reflection sub-properties hidden when off")
	fresh.gi_mode = YutrelEnvironment.GI_MODE_PATH_TRACING
	check((usage_of.call(fresh, "shadow_mode") & PROPERTY_USAGE_EDITOR) == 0, "Shadow properties hidden in Path Tracing GI mode")
	check((usage_of.call(fresh, "forward_rt_reflection_rate") & PROPERTY_USAGE_EDITOR) == 0, "forward_rt_reflection_rate hidden in Path Tracing GI mode")
	fresh.gi_mode = YutrelEnvironment.GI_MODE_DDGI
	check((usage_of.call(fresh, "lumen_indirect_intensity") & PROPERTY_USAGE_EDITOR) == 0, "Lumen properties hidden in DDGI mode")
	check((usage_of.call(fresh, "rtao_enabled") & PROPERTY_USAGE_EDITOR) != 0, "RTAO visible in DDGI mode")
	check((usage_of.call(fresh, "subject_grading_lut_intensity") & PROPERTY_USAGE_EDITOR) == 0, "Subject grading sub-properties hidden when LUT is null")
	check((usage_of.call(fresh, "subject_grading_lut_intensity") & PROPERTY_USAGE_STORAGE) != 0, "Hidden subject grading sub-properties keep storage")
	fresh.subject_grading_lut = ImageTexture.create_from_image(make_strip(false))
	check((usage_of.call(fresh, "subject_grading_lut_intensity") & PROPERTY_USAGE_EDITOR) != 0, "Subject grading intensity visible when LUT is assigned")
	check((usage_of.call(fresh, "subject_grading_log_min_ev") & PROPERTY_USAGE_EDITOR) == 0, "Subject log EV bounds hidden in Tonemapped sRGB shaper")
	fresh.subject_grading_shaper = YutrelEnvironment.SUBJECT_GRADING_SHAPER_LINEAR_HDR_LOG2
	check((usage_of.call(fresh, "subject_grading_log_min_ev") & PROPERTY_USAGE_EDITOR) != 0, "Subject log EV bounds visible in Linear HDR Log2 shaper")
	# Inspector grouping: check both the default visibility set and an "everything enabled" set.
	var group_issues := inspector_group_issues(fresh)
	for toggle in ["fog_enabled", "fog_volumetric_enabled", "cloud_enabled", "bloom_enabled", "dof_enabled",
			"motion_blur_enabled", "lens_flare_enabled", "rtao_enabled", "rt_reflection_enabled"]:
		fresh.set(toggle, true)
	fresh.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	fresh.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	group_issues.append_array(inspector_group_issues(fresh))
	fresh.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	group_issues.append_array(inspector_group_issues(fresh))
	check(group_issues.is_empty(), "YutrelEnvironment Inspector groups/subgroups keep every property: %s" % [group_issues])
	fresh.free()
	copy.free()
	node.free()


# Mirrors EditorInspector::update_tree() group/subgroup prefix matching: a visible property that does not
# match the active subgroup (or group) prefix silently leaves it, and '/' in a section name nests sections.
# "script" is skipped: Object appends it last and EditorInspector gives it its own section.
func inspector_group_issues(target: Object) -> PackedStringArray:
	var issues := PackedStringArray()
	var category := ""
	var group := ""
	var group_base := ""
	var subgroup := ""
	var subgroup_base := ""
	for info: Dictionary in target.get_property_list():
		var usage := int(info["usage"])
		var pname := String(info["name"])
		var own := category == target.get_class()
		if usage & PROPERTY_USAGE_CATEGORY:
			category = pname
			group = ""
			group_base = ""
			subgroup = ""
			subgroup_base = ""
		elif usage & PROPERTY_USAGE_SUBGROUP:
			subgroup = pname
			subgroup_base = String(info["hint_string"]).get_slice(",", 0)
			if own and pname.contains("/"):
				issues.append("subgroup '%s' contains '/'" % pname)
		elif usage & PROPERTY_USAGE_GROUP:
			group = pname
			group_base = String(info["hint_string"]).get_slice(",", 0)
			subgroup = ""
			subgroup_base = ""
			if own and pname.contains("/"):
				issues.append("group '%s' contains '/'" % pname)
		elif usage & PROPERTY_USAGE_EDITOR and pname != "script":
			if not subgroup.is_empty() and not subgroup_base.is_empty() and not pname.begins_with(subgroup_base) and not subgroup_base.begins_with(pname):
				if own:
					issues.append("'%s' falls out of subgroup '%s/%s'" % [pname, group, subgroup])
				subgroup = ""
			if not group.is_empty() and not group_base.is_empty() and subgroup.is_empty() and not pname.begins_with(group_base) and not group_base.begins_with(pname):
				if own:
					issues.append("'%s' falls out of group '%s'" % [pname, group])
				group = ""
	return issues


func property_matches(a: Variant, b: Variant) -> bool:
	if a is float:
		return is_equal_approx(a, b)
	if a is Color:
		return a.is_equal_approx(b)
	return a == b


func reset_meter() -> void:
	env.auto_exposure_enabled = false
	await snapshot()
	env.auto_exposure_enabled = true


func metering() -> void:
	env.sky_intensity = 0
	env.auto_exposure_enabled = true
	check((await center()).r == 0, "Black-only histogram is finite")
	env.sky_intensity = 0.01
	var first := (await center(1)).r
	check(first > 0.48 and first <= 0.65, "Black-only histogram adapts from maximum EV")
	env.sky_intensity = 0.125
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 2
	var dark_patch := MeshInstance3D.new()
	var quad := QuadMesh.new()
	quad.size = Vector2(1.3, 3.0)
	dark_patch.mesh = quad
	dark_patch.position = Vector3(-1.0, 0, -4)
	var material := StandardMaterial3D.new()
	material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	material.albedo_color = Color(0.035, 0.035, 0.035)
	dark_patch.material_override = material
	view.add_child(dark_patch)
	var specular := MeshInstance3D.new()
	specular.mesh = BoxMesh.new()
	specular.position = Vector3(0.6, 0, -4)
	specular.scale = Vector3.ONE * 0.2
	var emitter := StandardMaterial3D.new()
	emitter.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	emitter.emission_enabled = true
	emitter.emission = Color.WHITE
	emitter.emission_energy_multiplier = 128
	specular.material_override = emitter
	view.add_child(specular)
	await reset_meter()
	var trimmed := await snapshot()
	var sky_pixel := trimmed.get_pixelv(view.size / 2).r
	check(sky_pixel > 0.17 and sky_pixel < 0.20 and trimmed.get_pixel(12, 40).r < sky_pixel * 0.2 and trimmed.get_pixel(89, 40).r > 50,
			"Trimmed histogram rejects dark foreground and bright specular outliers")
	# Shifting the percentile window into the dark foreground raises adapted exposure.
	env.auto_exposure_low_percent = 5
	env.auto_exposure_high_percent = 35
	await reset_meter()
	var dark_window_sky := (await snapshot()).get_pixelv(view.size / 2).r
	check(dark_window_sky > sky_pixel * 1.6, "Lower percentile window meters darker foreground: %.3f vs %.3f" % [dark_window_sky, sky_pixel])
	# Reversed percentile bounds safely swap and match the default window.
	env.auto_exposure_low_percent = 95
	env.auto_exposure_high_percent = 50
	await reset_meter()
	var reversed_sky := (await snapshot()).get_pixelv(view.size / 2).r
	check(absf(reversed_sky - sky_pixel) < 0.015, "Reversed percentile bounds stay valid: %.3f vs %.3f" % [reversed_sky, sky_pixel])
	env.auto_exposure_low_percent = 50
	env.auto_exposure_high_percent = 95
	dark_patch.free()
	specular.free()
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	await reset_meter()
	env.sky_intensity = 8
	env.auto_exposure_enabled = true
	var bright := await center()
	check(bright.r > 0.17 and bright.r < 0.20, "Meter highlights to middle gray: %s" % bright)
	env.sky_intensity = 0.025
	var last := (await center(1)).r
	for i in 5:
		var next := (await center(6)).r
		check(next > last and next < 0.20, "Monotonic dark adaptation: %f -> %f" % [last, next])
		last = next
	await reset_meter()
	var dark := await center()
	check(dark.r > 0.17 and dark.r < 0.20, "First dark frame snaps to target")
	env.auto_exposure_compensation = 1
	await reset_meter()
	check(absf((await center()).r / dark.r - 2.0) < 0.01, "+1 EV doubles radiance")
	env.auto_exposure_compensation = 0
	env.auto_exposure_max_ev = -1
	env.auto_exposure_min_ev = 1
	await reset_meter()
	check(absf((await center()).r - 0.05) < 0.001, "Reversed EV bounds cap brightening")
	env.sky_intensity = 4
	var previous := (await center(1)).r
	for i in 4:
		var current := (await center(4)).r
		check(current < previous and current >= 2, "Monotonic bright adaptation")
		previous = current
	await reset_meter()
	check(absf((await center()).r - 2.0) < 0.005, "Minimum EV caps darkening")
	env.auto_exposure_min_ev = -6
	env.auto_exposure_max_ev = 6
	await reset_meter()
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	for quality in [0, 1, 2, 3]:
		env.upscaler_quality = quality
		var image := await snapshot(8)
		check(image.get_size() == view.size, "FSR display size")
		for y in range(3, view.size.y, 11):
			for x in range(3, view.size.x, 13):
				close_rgb(image.get_pixel(x, y), Color(0.185, 0.185, 0.185), 0.016, "FSR and adapted exposure, preset %d" % quality)
	env.upscaler_mode = 0
	env.auto_exposure_enabled = false
	check(absf((await center()).r - 4.0) < 0.005, "Disabling metering immediately restores manual exposure")


func bloom_test() -> void:
	env.sky_intensity = 0
	var box := MeshInstance3D.new()
	box.mesh = BoxMesh.new()
	box.position.z = -4
	var material := StandardMaterial3D.new()
	material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	material.albedo_color = Color.BLACK
	material.emission_enabled = true
	material.emission = Color.WHITE
	material.emission_energy_multiplier = 8
	box.material_override = material
	view.add_child(box)
	view.size = Vector2i(333, 211)
	var base := await snapshot(3)
	var y := view.size.y / 2
	var edge := view.size.x / 2
	check(base.get_pixel(edge, y).r > 7, "HDR emitter")
	while edge < view.size.x - 26 and base.get_pixel(edge, y).r > 0:
		edge += 1
	var near := Vector2i(edge + 2, y)
	var far := Vector2i(edge + 20, y)
	check(base.get_pixelv(near).r == 0, "No bloom when disabled")
	env.bloom_enabled = true
	env.bloom_intensity = 1
	env.bloom_threshold = 32
	check((await snapshot()).get_pixelv(near).r == 0, "Emitter below threshold has no halo")
	env.bloom_threshold = 9
	env.bloom_soft_knee = 0
	check((await snapshot()).get_pixelv(near).r == 0, "Hard knee rejects emitter below threshold")
	env.bloom_soft_knee = 0.5
	check((await snapshot()).get_pixelv(near).r > 0.001, "Soft knee admits near-threshold highlights")
	env.bloom_threshold = 1
	env.bloom_scatter = 0.3
	var low := await snapshot()
	env.bloom_intensity = 2
	var strong := await snapshot()
	check(low.get_pixelv(near).r > 0.01 and absf(strong.get_pixelv(near).r / low.get_pixelv(near).r - 2) < 0.02, "Bloom scales halo energy")
	env.bloom_scatter = 0.9
	var wide := await snapshot()
	check(wide.get_pixelv(far).r > strong.get_pixelv(far).r + 0.01, "Scatter widens halo on odd-sized target")
	digest.update(wide.get_data())
	env.auto_exposure_min_ev = -4
	env.auto_exposure_max_ev = -4
	env.auto_exposure_enabled = true
	check((await snapshot()).get_pixelv(near).r == 0, "Bloom thresholds adapted HDR exposure")
	env.auto_exposure_enabled = false
	env.auto_exposure_min_ev = -6
	env.auto_exposure_max_ev = 6
	env.bloom_intensity = 0
	check((await snapshot()).get_data() == base.get_data(), "Zero intensity restores unfiltered HDR")
	# Doubling viewport resolution keeps screen-space bloom reach consistent via deeper mip pyramid.
	env.bloom_intensity = 1
	env.bloom_threshold = 1
	env.bloom_scatter = 0.85
	view.size = Vector2i(320, 180)
	var lo_res := await snapshot(2)
	var lo_edge := view.size.x / 2
	while lo_edge < view.size.x - 16 and lo_res.get_pixel(lo_edge, view.size.y / 2).r > 4.0:
		lo_edge += 1
	var lo_sample := lo_res.get_pixel(mini(lo_edge + 12, view.size.x - 1), view.size.y / 2).r
	view.size = Vector2i(640, 360)
	var hi_res := await snapshot(2)
	var hi_edge := view.size.x / 2
	while hi_edge < view.size.x - 32 and hi_res.get_pixel(hi_edge, view.size.y / 2).r > 4.0:
		hi_edge += 1
	var hi_sample := hi_res.get_pixel(mini(hi_edge + 24, view.size.x - 1), view.size.y / 2).r
	check(lo_sample > 0.02 and hi_sample > lo_sample * 0.75 and hi_sample < lo_sample * 1.35,
			"Resolution-independent bloom halo at 2x size: lo=%.4f hi=%.4f" % [lo_sample, hi_sample])
	# Change the pyramid size without changing the display or emitter.
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	for quality in [1, 3, 0]:
		env.upscaler_quality = quality
		var upscaled := await snapshot(8)
		var halo := upscaled.get_pixel(hi_edge + 24, view.size.y / 2).r
		check(upscaled.get_size() == view.size and halo > hi_sample * 0.7 and halo < hi_sample * 1.5,
				"FSR bloom halo at preset %d: native=%.4f upscaled=%.4f" % [quality, hi_sample, halo])
	env.upscaler_mode = 0
	view.size = Vector2i(333, 211)
	env.bloom_enabled = false
	box.free()


# A 65x5 viewport has a single 32x2 bloom level. Read its source radiance
# from the viewport and independently reconstruct the bilinear taps on CPU.
func bilinear_red(image: Image, uv: Vector2) -> float:
	var p := uv * Vector2(image.get_size()) - Vector2(0.5, 0.5)
	var lo := Vector2i(p.floor())
	var f := p - p.floor()
	var limit := image.get_size() - Vector2i.ONE
	var a := image.get_pixelv(lo.clamp(Vector2i.ZERO, limit)).r
	var b := image.get_pixelv((lo + Vector2i.RIGHT).clamp(Vector2i.ZERO, limit)).r
	var c := image.get_pixelv((lo + Vector2i.DOWN).clamp(Vector2i.ZERO, limit)).r
	var d := image.get_pixelv((lo + Vector2i.ONE).clamp(Vector2i.ZERO, limit)).r
	return lerpf(lerpf(a, b, f.x), lerpf(c, d, f.x), f.y)


func firefly_filter() -> void:
	view.size = Vector2i(65, 5)
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 5
	var box := MeshInstance3D.new()
	box.mesh = BoxMesh.new()
	box.position.z = -4
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.emission_enabled = true
	mat.emission = Color.WHITE
	mat.emission_energy_multiplier = 48
	box.material_override = mat
	view.add_child(box)
	env.sky_intensity = 0
	env.bloom_enabled = false
	var source := await snapshot(3)
	check(source.get_pixelv(view.size / 2).r > 47, "One-pixel HDR firefly")
	env.bloom_enabled = true
	env.bloom_intensity = 1
	env.bloom_threshold = 1
	env.bloom_soft_knee = 0.5
	var actual := await snapshot()
	var half_size := view.size / 2
	var level := Image.create_empty(half_size.x, half_size.y, false, Image.FORMAT_RF)
	const OFFSETS := [Vector2(-2,-2), Vector2(0,-2), Vector2(2,-2), Vector2(-2,0), Vector2(0,0), Vector2(2,0),
			Vector2(-2,2), Vector2(0,2), Vector2(2,2), Vector2(-1,-1), Vector2(1,-1), Vector2(-1,1), Vector2(1,1)]
	const GROUPS := [[0,1,3,4], [1,2,4,5], [3,4,6,7], [4,5,7,8], [9,10,11,12]]
	var largest_rejection := 0.0
	for y in half_size.y:
		for x in half_size.x:
			var uv := (Vector2(x, y) + Vector2(0.5, 0.5)) / Vector2(half_size)
			var taps := PackedFloat32Array()
			for offset: Vector2 in OFFSETS:
				var radiance := bilinear_red(source, uv + offset / Vector2(view.size))
				var knee := 0.50001
				var soft := clampf(radiance - 1.0 + knee, 0, 2 * knee)
				taps.append(maxf(soft * soft / (4 * knee), radiance - 1.0))
			var weighted := 0.0
			var weights := 0.0
			var unweighted := 0.0
			for i in GROUPS.size():
				var mean := 0.0
				for tap in GROUPS[i]:
					mean += taps[tap] / 4
				var w := 0.5 if i == 4 else 0.125
				unweighted += mean * w
				w /= 1 + mean
				weighted += mean * w
				weights += w
			var filtered := weighted / weights
			level.set_pixel(x, y, Color(filtered, 0, 0))
			largest_rejection = maxf(largest_rejection, unweighted - filtered)
	var max_error := 0.0
	for y in view.size.y:
		for x in view.size.x:
			var uv := (Vector2(x, y) + Vector2(0.5, 0.5)) / Vector2(view.size)
			var expected := source.get_pixel(x, y).r + bilinear_red(level, uv)
			max_error = maxf(max_error, absf(expected - actual.get_pixel(x, y).r))
	check(largest_rejection > 0.1 and max_error < 0.04, "13-tap Karis reference: rejection %.3f max error %.5f" % [largest_rejection, max_error])
	box.free()
	view.size = Vector2i(333, 211)
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	env.bloom_enabled = false


# CPU reference on the neutral axis, where the Rec.709 transforms preserve gray.
func tonemap_gray(c: float, mode: int) -> float:
	if mode == YutrelEnvironment.TONE_MAPPING_ACES:
		return clampf((c * (c + 0.0245786) - 0.000090537) / (c * (0.983729 * c + 0.4329510) + 0.238081), 0, 1)
	var x := clampf((log(maxf(c, pow(2, -12.47393))) / log(2) + 12.47393) / 16.499999, 0, 1)
	var v := x * (x * (x * (x * (x * (15.5 * x - 40.14) + 31.96) - 6.868) + 0.4298) + 0.1191) - 0.00232
	return pow(clampf(v, 0, 1), 2.2 * (1.35 if mode == 1 else 1.0))


func grading() -> void:
	for mode in [0, 1, 2]:
		env.grading_tone_mapping = mode
		for gray in [0.0, 0.01, 0.04, 0.18, 0.5, 1.0, 4.0, 16.0]:
			env.sky_intensity = gray
			var expected := tonemap_gray(gray, mode)
			close_rgb(await center(), Color(expected, expected, expected), 0.015, "32^3 LUT mode %d at %.3f" % [mode, gray])
		# At a texel center only half-float storage and the gray-axis fit contribute error.
		for cell in [12, 17, 21]:
			var gray := pow(2.0, cell * 22.0 / 31.0 - 12.0) - 1.0 / 4096.0
			env.sky_intensity = gray
			var expected := tonemap_gray(gray, mode)
			close_rgb(await center(), Color(expected, expected, expected), 0.002, "Tone curve at LUT grid point")
	env.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env.sky_intensity = 0.3
	for mode in [3, 2]:
		env.grading_tone_mapping = mode
		for direction in [1.0, -1.0]:
			env.grading_temperature = 0.8 * direction
			var temp := await center()
			check((temp.r - temp.b) * direction > 0.04, "Bradford temperature %s" % temp)
			env.grading_temperature = 0
			env.grading_tint = 0.8 * direction
			var tint := await center()
			check(((tint.r + tint.b) * 0.5 - tint.g) * direction > 0.04, "Bradford tint %s" % tint)
			env.grading_tint = 0
	env.grading_tone_mapping = 3
	env.grading_saturation = 0
	for primary in [Color.RED, Color.GREEN]:
		env.sky_color = primary
		var neutral := await center()
		check(neutral.r > 0.04 and absf(neutral.r - neutral.g) < 0.01 and absf(neutral.g - neutral.b) < 0.01, "Desaturate %s" % primary)
	env.sky_color = Color.WHITE
	env.grading_saturation = 1
	env.grading_contrast = 1.5
	env.sky_intensity = 0.04
	var low := (await center()).r
	env.sky_intensity = 0.8
	check((await center()).r / low > 30.0, "Log contrast increases bright-to-dark ratio")
	env.grading_contrast = 1
	env.grading_shadows = Color.RED
	env.grading_highlights = Color.BLUE
	for gray in [0.01, 2.0]:
		env.sky_intensity = gray
		var tinted := await center()
		check(tinted.r > 10 * tinted.b if gray < 0.1 else tinted.b > 10 * tinted.r, "Luminance-selective grading: %s" % tinted)
	env.sky_intensity = 0.45
	env.grading_midtones = Color.GREEN
	close_rgb(await center(), Color(0, 0.45, 0), 0.002, "Midtones receive the middle luminance band")
	env.grading_midtones = Color.WHITE
	env.grading_shadows = Color.WHITE
	env.grading_highlights = Color.WHITE
	env.sky_color = Color(0.82, 0.44, 0.23)
	env.sky_intensity = 1
	var strip := ImageTexture.create_from_image(make_strip(true))
	env.grading_lut = strip
	var original: Color
	for mode in [3, 2]:
		env.grading_tone_mapping = mode
		env.grading_lut_intensity = 0
		original = await center()
		if mode == 3:
			close_rgb(original, env.sky_color.srgb_to_linear(), 0.002, "Zero LUT intensity")
		env.grading_lut_intensity = 1
		var swapped := await center()
		close_rgb(swapped, Color(original.b, original.g, original.r), 0.006, "sRGB strip swaps intermediate R/B in mode %d" % mode)
		if mode == 2:
			strip.update(make_strip(false))
			close_rgb(await center(), original, 0.006, "In-place LUT update invalidates the bake")
	env.grading_lut = ImageTexture.create_from_image(Image.create_empty(7, 3, false, Image.FORMAT_RGBA8))
	close_rgb(await center(), original, 0.001, "Invalid strip dimensions remain finite")
	env.grading_lut = null
	env.sky_color = Color.WHITE


func transfer() -> void:
	env.grading_tone_mapping = 2
	env.sky_intensity = 0.4
	env.output_debanding_enabled = false
	var clean := await snapshot()
	env.lens_vignette_intensity = 0.7
	var vignette := await snapshot()
	check(vignette.get_pixel(1, 1).r < clean.get_pixel(1, 1).r * 0.36, "Vignette darkens corners")
	close_rgb(vignette.get_pixelv(view.size / 2), clean.get_pixelv(view.size / 2), 0.0001, "Vignette preserves center")
	env.lens_vignette_intensity = 0
	env.output_debanding_enabled = true
	check((await snapshot()).get_data() == clean.get_data(), "HDR bypasses dither bit-for-bit")
	view.use_hdr_2d = false
	env.grading_tone_mapping = 3
	env.sky_intensity = 4.0
	env.lens_vignette_intensity = 0.7
	var clipped := (await snapshot()).get_pixel(0, 0)
	check(absf(clipped.r - Color(0.3, 0.3, 0.3).linear_to_srgb().r) < 0.012, "None clips display output before vignette")
	env.lens_vignette_intensity = 0
	env.sky_intensity = 0.4
	env.output_debanding_enabled = false
	var none := await snapshot()
	env.output_debanding_enabled = true
	check((await snapshot()).get_data() == none.get_data(), "Tone Mapping None bypasses dither on 8-bit target")

	# Render a smooth horizontal ramp. Adjacent rows have identical undithered radiance.
	var ramp := Image.create_empty(256, 2, false, Image.FORMAT_RGBA8)
	for x in 256:
		var v := lerpf(0.3, 0.75, float(x) / 255)
		for y in 2:
			ramp.set_pixel(x, y, Color(v, v, v))
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.albedo_texture = ImageTexture.create_from_image(ramp)
	var screen := MeshInstance3D.new()
	var quad := QuadMesh.new()
	quad.size = Vector2(12, 8)
	screen.mesh = quad
	screen.material_override = mat
	screen.position.z = -4
	view.add_child(screen)
	env.grading_tone_mapping = 2
	env.output_debanding_enabled = false
	var plain := await snapshot(3)
	env.output_debanding_enabled = true
	var dither := await snapshot()
	var count := 0
	var total := 0.0
	var maximum := 0.0
	for y in view.size.y:
		for x in view.size.x:
			var diff := dither.get_pixel(x, y).r - plain.get_pixel(x, y).r
			total += diff
			maximum = maxf(maximum, absf(diff))
			if absf(diff) > 0.001:
				count += 1
	check(absf(plain.get_pixel(10, 50).r - plain.get_pixel(280, 50).r) > 0.1, "8-bit ramp spans multiple levels")
	check(count > 100 and maximum < 1.1 / 255 and absf(total / (view.size.x * view.size.y)) < 0.1 / 255, "Zero-mean sub-LSB dither (changed %d, max %.6f)" % [count, maximum])
	digest.update(dither.get_data())
	screen.free()


func make_subject_volume_3d(hdr_log_perm: bool) -> ImageTexture3D:
	var slices: Array[Image] = []
	var fmt := Image.FORMAT_RGBAH if hdr_log_perm else Image.FORMAT_RGBA8
	for b in 16:
		var slice := Image.create_empty(16, 16, false, fmt)
		var ub := float(b) / 15.0
		for g in 16:
			var ug := float(g) / 15.0
			for r in 16:
				var ur := float(r) / 15.0
				if hdr_log_perm:
					slice.set_pixel(r, g, Color(ub, ur, ug, 1.0))
				else:
					slice.set_pixel(r, g, Color(ub, ug, ur, 1.0))
		slices.append(slice)
	var tex := ImageTexture3D.new()
	check(tex.create(fmt, 16, 16, 16, false, slices) == OK, "Create 16^3 subject grading ImageTexture3D")
	return tex


func subject_grading_test() -> void:
	view.use_hdr_2d = true
	view.size = Vector2i(256, 144)
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.fov = 60.0
	env.output_debanding_enabled = false
	env.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env.grading_lut = null
	env.sky_color = Color(0.8, 0.4, 0.2).linear_to_srgb()
	env.sky_intensity = 1.0

	var subj_shader := YutrelShader.new()
	subj_shader.code = """
import yutrel_material;
public struct MaterialParams {
	public float3 emit_rgb = float3(0.8, 0.4, 0.2);
	public float weight = 1.0;
};
public UnlitSurface evaluate_material(SurfaceInput input, MaterialParams p) {
	UnlitSurface s = default_unlit(input);
	s.color = p.emit_rgb;
	s.subject_grading = p.weight;
	return s;
}
"""
	check(subj_shader.get_last_error().is_empty(), "Compile subject grading test surface shader")
	var subj_mat := YutrelMaterial.new()
	subj_mat.shader = subj_shader
	subj_mat.set_shader_parameter("emit_rgb", Vector3(0.8, 0.4, 0.2))
	subj_mat.set_shader_parameter("weight", 1.0)

	var subj_mi := MeshInstance3D.new()
	var quad := QuadMesh.new()
	quad.size = Vector2(3.8, 5.0)
	subj_mi.mesh = quad
	subj_mi.position = Vector3(-1.9, 0.0, -4.0)
	subj_mi.material_override = subj_mat
	view.add_child(subj_mi)

	const PX_FG := Vector2i(56, 72)
	const PX_BG := Vector2i(200, 72)

	# 1. Texture2D 16^3 strip + Tonemapped sRGB shaper: swaps R<->B on subject only, background untouched, display alpha = 1.0.
	env.subject_grading_lut = ImageTexture.create_from_image(make_strip(true))
	env.subject_grading_shaper = YutrelEnvironment.SUBJECT_GRADING_SHAPER_TONEMAPPED_SRGB
	env.subject_grading_lut_intensity = 1.0
	var img_strip := await snapshot(3)
	var fg_full := img_strip.get_pixelv(PX_FG)
	var bg_full := img_strip.get_pixelv(PX_BG)
	close_rgb(fg_full, Color(0.2, 0.4, 0.8), 0.012, "Subject strip LUT swaps R/B on masked subject")
	close_rgb(bg_full, Color(0.8, 0.4, 0.2), 0.005, "Subject strip LUT leaves unmasked sky untouched")
	check(is_equal_approx(fg_full.a, 1.0) and is_equal_approx(bg_full.a, 1.0), "Non-transparent_bg output alpha stays 1.0")

	# Partial per-material weight (0.5) and partial environment intensity (0.5).
	subj_mat.set_shader_parameter("weight", 0.5)
	close_rgb((await snapshot(2)).get_pixelv(PX_FG), Color(0.5, 0.4, 0.5), 0.012, "Partial subject_grading=0.5 blends 50/50")
	subj_mat.set_shader_parameter("weight", 1.0)
	env.subject_grading_lut_intensity = 0.5
	close_rgb((await snapshot(2)).get_pixelv(PX_FG), Color(0.5, 0.4, 0.5), 0.012, "subject_grading_lut_intensity=0.5 blends 50/50")
	env.subject_grading_lut_intensity = 1.0

	# 2. ImageTexture3D 16^3 + Linear HDR Log2 shaper (min=-4 EV, max=+4 EV -> bias=0.0625, span=8 EV).
	# HDR input (3.9375, 0.9375, 0.1875) + 0.0625 = (4.0, 1.0, 0.25) -> log2 = (+2, 0, -2) -> u = (0.75, 0.50, 0.25).
	# Permuted 3D LUT returns (u.b, u.r, u.g) = (0.25, 0.75, 0.50).
	env.subject_grading_lut = make_subject_volume_3d(true)
	env.subject_grading_shaper = YutrelEnvironment.SUBJECT_GRADING_SHAPER_LINEAR_HDR_LOG2
	env.subject_grading_log_min_ev = -4.0
	env.subject_grading_log_max_ev = 4.0
	subj_mat.set_shader_parameter("emit_rgb", Vector3(3.9375, 0.9375, 0.1875))
	var img_3d := await snapshot(3)
	close_rgb(img_3d.get_pixelv(PX_FG), Color(0.25, 0.75, 0.50), 0.015, "3D LUT + Linear HDR Log2 shaper grades >1.0 HDR radiance accurately")
	close_rgb(img_3d.get_pixelv(PX_BG), Color(0.8, 0.4, 0.2), 0.005, "3D LUT + Linear HDR Log2 leaves background untouched")

	# 3. FogPass transmittance attenuates subject grading weight (a *= scalar_t).
	env.subject_grading_lut = make_subject_volume_3d(false)
	env.subject_grading_shaper = YutrelEnvironment.SUBJECT_GRADING_SHAPER_TONEMAPPED_SRGB
	subj_mat.set_shader_parameter("emit_rgb", Vector3(0.8, 0.4, 0.2))
	env.fog_enabled = true
	env.fog_volumetric_enabled = false
	env.fog_inscattering_color = Color.BLACK
	env.fog_density = 0.1732868 # exp(-0.1732868 * ~4.1) ≈ 0.5 transmittance!
	env.fog_height_falloff = 0.001
	var fg_fog := (await snapshot(3)).get_pixelv(PX_FG)
	# Without alpha attenuation, swapped R would be < B; with ~0.5 transmittance, R and B meet near the middle!
	check(fg_fog.r > 0.12 and fg_fog.b > 0.12 and absf(fg_fog.r - fg_fog.b) < 0.08,
			"Fog transmittance attenuates subject grading weight smoothly: %s" % [fg_fog])
	env.fog_enabled = false

	# 4. TransparentPass glass attenuates subject grading weight (a *= 1 - src_a).
	var glass_mat := YutrelMaterial.new()
	glass_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND
	glass_mat.set_shader_parameter("base_color", Color(0.0, 0.0, 0.0, 0.5))
	glass_mat.set_shader_parameter("roughness", 1.0)
	glass_mat.set_shader_parameter("specular", 0.0)
	var glass_mi := MeshInstance3D.new()
	glass_mi.mesh = quad
	glass_mi.position = Vector3(-1.9, 0.0, -3.5)
	glass_mi.material_override = glass_mat
	env.sky_intensity = 0.0
	view.add_child(glass_mi)
	var fg_glass := (await snapshot(3)).get_pixelv(PX_FG)
	# Subject (0.8, 0.4, 0.2) behind 50% black glass -> HDR (0.4, 0.2, 0.1) with attenuated mask a = 0.5 -> 50/50 mix with (0.1, 0.2, 0.4) = (0.25, 0.20, 0.25).
	close_rgb(fg_glass, Color(0.25, 0.20, 0.25), 0.015, "Transparent glass attenuates subject grading mask by (1 - alpha)")
	glass_mi.free()
	env.sky_intensity = 1.0

	# 5. transparent_bg = true preserves coverage alpha and bypasses subject_grading_lut.
	view.transparent_bg = true
	var img_tbg := await snapshot(3)
	var fg_tbg := img_tbg.get_pixelv(PX_FG)
	var bg_tbg := img_tbg.get_pixelv(PX_BG)
	close_rgb(fg_tbg, Color(0.8, 0.4, 0.2), 0.01, "transparent_bg bypasses subject_grading_lut")
	check(fg_tbg.a > 0.98 and bg_tbg.a < 0.02, "transparent_bg coverage alpha preserved: fg.a=%.3f bg.a=%.3f" % [fg_tbg.a, bg_tbg.a])
	view.transparent_bg = false

	# 6. Temporal upscaling of subject grading mask under FSR 2 (DLSS subject grading is covered in test_upscaler.gd).
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	env.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_QUALITY
	var img_up := await snapshot(8)
	close_rgb(img_up.get_pixelv(PX_FG), Color(0.2, 0.4, 0.8), 0.025, "Upscaled subject LUT (FSR 2) grades foreground")
	close_rgb(img_up.get_pixelv(PX_BG), Color(0.8, 0.4, 0.2), 0.025, "Upscaled subject LUT (FSR 2) isolates background")
	for x in range(110, 146):
		var c_edge := img_up.get_pixel(x, 72)
		check(is_finite(c_edge.r) and is_finite(c_edge.g) and is_finite(c_edge.b) and is_equal_approx(c_edge.a, 1.0),
				"Upscaled subject silhouette pixel finite with alpha=1 (x=%d)" % x)
	digest.update(img_up.get_data())

	# Also verify 8-bit SDR display target preserves output alpha = 1.0 with subject grading active.
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	view.use_hdr_2d = false
	var img_sdr := await snapshot(3)
	check(is_equal_approx(img_sdr.get_pixelv(PX_FG).a, 1.0) and is_equal_approx(img_sdr.get_pixelv(PX_BG).a, 1.0),
			"8-bit SDR output alpha stays 1.0 with subject grading active")

	env.subject_grading_lut = null
	subj_mi.free()


func run() -> void:
	properties()
	root.disable_3d = true
	view = SubViewport.new()
	view.size = Vector2i(129, 81)
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)
	camera = Camera3D.new()
	view.add_child(camera)
	camera.make_current()
	env = YutrelEnvironment.new()
	env.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env.sky_color = Color.WHITE
	env.rtao_enabled = false
	env.rt_reflection_enabled = false
	env.auto_exposure_enabled = true
	env.bloom_enabled = true
	view.add_child(env)
	var test_scene := preload("res://editor_scene.tscn").instantiate()
	var emitter: MeshInstance3D = test_scene.get_node("Box")
	test_scene.remove_child(emitter)
	test_scene.free()
	view.add_child(emitter)
	env.auto_exposure_min_ev = -0.25
	env.auto_exposure_max_ev = -0.25
	env.grading_lut = ImageTexture.create_from_image(make_strip(true))
	env.grading_temperature = 0.4
	env.lens_vignette_intensity = 0.65
	var combined := await snapshot(4)
	if OS.has_environment("YUTREL_POSTPROCESS_RELOAD_MARKER"):
		print("POSTPROCESS READY FOR RELOAD")
		while not FileAccess.file_exists(OS.get_environment("YUTREL_POSTPROCESS_RELOAD_MARKER")):
			await create_timer(0.1).timeout
	check((await snapshot(3)).get_data() == combined.get_data(), "Combined image survives shader reload")
	print("POSTPROCESS CACHE BEGIN")
	var same_strip := env.grading_lut
	env.grading_lut = same_strip
	env.bloom_intensity = 0.22
	env.lens_vignette_smoothness = 0.32
	await snapshot(3)
	env.grading_tint = 0.1
	await snapshot(4)
	print("POSTPROCESS CACHE END")
	env.grading_tint = 0
	env.lens_vignette_smoothness = 0.5
	emitter.free()
	env.auto_exposure_min_ev = -6
	env.auto_exposure_max_ev = 6
	env.grading_lut = null
	env.grading_temperature = 0
	env.lens_vignette_intensity = 0
	env.auto_exposure_enabled = false
	env.bloom_enabled = false
	env.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	await snapshot()
	digest.start(HashingContext.HASH_SHA256)
	digest.update(combined.get_data())
	await metering()
	await bloom_test()
	await firefly_filter()
	await grading()
	await transfer()
	await subject_grading_test()
	view.free()
	print("POSTPROCESS IMAGE ", digest.finish().hex_encode())
	print("POSTPROCESS RUNTIME PASS" if failures == 0 else "POSTPROCESS RUNTIME FAIL")
	quit(failures)
