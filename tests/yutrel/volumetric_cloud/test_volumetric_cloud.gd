extends SceneTree

const SIZE := Vector2i(384, 216)
const SKY := Rect2i(0, 0, 384, 150)
const CENTER := Rect2i(160, 92, 64, 32)
const MIRROR := Rect2i(176, 78, 32, 22)

var view: SubViewport
var camera: Camera3D
var env_node: YutrelEnvironment
var sun: DirectionalLight3D
var failures := 0


func _initialize() -> void:
	run.call_deferred()


func check(condition: bool, description: String) -> void:
	if not condition:
		failures += 1
		push_error("VOLUMETRIC_CLOUD CHECK FAILED: " + description)


func snapshot(frames: int = 3) -> Image:
	for _i in frames:
		await process_frame
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func check_finite(image: Image, label: String) -> void:
	check(image.get_size() == view.size, "%s viewport dimensions" % label)
	for y in image.get_height():
		for x in image.get_width():
			var c := image.get_pixel(x, y)
			if not (is_finite(c.r) and is_finite(c.g) and is_finite(c.b) and is_finite(c.a)):
				check(false, "%s non-finite pixel (%d,%d) %s" % [label, x, y, str(c)])
				return


func record_image(label: String, image: Image) -> void:
	check_finite(image, label)
	var context := HashingContext.new()
	context.start(HashingContext.HASH_SHA256)
	context.update(image.get_data())
	print("IMAGE %s %s" % [label, context.finish().hex_encode()])


func mean_luminance(image: Image, region: Rect2i) -> float:
	var total := 0.0
	for y in range(region.position.y, region.end.y):
		for x in range(region.position.x, region.end.x):
			total += image.get_pixel(x, y).get_luminance()
	return total / region.get_area()


func mean_delta(a: Image, b: Image, region: Rect2i) -> float:
	var total := 0.0
	for y in range(region.position.y, region.end.y):
		for x in range(region.position.x, region.end.x):
			var d := a.get_pixel(x, y) - b.get_pixel(x, y)
			total += absf(d.r) + absf(d.g) + absf(d.b)
	return total / (3.0 * region.get_area())


func set_sun(elevation: float) -> void:
	var angle := deg_to_rad(elevation)
	var to_sun := Vector3(0.0, sin(angle), -cos(angle))
	sun.look_at_from_position(Vector3.ZERO, -to_sun, Vector3.UP)


func test_sky() -> void:
	set_sun(60.0)
	camera.look_at(camera.position + Vector3(0.0, 0.45, -1.0), Vector3.UP)
	var clear := await snapshot()
	check_finite(clear, "clear")
	env_node.cloud_enabled = true
	env_node.cloud_coverage = 0.0
	check((await snapshot()).get_data() == clear.get_data(), "Zero coverage preserves the clear sky")

	env_node.cloud_coverage = 0.55
	env_node.cloud_type = 0.5
	var noon := await snapshot()
	record_image("noon", noon)
	check(mean_delta(clear, noon, SKY) > 0.002, "Noon cumulus visibly changes the clear sky")
	check(mean_luminance(noon, SKY) > 0.01, "Noon sky has positive radiance")

	env_node.cloud_coverage = 1.0
	env_node.cloud_density = 0.085
	var overcast := await snapshot()
	record_image("overcast", overcast)
	check(mean_delta(noon, overcast, SKY) > 0.002, "Overcast differs from noon cumulus")
	check(mean_luminance(overcast, SKY) > 0.005, "Dense clouds retain scattered light")

	# A white light and disabled disc isolate the forward lobe from a colored source or solar peak.
	set_sun(4.0)
	env_node.cloud_coverage = 0.63
	env_node.cloud_density = 0.045
	var sunset := await snapshot()
	record_image("sunset", sunset)
	check(mean_delta(noon, sunset, SKY) > 0.005 and mean_delta(overcast, sunset, SKY) > 0.005,
			"Golden hour is distinct from both daytime skies")
	env_node.cloud_phase_g1 = 0.0
	var without_forward := await snapshot()
	env_node.cloud_phase_g1 = 0.8
	# The sun projects below image center. Compare the same rays with only g1 changed,
	# so neither the atmospheric horizon nor the background sky can satisfy the check.
	var brightened := 0
	var warm := 0
	var peak_gain := 0.0
	for y in range(96, 172):
		for x in range(136, 248):
			var gain := sunset.get_pixel(x, y) - without_forward.get_pixel(x, y)
			peak_gain = maxf(peak_gain, gain.get_luminance())
			if gain.get_luminance() > 0.002:
				brightened += 1
				if gain.r > 1.1 * gain.b:
					warm += 1
	print("CLOUD SUNSET peak_gain=%.5f brightened=%d warm=%d" % [peak_gain, brightened, warm])
	check(brightened > 8 and peak_gain > 0.005, "Sun-facing cloud silver lining responds to g1")
	check(warm > 8, "Forward scattered sunlight is warmer at sunset")


