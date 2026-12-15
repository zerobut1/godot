extends SceneTree

const SIZE := Vector2i(480, 270)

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
		push_error("SKY_ATMO CHECK FAILED: " + description)


func is_finite_color(c: Color) -> bool:
	return is_finite(c.r) and is_finite(c.g) and is_finite(c.b) and c.r >= 0.0 and c.g >= 0.0 and c.b >= 0.0


func check_image_finite(img: Image, label: String) -> void:
	for y in range(0, img.get_height(), 9):
		for x in range(0, img.get_width(), 9):
			var c := img.get_pixel(x, y)
			if not is_finite_color(c):
				check(false, "%s has non-finite or negative pixel at (%d,%d): %s" % [label, x, y, str(c)])
				return
	check(true, "%s pixels finite" % label)


func snapshot(frames: int = 3) -> Image:
	for _i in frames:
		await process_frame
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func print_image_hash(label: String, image: Image) -> void:
	var h := HashingContext.new()
	h.start(HashingContext.HASH_SHA256)
	h.update(image.get_data())
	print("IMAGE %s %s" % [label, h.finish().hex_encode()])


func set_sun_angles(elevation_deg: float, azimuth_deg: float) -> void:
	# DirectionalLight3D emits along -Z; +Z points TOWARD the sun.
	var elev := deg_to_rad(elevation_deg)
	var azim := deg_to_rad(azimuth_deg)
	var to_sun := Vector3(cos(elev) * sin(azim), sin(elev), cos(elev) * cos(azim)).normalized()
	sun.look_at_from_position(Vector3.ZERO, -to_sun, Vector3.UP)


func get_sun_dir() -> Vector3:
	return sun.global_transform.basis.z.normalized()


