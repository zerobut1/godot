extends SceneTree

const SIZE := Vector2i(320, 180)
const BOOL_PROPERTIES := ["dof_enabled", "motion_blur_enabled", "lens_flare_enabled"]
# Each tuple holds the default, lower bound and upper bound.
const INT_PROPERTIES := {
	"dof_blade_count": [0, 0, 9],
	"motion_blur_sample_count": [8, 4, 16],
	"lens_flare_ghost_count": [4, 1, 8],
}
const FLOAT_PROPERTIES := {
	"dof_focus_distance": [5.0, 0.05, 10000.0],
	"dof_fstop": [2.8, 0.7, 32.0],
	"dof_sensor_height_mm": [24.0, 4.0, 70.0],
	"dof_max_blur_radius": [16.0, 1.0, 48.0],
	"dof_blade_rotation": [0.0, -180.0, 180.0],
	"motion_blur_amount": [0.5, 0.0, 2.0],
	"motion_blur_max_velocity_percent": [5.0, 0.5, 15.0],
	"lens_flare_intensity": [0.2, 0.0, 4.0],
	"lens_flare_threshold": [8.0, 0.0, 64.0],
	"lens_flare_ghost_dispersal": [0.4, 0.05, 1.0],
	"lens_flare_halo_intensity": [0.25, 0.0, 2.0],
	"lens_flare_halo_radius": [0.55, 0.1, 0.9],
	"lens_flare_chromatic_shift": [0.01, 0.0, 0.1],
	"lens_chromatic_aberration": [0.0, 0.0, 1.0],
	"lens_film_grain_intensity": [0.0, 0.0, 1.0],
	"lens_film_grain_size": [1.0, 0.5, 4.0],
}

var view: SubViewport
var camera: Camera3D
var env: YutrelEnvironment
var failures := 0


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


func check_finite(image: Image, label: String) -> void:
	check(image.get_size() == view.size, label + " output dimensions")
	for y in image.get_height():
		for x in image.get_width():
			var c := image.get_pixel(x, y)
			if not (is_finite(c.r) and is_finite(c.g) and is_finite(c.b) and is_finite(c.a)):
				check(false, "%s non-finite pixel (%d, %d) %s" % [label, x, y, c])
				return


func test_properties() -> void:
	var node := YutrelEnvironment.new()
	for key in BOOL_PROPERTIES:
		check(node.get(key) == false, key + " default")
		node.set(key, true)
	for key in INT_PROPERTIES:
		var spec: Array = INT_PROPERTIES[key]
		check(node.get(key) == spec[0], key + " default")
		node.set(key, -100)
		check(node.get(key) == spec[1], key + " minimum")
		node.set(key, 100)
		check(node.get(key) == spec[2], key + " maximum")
		node.set(key, spec[2] - 1)
	for key in FLOAT_PROPERTIES:
		var spec: Array = FLOAT_PROPERTIES[key]
		check(is_equal_approx(node.get(key), spec[0]), key + " default")
		node.set(key, -20000.0)
		check(is_equal_approx(node.get(key), spec[1]), key + " minimum")
		node.set(key, 20000.0)
		check(is_equal_approx(node.get(key), spec[2]), key + " maximum")
		var value := lerpf(spec[1], spec[2], 0.37)
		node.set(key, value)
		for invalid in [NAN, INF, -INF]:
			node.set(key, invalid)
			check(is_equal_approx(node.get(key), value), key + " rejects non-finite values")

	const PATH := "user://cinematic_post_environment.tscn"
	var packed := PackedScene.new()
	check(packed.pack(node) == OK, "Pack camera settings")
	check(ResourceSaver.save(packed, PATH) == OK, "Save camera settings")
	var loaded := ResourceLoader.load(PATH, "PackedScene", ResourceLoader.CACHE_MODE_IGNORE) as PackedScene
	check(loaded != null, "Load camera settings")
	if loaded != null:
		var copy := loaded.instantiate() as YutrelEnvironment
		for key in BOOL_PROPERTIES + INT_PROPERTIES.keys():
			check(copy.get(key) == node.get(key), key + " round trip")
		for key in FLOAT_PROPERTIES:
			check(is_equal_approx(copy.get(key), node.get(key)), key + " round trip")
		copy.free()
	node.free()