func test_skybox() -> void:
	# A skybox samples mip zero. Reflections must not add a second cloud layer
	# to it, and preparing the lighting LUTs must not replace the chosen sky.
	env_node.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	env_node.cloud_enabled = false
	var clear := await snapshot()
	env_node.cloud_enabled = true
	env_node.cloud_coverage = 0.0
	check((await snapshot()).get_data() == clear.get_data(), "Cloud LUTs preserve a constant sky")
	env_node.cloud_coverage = 0.55
	var visible := await snapshot()
	check(mean_delta(clear, visible, SKY) > 0.002, "Clouds are visible over a non-atmosphere sky")
	env_node.cloud_reflection_enabled = true
	var reflected := await snapshot()
	check(reflected.get_data() == visible.get_data(), "Cloud IBL leaves skybox compositing unchanged")
	print("CLOUD STATIC IBL BEGIN")
	check((await snapshot(4)).get_data() == reflected.get_data(), "Zero wind yields stable clouds")
	print("CLOUD STATIC IBL END")
	env_node.cloud_reflection_enabled = false
	env_node.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE


func test_shadow_and_reflection() -> void:
	# Force complete cloud cover above the test geometry independent of the procedural weather.
	var weather := Image.create(8, 8, false, Image.FORMAT_RGBA8)
	weather.fill(Color(1.0, 1.0, 0.5))
	var weather_map := ImageTexture.create_from_image(weather)
	env_node.cloud_weather_map = weather_map
	env_node.cloud_density = 0.09
	env_node.cloud_coverage = 1.0
	env_node.cloud_shadow_strength = 1.0
	set_sun(60.0)

	var ground := MeshInstance3D.new()
	var plane := PlaneMesh.new()
	plane.size = Vector2(160.0, 160.0)
	ground.mesh = plane
	var matte := StandardMaterial3D.new()
	matte.roughness = 1.0
	matte.metallic_specular = 0.0
	ground.material_override = matte
	view.add_child(ground)
	camera.look_at(Vector3(0.0, 0.0, -10.0), Vector3.UP)
	# Neither ordinary shadows nor a cloud IBL bake can contribute to this difference.
	env_node.cloud_shadow_enabled = false
	var sunlit := mean_luminance(await snapshot(), CENTER)
	env_node.cloud_shadow_enabled = true
	var shadowed := mean_luminance(await snapshot(), CENTER)
	print("CLOUD GROUND sunlit=%.5f shadowed=%.5f" % [sunlit, shadowed])
	check(sunlit > 0.05 and shadowed < 0.95 * sunlit, "Cloud mask attenuates direct sun on ground")
	ground.free()

	var ball := MeshInstance3D.new()
	var sphere := SphereMesh.new()
	sphere.radius = 1.0
	sphere.height = 2.0
	ball.mesh = sphere
	ball.position = camera.position + Vector3(0.0, 0.0, -3.5)
	var mirror := StandardMaterial3D.new()
	mirror.metallic = 1.0
	mirror.roughness = 0.04
	ball.material_override = mirror
	view.add_child(ball)
	camera.look_at(ball.position, Vector3.UP)
	sun.sky_mode = DirectionalLight3D.SKY_MODE_SKY_ONLY
	env_node.cloud_shadow_enabled = false
	env_node.cloud_enabled = false
	var baseline := await snapshot()
	env_node.cloud_enabled = true
	var off := await snapshot()
	# MIRROR is entirely inside the upper hemisphere of the sphere, facing the sky.
	check(mean_delta(off, baseline, MIRROR) < 0.0001, "Opaque foreground rejects clouds behind it")
	env_node.cloud_reflection_enabled = true
	var reflected := await snapshot()
	var change := mean_delta(off, reflected, MIRROR)
	print("CLOUD IBL mirror_delta=%.5f" % change)
	check(change > 0.002, "Reflected clouds appear on a mirror sphere via IBL")
	# Keep the texture RID and mutate only its pixels. The revision must invalidate the bake.
	weather.fill(Color(0.0, 0.0, 0.5))
	weather_map.update(weather)
	var cleared := await snapshot()
	check(mean_delta(off, cleared, MIRROR) < 0.0005, "Updated weather map refreshes reflected clouds")
	weather.fill(Color(1.0, 1.0, 0.5))
	weather_map.update(weather)
	ball.free()
	sun.sky_mode = DirectionalLight3D.SKY_MODE_LIGHT_AND_SKY


