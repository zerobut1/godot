extends SceneTree

# Partial 8x8 tiles exercise the classify/dispatch bounds on both axes.
const SIZE := Vector2i(162, 101)
const EDGE := 81
var view: SubViewport
var camera: Camera3D
var sky: YutrelEnvironment
var sun: DirectionalLight3D
var profile := YutrelSubsurfaceProfile.new()
var material := YutrelShaderMaterial.new()
var failures := 0
var material_changes := 0


func _initialize() -> void:
	run_test.call_deferred()


func check(ok: bool, message: String) -> void:
	if not ok:
		failures += 1
		push_error(message)


func snapshot(frames := 3) -> Image:
	for i in frames:
		await process_frame
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func rgb_error(c: Color) -> float:
	return maxf(absf(c.r), maxf(absf(c.g), absf(c.b)))


func image_error(a: Image, b: Image) -> float:
	var error := 0.0
	for y in SIZE.y:
		for x in SIZE.x:
			error = maxf(error, rgb_error(a.get_pixel(x, y) - b.get_pixel(x, y)))
	return error


func column(image: Image, x: int) -> Color:
	var total := Color(0, 0, 0, 0)
	for y in range(16, SIZE.y - 16):
		total += image.get_pixel(x, y)
	return total / float(SIZE.y - 32)


func test_resource() -> void:
	var other := YutrelSubsurfaceProfile.new()
	var id := other.get_profile_id()
	check(id > 0 and id <= 255 and id != profile.get_profile_id(), "Profiles have distinct 8-bit IDs")
	other = null
	other = YutrelSubsurfaceProfile.new()
	check(other.get_profile_id() == id, "Release recycles a profile slot")
	material.changed.connect(func(): material_changes += 1)
	material.subsurface_profile = profile
	check(material.subsurface_profile == profile, "Material retains the shared profile")
	var before := material_changes
	profile.mean_free_path_distance = 6.0
	profile.transmission_strength = 0.7
	check(is_equal_approx(profile.mean_free_path_distance, 6.0) and
			is_equal_approx(profile.transmission_strength, 0.7) and material_changes == before + 2,
			"Profile edits notify the material")
	material.subsurface_profile = other
	before = material_changes
	profile.transmission_tint = Color.RED
	check(material_changes == before, "Replacing a profile disconnects the old resource")
	material.subsurface_profile = profile
	var path := "user://skin_profile.tres"
	check(ResourceSaver.save(profile, path) == OK, "Save profile as a reusable resource")
	var saved := ResourceLoader.load(path, "YutrelSubsurfaceProfile", ResourceLoader.CACHE_MODE_IGNORE) as YutrelSubsurfaceProfile
	check(saved != null and saved.mean_free_path_color.is_equal_approx(profile.mean_free_path_color)
			and saved.mean_free_path_distance == profile.mean_free_path_distance
			and saved.get_profile_id() != profile.get_profile_id(), "Reloaded profile preserves parameters and receives its own live slot")


func test_uniform() -> void:
	material.set_shader_parameter("surface_mode", 0)
	var reference := await snapshot()
	check(reference.get_format() in [Image.FORMAT_RGBH, Image.FORMAT_RGBAH, Image.FORMAT_RGBF, Image.FORMAT_RGBAF],
			"Readback preserves linear HDR")
	var center := reference.get_pixelv(SIZE / 2)
	check(center.b > 0.05, "Reference plane receives direct light")
	material.set_shader_parameter("surface_mode", 1)
	for opacity: float in [0.0, 0.25, 1.0]:
		material.set_shader_parameter("opacity", opacity)
		var error := image_error(reference, await snapshot())
		print("SUBSURFACE uniform opacity=%s max_rgb_error=%.7f" % [opacity, error])
		check(error < 0.001, "Flat plane matches StandardSurface at opacity %s" % opacity)
	profile.scatter_tint = Color(0.5, 1, 1)
	var tinted := (await snapshot()).get_pixelv(SIZE / 2)
	check(absf(tinted.r - center.r * profile.scatter_tint.srgb_to_linear().r) < 0.001 and
			absf(tinted.g - center.g) < 0.001, "Bound profile slot uploads the edited sRGB tint as linear")
	material.subsurface_profile = null
	check(image_error(reference, await snapshot()) < 0.001, "Unbound materials use immutable white-tinted skin slot zero")
	material.subsurface_profile = profile
	profile.scatter_tint = Color.WHITE