# Position camera-facing quads by their pixel edges at the chosen view depth.
func pixel_scale(depth: float) -> float:
	return 2.0 * depth * tan(deg_to_rad(camera.fov * 0.5)) / view.size.y


func emitter(rect: Rect2, depth: float, color: Color, energy: float) -> MeshInstance3D:
	var material := StandardMaterial3D.new()
	material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	material.albedo_color = Color.BLACK
	material.emission_enabled = true
	material.emission = color
	material.emission_energy_multiplier = energy
	var quad := QuadMesh.new()
	quad.size = rect.size * pixel_scale(depth)
	quad.material = material
	var instance := MeshInstance3D.new()
	instance.mesh = quad
	var offset := (rect.get_center() - Vector2(view.size) * 0.5) * pixel_scale(depth)
	instance.position = Vector3(offset.x, -offset.y, -depth)
	view.add_child(instance)
	return instance


func mean_red(image: Image, area: Rect2i) -> float:
	var total := 0.0
	for y in range(area.position.y, area.end.y):
		for x in range(area.position.x, area.end.x):
			total += image.get_pixel(x, y).r
	return total / area.get_area()


func test_dof() -> void:
	var near_quad := emitter(Rect2(56, 42, 64, 96), 0.8, Color.RED, 1.0)
	var target := emitter(Rect2(40, 26, 152, 128), 2.0, Color.GREEN, 1.0)
	var dot := emitter(Rect2(238, 88, 4, 4), 12.0, Color.WHITE, 8.0)
	env.dof_focus_distance = 2.0
	env.dof_fstop = 1.0
	env.dof_sensor_height_mm = 36.0
	env.dof_max_blur_radius = 48.0
	env.dof_enabled = false
	var sharp := await snapshot(4)
	var halo := Rect2i(244, 88, 3, 4)
	var edge := Rect2i(121, 72, 3, 36)
	check(sharp.get_pixel(240, 90).r > 7.0 and mean_red(sharp, halo) < 0.001, "Sharp far emitter")
	check(sharp.get_pixel(119, 90).r > 0.9 and mean_red(sharp, edge) < 0.001, "Sharp foreground edge")
	env.dof_enabled = true
	var blurred := await snapshot()
	check_finite(blurred, "Circular DOF")
	check(blurred.get_pixel(240, 90).r < sharp.get_pixel(240, 90).r * 0.8, "DOF lowers far peak")
	check(mean_red(blurred, halo) > mean_red(sharp, halo) + 0.005, "Far bokeh spreads energy")
	check(mean_red(blurred, edge) > mean_red(sharp, edge) + 0.02, "Foreground overlaps the focus plane")
	check(blurred.get_pixel(160, 90).g > 0.95, "Focus target stays sharp")
	env.dof_blade_count = 2
	check((await snapshot()).get_data() == blurred.get_data(), "Two blades use the circular aperture")
	env.dof_blade_count = 6
	env.dof_blade_rotation = 30.0
	var hexagonal := await snapshot()
	check_finite(hexagonal, "Hexagonal DOF")
	check(hexagonal.get_data() != blurred.get_data(), "Diaphragm changes bokeh")
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	env.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_QUALITY
	var resolved := await snapshot(8)
	check_finite(resolved, "FSR2 Quality with DOF")
	check(resolved.get_pixel(160, 90).g > 0.8, "Upscaled focus target")
	check(mean_red(resolved, edge) > 0.02, "Upscaled depth tracks foreground silhouette")
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	env.dof_enabled = false
	check((await snapshot(3)).get_data() == sharp.get_data(), "Disabling DOF restores native image")
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 2.0 * pixel_scale(2.0) * view.size.y
	var ortho := await snapshot(3)
	env.dof_enabled = true
	check((await snapshot()).get_data() == ortho.get_data(), "Orthographic projection has zero CoC")
	env.dof_enabled = false
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	near_quad.free()
	target.free()
	dot.free()