func test_time_of_day_and_disc() -> void:
	env_node.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	env_node.sky_intensity = 1.0
	env_node.atmosphere_sun_disc_enabled = true
	env_node.atmosphere_aerial_perspective_view_distance_scale = 1.0
	sun.sky_mode = DirectionalLight3D.SKY_MODE_LIGHT_AND_SKY
	sun.light_energy = 2.0
	sun.light_color = Color.WHITE

	# 1. Noon (+60 deg elevation): blue zenith, brighter horizon, lit ground below horizon.
	set_sun_angles(60.0, 180.0) # Sun toward -Z, high up
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.fov = 70.0
	camera.position = Vector3(0.0, 10.0, 0.0)
	camera.look_at(camera.position + Vector3(0.0, 0.0, -10.0), Vector3.UP)
	var noon := await snapshot()
	check_image_finite(noon, "noon")
	print_image_hash("noon", noon)

	# Look straight up for zenith and straight down for ground albedo bounce.
	camera.look_at(camera.position + Vector3(0.0, 10.0, -0.5), Vector3.UP)
	var noon_up := await snapshot()
	var zenith := noon_up.get_pixel(SIZE.x / 2, SIZE.y / 2)
	var horizon := noon.get_pixel(SIZE.x / 2, SIZE.y / 2 - 4)
	print("NOON zenith=%s horizon=%s" % [str(zenith), str(horizon)])
	check(zenith.b > zenith.r * 1.4 and zenith.b > zenith.g, "Noon zenith is Rayleigh blue")
	check(horizon.r + horizon.g + horizon.b > zenith.r + zenith.g + zenith.b, "Noon horizon is brighter than zenith")

	# Ground albedo contributes to multi-scattering in the sky AND lower-hemisphere IBL bounce.
	var lower_quad_mat := StandardMaterial3D.new()
	lower_quad_mat.albedo_color = Color.WHITE
	lower_quad_mat.roughness = 0.05
	lower_quad_mat.metallic = 1.0
	var lower_quad := MeshInstance3D.new()
	lower_quad.mesh = QuadMesh.new()
	lower_quad.mesh.size = Vector2(4.0, 4.0)
	lower_quad.material_override = lower_quad_mat
	lower_quad.position = Vector3(0.0, 10.0, -2.5)
	lower_quad.rotation_degrees = Vector3(45.0, 0.0, 0.0) # reflects straight down (-Y) toward camera
	view.add_child(lower_quad)
	sun.sky_mode = DirectionalLight3D.SKY_MODE_SKY_ONLY
	camera.look_at(lower_quad.position, Vector3.UP)
	var ground_lit := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	env_node.atmosphere_ground_albedo = Color.BLACK
	var ground_dark := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	env_node.atmosphere_ground_albedo = Color(0.66518, 0.66518, 0.66518)
	sun.sky_mode = DirectionalLight3D.SKY_MODE_LIGHT_AND_SKY
	lower_quad.free()
	print("GROUND_IBL lit=%s dark=%s" % [str(ground_lit), str(ground_dark)])
	check(ground_lit.r > 0.05 and ground_lit.r > ground_dark.r * 2.0, "IBL lower hemisphere reflects planet ground albedo")

	# 2. Sun disc visibility & toggle.
	var sun_dir := get_sun_dir()
	camera.look_at(camera.position + sun_dir * 10.0, Vector3.UP)
	var with_disc := await snapshot()
	check_image_finite(with_disc, "sun_disc")
	var disc_center := with_disc.get_pixel(SIZE.x / 2, SIZE.y / 2)
	var disc_off := with_disc.get_pixel(SIZE.x / 2 + 40, SIZE.y / 2)
	env_node.atmosphere_sun_disc_enabled = false
	var no_disc := await snapshot()
	var no_disc_center := no_disc.get_pixel(SIZE.x / 2, SIZE.y / 2)
	env_node.atmosphere_sun_disc_enabled = true
	print("SUN_DISC center=%s off=%s disabled=%s" % [str(disc_center), str(disc_off), str(no_disc_center)])
	check(disc_center.r > disc_off.r * 3.0 and disc_center.r > 5.0, "Sun disc produces crisp HDR peak")
	check(no_disc_center.r < disc_center.r * 0.35, "Disabling sun disc removes solar peak")

	# 3. Sunset (+2 deg elevation): warm orange/red horizon & seamless azimuth wrap at -X (azimuth = +/-PI).
	set_sun_angles(2.0, 180.0)
	camera.look_at(camera.position + Vector3(0.0, 0.04, -1.0), Vector3.UP)
	var sunset := await snapshot()
	check_image_finite(sunset, "sunset")
	print_image_hash("sunset", sunset)
	var sunset_horizon := sunset.get_pixel(SIZE.x / 2 + 24, SIZE.y / 2 - 2)
	print("SUNSET horizon=%s" % str(sunset_horizon))
	check(sunset_horizon.r > sunset_horizon.b * 1.25, "Sunset horizon shifts warm (R > B)")

	# Azimuth wrap seam check looking directly along -X (where atan2(z, x) wraps +/-PI).
	camera.look_at(camera.position + Vector3(-1.0, 0.15, 0.0), Vector3.UP)
	var seam_img := await snapshot()
	var seam_l := seam_img.get_pixel(SIZE.x / 2 - 1, SIZE.y / 2)
	var seam_r := seam_img.get_pixel(SIZE.x / 2 + 1, SIZE.y / 2)
	var seam_diff := maxf(absf(seam_l.r - seam_r.r), maxf(absf(seam_l.g - seam_r.g), absf(seam_l.b - seam_r.b)))
	print("SEAM -X left=%s right=%s diff=%.6f" % [str(seam_l), str(seam_r), seam_diff])
	check(seam_diff < 0.02, "Sky-View LUT azimuth wrap has no visible vertical seam")

	# 4. Night (-20 deg elevation): dark sky and occluded sun disc.
	set_sun_angles(-20.0, 180.0)
	camera.look_at(camera.position + Vector3(0.0, 0.5, -1.0), Vector3.UP)
	var night_sky := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	camera.look_at(camera.position + get_sun_dir() * 10.0, Vector3.UP)
	var night_sun := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("NIGHT sky=%s toward_sun=%s" % [str(night_sky), str(night_sun)])
	check(night_sky.r < 0.01 and night_sky.g < 0.01 and night_sky.b < 0.01, "Night sky below horizon is dark")
	check(night_sun.r < 0.01 and night_sun.g < 0.01 and night_sun.b < 0.01, "Sun disc occluded by planet at night")