func test_terminator() -> void:
	material.set_shader_parameter("light_step", true)
	material.set_shader_parameter("opacity", 0.0)
	var hard := await snapshot()
	material.set_shader_parameter("opacity", 1.0)
	var scattered := await snapshot()
	var dark := column(hard, EDGE - 3)
	var lit := column(hard, EDGE + 3)
	var bleed := column(scattered, EDGE - 3)
	print("SUBSURFACE step dark=%s lit=%s scatter=%s" % [dark, lit, bleed])
	check(rgb_error(dark) < 0.0001 and lit.b > 0.05, "Unscattered lighting has a sharp terminator")
	check(bleed.r > 0.01 and bleed.r / lit.r > 1.5 * bleed.g / lit.g and bleed.g > bleed.b,
			"Longer red mean free path carries warm light across the terminator")
	check(scattered.get_data() == (await snapshot()).get_data(), "Disabled upscaling produces deterministic taps")
	# Keep identical screen coverage and profile IDs, but pull the dark half forward
	# by 60 cm. Only the reconstructed 3D distance distinguishes the two surfaces.
	var foreground := MeshInstance3D.new()
	var half_plane := QuadMesh.new()
	half_plane.size = Vector2(1, 3)
	foreground.mesh = half_plane
	foreground.material_override = material
	foreground.position = Vector3(-0.5, 0.0, 0.6)
	view.add_child(foreground)
	var separated := column(await snapshot(), EDGE - 3)
	check(separated.r < 0.05 * bleed.r, "Depth separation suppresses transport across overlapping SSS surfaces")
	foreground.free()
	# On either side of an SSS/standard boundary, a homogeneous receiver preserves its radiance.
	for mode in [2, 3]:
		material.set_shader_parameter("surface_mode", mode)
		check(image_error(hard, await snapshot()) < 0.001, "No bleed or edge darkening at material boundary %d" % mode)
	material.set_shader_parameter("surface_mode", 1)

	# Isolate both GGX lobes with black scatter tint, then compare their profile with the
	# highlight measured by subtracting diffuse-only from the fully scattered frame.
	material.set_shader_parameter("highlight", 0.5)
	profile.scatter_tint = Color.BLACK
	var primary := await snapshot()
	material.set_shader_parameter("lobe_weight", 1.0)
	var secondary := await snapshot()
	material.set_shader_parameter("lobe_weight", 0.4)
	var spec := await snapshot()
	var peak := column(spec, EDGE + 2)
	var a := column(primary, EDGE + 2)
	var b := column(secondary, EDGE + 2)
	check(a.r > b.r + 0.05 and rgb_error(peak - a.lerp(b, 0.4)) < 0.005,
			"Dual-lobe GGX interpolates distinct primary and secondary responses")
	profile.scatter_tint = Color.WHITE
	var combined := await snapshot()
	var error := 0.0
	for y in SIZE.y:
		for x in SIZE.x:
			var response := combined.get_pixel(x, y) - scattered.get_pixel(x, y)
			error = maxf(error, rgb_error(response - spec.get_pixel(x, y)))
	print("SUBSURFACE separated highlight peak=%s max_rgb_error=%.7f" % [peak, error])
	check(error < 0.003 and rgb_error(column(spec, EDGE - 1)) < 0.0001, "Scattering preserves the sharp specular stripe")


func test_lighting_paths() -> void:
	material.set_shader_parameter("light_step", false)
	sun.hide()
	sky.sky_color = Color.WHITE
	sky.sky_intensity = 0.5
	var indirect := await snapshot()
	check(column(indirect, EDGE).b > 0.1, "IBL lights the split receiver")
	sky.sky_intensity = 0.0
	var local := OmniLight3D.new()
	local.position = Vector3(0.12, 0.0, 0.3)
	local.omni_range = 3.0
	view.add_child(local)
	check(column(await snapshot(), EDGE).b > 0.01, "Local raster light reaches the split receiver")
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	local.shadow_enabled = true
	check(column(await snapshot(), EDGE).b > 0.01, "RT-shadowed local light reaches the split receiver")
	local.free()
	sky.sky_intensity = 1.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var lumen := column(await snapshot(16), EDGE)
	check(is_finite(lumen.r) and lumen.b > 0.01, "Lumen composite lights the split receiver")
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.sky_intensity = 0.0
	sun.show()
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.fov = 27
	material.set_shader_parameter("light_step", true)
	check(column(await snapshot(), EDGE - 3).r > 0.005, "Perspective camera preserves physical scattering")
	sky.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_NATIVE_AA
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	var temporal := column(await snapshot(12), EDGE - 3)
	check(is_finite(temporal.r) and temporal.r > 0.005, "FSR2 Native AA resolves the scattered terminator")


func run_test() -> void:
	test_resource()
	root.disable_3d = true
	view = SubViewport.new()
	view.size = SIZE
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)
	camera = Camera3D.new()
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 0.5
	camera.position.z = 1.0
	view.add_child(camera)
	camera.make_current()
	sky = YutrelEnvironment.new()
	sky.tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	sky.debanding_enabled = false
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sky.rtao_enabled = false
	sky.rt_reflection_enabled = false
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	view.add_child(sky)
	sun = DirectionalLight3D.new()
	view.add_child(sun)
	material.shader = load("res://skin.slang")
	check(material.shader != null and material.shader.get_last_error().is_empty(), "Compile procedural skin shader")
	var plane := MeshInstance3D.new()
	var quad := QuadMesh.new()
	quad.size = Vector2(3, 3)
	plane.mesh = quad
	plane.material_override = material
	view.add_child(plane)
	await test_uniform()
	await test_terminator()
	await test_lighting_paths()
	print("SUBSURFACE RUNTIME PASS" if failures == 0 else "SUBSURFACE RUNTIME FAIL")
	quit(failures)