func test_motion_blur() -> void:
	var bar := emitter(Rect2(140, 30, 8, 120), 3.0, Color.WHITE, 4.0)
	var blocker := emitter(Rect2(166, 40, 6, 100), 1.0, Color.BLACK, 1.0)
	var trail := Rect2i(150, 64, 5, 52)
	var delta := 16.0 * pixel_scale(3.0)
	var start_x := bar.position.x
	await snapshot(3)
	bar.position.x = start_x + delta
	var sharp := await snapshot(1)
	check(mean_red(sharp, trail) < 0.001 and sharp.get_pixel(160, 90).r > 3.9, "Sharp moving bar")
	bar.position.x = start_x
	env.motion_blur_enabled = true
	env.motion_blur_amount = 1.0
	await snapshot(3)
	bar.position.x = start_x + delta
	var moving := await snapshot(1)
	check_finite(moving, "Motion blur")
	check(mean_red(moving, trail) > mean_red(sharp, trail) + 0.05, "Moving bar leaves a trail")
	check(mean_red(moving, Rect2i(167, 64, 4, 52)) < 0.001, "Stationary foreground occludes moving bar")
	var still := await snapshot(3)
	check(still.get_data() == sharp.get_data(), "Stationary bar stays pixel-identical")
	env.motion_blur_enabled = false
	blocker.free()
	bar.free()


func test_flare() -> void:
	var light := emitter(Rect2(68, 33, 24, 24), 3.0, Color.WHITE, 16.0)
	var ghost := Rect2i(236, 131, 8, 8)
	env.bloom_enabled = false
	var dark := await snapshot(3)
	check(dark.get_pixel(80, 45).r > 15.0 and mean_red(dark, ghost) < 0.001, "Isolated HDR flare source")
	env.lens_flare_enabled = true
	env.lens_flare_intensity = 1.0
	env.lens_flare_threshold = 1.0
	# The fifth ghost maps (0.75, 0.75) exactly to (0.25, 0.25).
	env.lens_flare_ghost_count = 5
	env.lens_flare_ghost_dispersal = 0.4
	env.lens_flare_halo_intensity = 0.0
	var flare := await snapshot()
	check(mean_red(flare, ghost) > mean_red(dark, ghost) + 0.05, "Opposite ghost without bloom or halo")
	env.lens_flare_threshold = 32.0
	check(mean_red(await snapshot(), ghost) < 0.001, "Flare threshold rejects dimmer source")
	env.lens_flare_threshold = 1.0
	env.lens_flare_halo_intensity = 0.35
	env.bloom_enabled = true
	env.bloom_intensity = 1.0
	var combined := await snapshot()
	check_finite(combined, "Bloom and flare")
	check(mean_red(combined, ghost) > 0.05, "Ghost survives bloom")
	var outside := Rect2i(94, 41, 3, 8)
	check(mean_red(combined, outside) > mean_red(flare, outside) + 0.01, "Bloom adds local glow")
	env.lens_flare_enabled = false
	env.bloom_enabled = false
	light.free()


func edge_separation(image: Image) -> float:
	var peak := 0.0
	for x in range(20, 29):
		var c := image.get_pixel(x, 16)
		peak = maxf(peak, absf(c.r - c.b))
	return peak


func variance(image: Image) -> float:
	var sum := 0.0
	var squares := 0.0
	for y in range(58, 122):
		for x in range(128, 192):
			var value := image.get_pixel(x, y).r
			sum += value
			squares += value * value
	var mean := sum / 4096.0
	return squares / 4096.0 - mean * mean