func test_motion_and_fog() -> void:
	var wall := MeshInstance3D.new()
	var box := BoxMesh.new()
	box.size = Vector3(6.0, 28.0, 1.0)
	wall.mesh = box
	wall.position = Vector3(0.0, 10.0, -25.0)
	var black := StandardMaterial3D.new()
	black.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	black.albedo_color = Color.BLACK
	wall.material_override = black
	view.add_child(wall)
	camera.look_at(wall.position, Vector3.UP)
	env_node.cloud_tracing_resolution = YutrelEnvironment.CLOUD_TRACE_QUARTER
	env_node.cloud_temporal_reprojection = true
	env_node.fog_enabled = true
	env_node.fog_density = 0.03
	env_node.fog_height_offset = camera.position.y
	env_node.fog_volumetric_enabled = true
	env_node.fog_volumetric_temporal_reprojection = false
	env_node.fog_volumetric_indirect_intensity = 0.0
	env_node.fog_volumetric_view_distance = 64.0
	# A black, unshaded occluder makes the measured signal come from the intervening fog.
	var fog_region := Rect2i(183, 90, 18, 36)
	var lit := mean_luminance(await snapshot(), fog_region)
	env_node.cloud_shadow_enabled = true
	var shaded := mean_luminance(await snapshot(), fog_region)
	print("CLOUD FOG lit=%.5f shaded=%.5f" % [lit, shaded])
	check(lit > 0.001 and shaded < 0.97 * lit, "Clouds reduce sunlight scattered by froxels")

	env_node.cloud_weather_map = null
	env_node.cloud_coverage = 0.68
	env_node.fog_volumetric_temporal_reprojection = true
	sun.shadow_enabled = true
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	for i in 6:
		camera.position.x += 1.0
		camera.look_at(Vector3(0.0, 11.0 + i, -40.0), Vector3.UP)
		await process_frame
		await RenderingServer.frame_post_draw
	check_finite(await snapshot(1), "moving camera with CSM, clouds and fog")
	view.size = Vector2i(237, 135)
	check_finite(await snapshot(), "odd viewport")
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	env_node.cloud_tracing_resolution = YutrelEnvironment.CLOUD_TRACE_FULL
	check_finite(await snapshot(), "full resolution with fog")
	env_node.cloud_enabled = false
	check_finite(await snapshot(), "fog without clouds")
	view.size = SIZE
	env_node.cloud_enabled = true
	env_node.cloud_tracing_resolution = YutrelEnvironment.CLOUD_TRACE_QUARTER
	check_finite(await snapshot(), "cloud history after resize and re-enable")
	env_node.fog_enabled = false
	sun.shadow_enabled = false
	wall.free()


func test_hot_reload() -> void:
	if not OS.has_environment("YUTREL_VOLUMETRIC_CLOUD_RELOAD_MARKER"):
		return
	# Keep an opaque receiver visible so the shadow-mask pass runs while its shaders reload.
	var receiver := MeshInstance3D.new()
	receiver.mesh = BoxMesh.new()
	receiver.position = camera.position + Vector3(0.0, 0.0, -3.0)
	view.add_child(receiver)
	env_node.cloud_temporal_reprojection = false
	env_node.cloud_tracing_resolution = YutrelEnvironment.CLOUD_TRACE_FULL
	camera.look_at(camera.position + Vector3(0.0, 0.5, -1.0), Vector3.UP)
	var before := await snapshot()
	print("VOLUMETRIC_CLOUD READY FOR RELOAD")
	var marker := OS.get_environment("YUTREL_VOLUMETRIC_CLOUD_RELOAD_MARKER")
	while not FileAccess.file_exists(marker):
		await create_timer(0.1).timeout
	check((await snapshot()).get_data() == before.get_data(), "Hot reload preserves stationary clouds")
	receiver.free()


func run() -> void:
	root.disable_3d = true
	RenderingServer.viewport_set_disable_2d(root.get_viewport_rid(), true)
	view = SubViewport.new()
	view.size = SIZE
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)

	camera = Camera3D.new()
	camera.position = Vector3(0.0, 10.0, 0.0)
	camera.near = 0.1
	camera.far = 10000.0
	camera.fov = 70.0
	view.add_child(camera)
	camera.make_current()
	sun = DirectionalLight3D.new()
	sun.light_energy = 3.0
	sun.shadow_enabled = false
	view.add_child(sun)

	env_node = YutrelEnvironment.new()
	check(not env_node.cloud_enabled and env_node.cloud_tracing_resolution == YutrelEnvironment.CLOUD_TRACE_QUARTER,
			"Clouds are opt-in and default to quarter resolution")
	env_node.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	env_node.atmosphere_sun_disc_enabled = false
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env_node.rtao_enabled = false
	env_node.rt_reflection_enabled = false
	env_node.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env_node.output_debanding_enabled = false
	env_node.cloud_wind_velocity = Vector2.ZERO
	env_node.cloud_temporal_reprojection = false
	env_node.cloud_tracing_resolution = YutrelEnvironment.CLOUD_TRACE_FULL
	env_node.cloud_reflection_enabled = false
	env_node.cloud_shadow_enabled = false
	view.add_child(env_node)

	await test_sky()
	await test_skybox()
	await test_shadow_and_reflection()
	await test_motion_and_fog()
	await test_hot_reload()
	print("VOLUMETRIC_CLOUD PASS" if failures == 0 else "VOLUMETRIC_CLOUD FAIL")
	quit(failures)