func test_ibl_and_lumen_coupling() -> void:
	# SKY_ONLY directional light isolates pure SkyAtmosphere IBL & Lumen bounce without direct sun light.
	sun.sky_mode = DirectionalLight3D.SKY_MODE_SKY_ONLY
	sun.light_energy = 2.5
	env_node.rtao_enabled = false
	env_node.rt_reflection_enabled = false

	var matte_mat := StandardMaterial3D.new()
	matte_mat.albedo_color = Color.WHITE
	matte_mat.roughness = 1.0
	matte_mat.metallic = 0.0
	matte_mat.metallic_specular = 0.0

	var sphere := SphereMesh.new()
	sphere.radius = 1.0
	sphere.height = 2.0
	var ball := MeshInstance3D.new()
	ball.mesh = sphere
	ball.material_override = matte_mat
	ball.position = Vector3(0.0, 1.0, -3.5)
	view.add_child(ball)

	camera.position = Vector3(0.0, 1.5, 0.0)
	camera.look_at(ball.position, Vector3.UP)

	# IBL path (GI OFF).
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	set_sun_angles(55.0, 160.0)
	var ibl_noon := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	set_sun_angles(2.0, 160.0)
	var ibl_sunset := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	set_sun_angles(-20.0, 160.0)
	var ibl_night := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	var noon_rb := ibl_noon.r / maxf(ibl_noon.b, 1e-4)
	var sunset_rb := ibl_sunset.r / maxf(ibl_sunset.b, 1e-4)
	print("IBL_SKY_ONLY noon=%s sunset=%s night=%s" % [str(ibl_noon), str(ibl_sunset), str(ibl_night)])
	check(ibl_noon.b > ibl_noon.r and ibl_noon.b > 0.05, "SKY_ONLY atmosphere drives blue IBL diffuse at noon")
	check(sunset_rb > noon_rb * 1.3, "IBL diffuse warms significantly at sunset")
	check(ibl_night.b < ibl_noon.b * 0.05, "IBL diffuse drops near dark at night")

	# Lumen GI path with SKY_MODE_ATMOSPHERE.
	env_node.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	set_sun_angles(55.0, 160.0)
	var lumen_img := await snapshot(8)
	check_image_finite(lumen_img, "lumen_atmosphere")
	var lumen_noon := lumen_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("LUMEN_SKY_ONLY noon=%s" % str(lumen_noon))
	check(lumen_noon.b > 0.04 and lumen_noon.b > lumen_noon.r, "Lumen GI consumes physical atmosphere sky cubemap")

	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.sky_mode = DirectionalLight3D.SKY_MODE_LIGHT_AND_SKY
	ball.free()


func test_aerial_perspective() -> void:
	set_sun_angles(35.0, 175.0)
	sun.light_energy = 3.0
	sun.sky_mode = DirectionalLight3D.SKY_MODE_SKY_ONLY

	var wall_mat := StandardMaterial3D.new()
	wall_mat.albedo_color = Color(0.01, 0.01, 0.01)
	wall_mat.roughness = 1.0
	wall_mat.metallic = 0.0
	wall_mat.metallic_specular = 0.0

	var wall_mesh := BoxMesh.new()
	wall_mesh.size = Vector3(2400.0, 1400.0, 20.0)
	var wall := MeshInstance3D.new()
	wall.mesh = wall_mesh
	wall.material_override = wall_mat
	wall.position = Vector3(0.0, 200.0, -3500.0)
	view.add_child(wall)

	camera.far = 10000.0
	camera.position = Vector3(0.0, 10.0, 0.0)
	camera.look_at(Vector3(0.0, 150.0, -3500.0), Vector3.UP)

	env_node.atmosphere_aerial_perspective_start_depth_km = 0.01
	env_node.atmosphere_aerial_perspective_view_distance_scale = 0.0
	var ap_off := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)

	env_node.atmosphere_aerial_perspective_view_distance_scale = 2.0
	var ap_on_img := await snapshot()
	check_image_finite(ap_on_img, "aerial_perspective")
	print_image_hash("aerial", ap_on_img)
	var ap_on := ap_on_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("AERIAL_PERSPECTIVE off=%s on=%s" % [str(ap_off), str(ap_on)])
	check(ap_on.b > ap_off.b + 0.03 and ap_on.b > ap_on.r, "Aerial perspective adds blue atmospheric scattering to distant geometry")

	env_node.atmosphere_aerial_perspective_view_distance_scale = 1.0
	sun.sky_mode = DirectionalLight3D.SKY_MODE_LIGHT_AND_SKY
	wall.free()