func test_lens_finish() -> void:
	var white := emitter(Rect2(24, 4, 64, 64), 3.0, Color.WHITE, 1.0)
	var plain := await snapshot(3)
	env.lens_chromatic_aberration = 0.8
	var shifted := await snapshot()
	check(edge_separation(shifted) > edge_separation(plain) + 0.1, "Lateral chromatic separation at corner")
	env.lens_chromatic_aberration = 0.0
	white.free()
	env.sky_intensity = 0.4
	var gray := await snapshot(3)
	check(absf(gray.get_pixel(160, 90).r - 0.4) < 0.005, "Uniform gray background")
	env.lens_film_grain_intensity = 0.6
	var grain := await snapshot()
	check(variance(grain) > variance(gray) + 0.0001, "Grain increases midtone variance")
	check((await snapshot(1)).get_data() != grain.get_data(), "Temporal grain changes between frames")
	view.use_hdr_2d = false
	var display_grain := await snapshot(3)
	env.lens_film_grain_intensity = 0.0
	check(variance(display_grain) > variance(await snapshot()) + 0.0001, "Grain on sRGB output")
	view.use_hdr_2d = true
	env.sky_intensity = 0.0


func test_combined() -> void:
	var light := emitter(Rect2(68, 33, 24, 24), 8.0, Color.WHITE, 16.0)
	var target := emitter(Rect2(136, 66, 48, 48), 2.0, Color.GREEN, 1.0)
	var bar := emitter(Rect2(200, 45, 10, 90), 0.8, Color.RED, 2.0)
	env.dof_enabled = true
	env.motion_blur_enabled = true
	env.lens_flare_enabled = true
	env.lens_chromatic_aberration = 0.8
	env.lens_film_grain_intensity = 0.6
	env.bloom_enabled = true
	env.auto_exposure_min_ev = 0.0
	env.auto_exposure_max_ev = 0.0
	env.auto_exposure_enabled = true
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	check_finite(await snapshot(6), "Combined effects after upscaling")
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	check_finite(await snapshot(4), "Combined effects")
	view.size = Vector2i(321, 181)
	view.transparent_bg = true
	await snapshot(3)
	bar.position.x += 12.0 * pixel_scale(0.8)
	var stress := await snapshot(1)
	check_finite(stress, "Odd transparent viewport with motion")
	check(stress.get_pixel(4, 4).a < 0.01 and stress.get_pixel(160, 90).a > 0.99, "Transparent and opaque alpha")
	# Keep every compute pass live for hot reload, with a stationary camera
	# and no frame-dependent grain in the embedded parity image.
	env.auto_exposure_enabled = false
	env.lens_film_grain_intensity = 0.0
	var image := await snapshot(4)
	check_finite(image, "Deterministic combined image")
	if OS.has_environment("YUTREL_CINEMATIC_POST_RELOAD_MARKER"):
		print("CINEMATIC_POST READY FOR RELOAD")
		var marker := OS.get_environment("YUTREL_CINEMATIC_POST_RELOAD_MARKER")
		while not FileAccess.file_exists(marker):
			await create_timer(0.1).timeout
	check((await snapshot(3)).get_data() == image.get_data(), "Static image survives redraw and shader reload")
	var digest := HashingContext.new()
	digest.start(HashingContext.HASH_SHA256)
	digest.update(image.get_data())
	print("CINEMATIC_POST IMAGE ", digest.finish().hex_encode())
	light.free()
	target.free()
	bar.free()


func run() -> void:
	test_properties()
	root.disable_3d = true
	view = SubViewport.new()
	view.size = SIZE
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)
	camera = Camera3D.new()
	camera.fov = 30.0
	camera.keep_aspect = Camera3D.KEEP_HEIGHT
	view.add_child(camera)
	camera.make_current()
	env = YutrelEnvironment.new()
	env.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	env.rtao_enabled = false
	env.rt_reflection_enabled = false
	env.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	env.sky_color = Color.WHITE
	env.sky_intensity = 0.0
	env.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env.output_debanding_enabled = false
	env.bloom_enabled = false
	env.auto_exposure_enabled = false
	view.add_child(env)
	await test_dof()
	await test_motion_blur()
	await test_flare()
	await test_lens_finish()
	await test_combined()
	view.free()
	print("CINEMATIC_POST PASS" if failures == 0 else "CINEMATIC_POST FAILURES=%d" % failures)
	quit(failures)