func test_modes_ortho_fallback_and_serialization() -> void:
	# Mode switching CONSTANT_COLOR <-> HDRI <-> ATMOSPHERE.
	env_node.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	env_node.sky_color = Color.WHITE
	var const_px := (await snapshot()).get_pixel(10, 10)
	check(absf(const_px.r - 1.0) < 0.01, "Switch back to CONSTANT_COLOR works cleanly")

	env_node.sky_mode = YutrelEnvironment.SKY_MODE_HDRI
	var hdri_fb := (await snapshot()).get_pixel(10, 10)
	check(is_finite_color(hdri_fb), "Switch to HDRI fallback works cleanly")

	env_node.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	set_sun_angles(50.0, 180.0)
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 4.0
	camera.look_at(camera.position + Vector3(0.0, 1.0, -1.0), Vector3.UP)
	var ortho := await snapshot()
	check_image_finite(ortho, "ortho_atmosphere")
	var c0 := ortho.get_pixel(10, 10)
	var c1 := ortho.get_pixel(SIZE.x - 10, SIZE.y - 10)
	check(absf(c0.b - c1.b) < 0.005 and c0.b > c0.r, "Orthographic atmosphere rays are parallel and blue")
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE

	# Fallback default sun when scene has no DirectionalLight3D.
	sun.visible = false
	camera.look_at(camera.position + Vector3(0.0, 10.0, -0.5), Vector3.UP)
	var fallback_zenith := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("FALLBACK_SUN zenith=%s" % str(fallback_zenith))
	check(is_finite_color(fallback_zenith) and fallback_zenith.b > fallback_zenith.r and fallback_zenith.b > 0.05,
			"Empty scene without DirectionalLight3D renders valid default blue sky")
	sun.visible = true

	# Serialization round-trip of YutrelEnvironment atmosphere properties.
	var container := Node.new()
	var saved := YutrelEnvironment.new()
	saved.name = "AtmoEnv"
	saved.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	saved.atmosphere_planet_radius_km = 3390.0
	saved.atmosphere_height_km = 80.0
	saved.atmosphere_altitude_offset_km = 0.5
	saved.atmosphere_rayleigh_scattering_scale = 0.025
	saved.atmosphere_mie_anisotropy = 0.72
	saved.atmosphere_multi_scattering_factor = 1.35
	saved.atmosphere_sun_disc_enabled = false
	saved.atmosphere_sun_disc_scale = 1.5
	saved.atmosphere_aerial_perspective_view_distance_scale = 2.25
	container.add_child(saved)
	saved.owner = container
	var packed := PackedScene.new()
	check(packed.pack(container) == OK, "Pack atmosphere YutrelEnvironment")
	var path := "user://sky_atmosphere_env.tscn"
	check(ResourceSaver.save(packed, path) == OK, "Save atmosphere environment tscn")
	var reloaded := ResourceLoader.load(path, "PackedScene", ResourceLoader.CACHE_MODE_IGNORE) as PackedScene
	check(reloaded != null, "Reload atmosphere environment tscn")
	if reloaded:
		var inst := reloaded.instantiate()
		var loaded: YutrelEnvironment = inst.get_node("AtmoEnv")
		check(loaded.sky_mode == YutrelEnvironment.SKY_MODE_ATMOSPHERE
				and absf(loaded.atmosphere_planet_radius_km - 3390.0) < 0.01
				and absf(loaded.atmosphere_height_km - 80.0) < 0.01
				and absf(loaded.atmosphere_altitude_offset_km - 0.5) < 0.001
				and absf(loaded.atmosphere_rayleigh_scattering_scale - 0.025) < 0.0001
				and absf(loaded.atmosphere_mie_anisotropy - 0.72) < 0.001
				and absf(loaded.atmosphere_multi_scattering_factor - 1.35) < 0.001
				and loaded.atmosphere_sun_disc_enabled == false
				and absf(loaded.atmosphere_sun_disc_scale - 1.5) < 0.001
				and absf(loaded.atmosphere_aerial_perspective_view_distance_scale - 2.25) < 0.001,
				"Serialized SkyAtmosphere properties round-trip accurately")
		inst.free()
	container.free()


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
	view.add_child(camera)
	camera.make_current()

	sun = DirectionalLight3D.new()
	sun.light_energy = 2.0
	sun.shadow_enabled = false
	view.add_child(sun)

	env_node = YutrelEnvironment.new()
	env_node.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env_node.rtao_enabled = false
	env_node.rt_reflection_enabled = false
	env_node.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env_node.exposure_multiplier = 1.0
	view.add_child(env_node)

	await test_time_of_day_and_disc()
	await test_ibl_and_lumen_coupling()
	await test_aerial_perspective()
	await test_modes_ortho_fallback_and_serialization()

	if OS.has_environment("YUTREL_SKY_ATMOSPHERE_RELOAD_MARKER"):
		env_node.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
		set_sun_angles(45.0, 180.0)
		camera.look_at(camera.position + Vector3(0.0, 0.2, -1.0), Vector3.UP)
		var before := await snapshot()
		print("SKY_ATMOSPHERE READY FOR RELOAD")
		var marker := OS.get_environment("YUTREL_SKY_ATMOSPHERE_RELOAD_MARKER")
		while not FileAccess.file_exists(marker):
			await create_timer(0.1).timeout
		check((await snapshot()).get_data() == before.get_data(), "Hot reload preserves identical SkyAtmosphere render")

	print("SKY_ATMOSPHERE PASS" if failures == 0 else "SKY_ATMOSPHERE FAIL")
	quit(failures)
