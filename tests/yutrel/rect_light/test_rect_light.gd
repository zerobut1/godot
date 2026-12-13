extends SceneTree

signal profile_ready(stages: PackedStringArray)

var view: SubViewport
var camera: Camera3D
var rig: Node3D
var sky: YutrelEnvironment
var wall: MeshInstance3D
var light: AreaLight3D
var failures := 0
var digest := HashingContext.new()


func _initialize() -> void:
	run.call_deferred()


func check(condition: bool, message: String) -> void:
	if not condition:
		failures += 1
		push_error(message)


func snapshot(frames := 3) -> Image:
	for i in frames:
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func pixel(image: Image, x := 0.0, y := 0.0) -> Color:
	return image.get_pixelv(Vector2i(camera.unproject_position(rig.to_global(Vector3(x, y, 0)))))


func read_profile() -> void:
	var rd := RenderingServer.get_rendering_device()
	var stages := PackedStringArray()
	for i in rd.get_captured_timestamps_count():
		stages.append(rd.get_captured_timestamp_name(i))
	profile_ready.emit.call_deferred(stages)


func profile() -> PackedStringArray:
	for i in 6:
		await RenderingServer.frame_post_draw
	RenderingServer.call_on_render_thread(read_profile)
	return await profile_ready


func direct() -> void:
	var lit := await snapshot()
	var center := pixel(lit).r
	# Exact projected solid angle of the centered square. Energy / area = 1,
	# and the nonphysical energy multiplier cancels the Lambert 1/PI.
	var a := 1.0 / sqrt(5.0)
	var expected := 4.0 * a * atan(a) * pow(1.0 - pow(2.0 / 6.0, 4), 2)
	check(absf(center / expected - 1.0) < 0.01, "Diffuse integral matches the centered square within 1%")
	digest.update(lit.get_data())
	light.scale = Vector3(2.0, 0.3, 1.7)
	check(absf(pixel(await snapshot()).r - center) < 0.003, "Node scale has no effect on the emitter")
	light.scale = Vector3.ONE
	light.area_normalize_energy = false
	check(absf(pixel(await snapshot()).r / center - 4.0) < 0.01, "Normalization divides radiance by area")
	light.area_normalize_energy = true
	light.area_attenuation = 0.0
	check(absf(pixel(await snapshot()).r / center - 4.0) < 0.01, "Changing distance exponent accounts for geometric falloff")
	light.area_attenuation = 2.0
	light.rotation.y = PI
	check(pixel(await snapshot()).r < 0.001, "No emission behind the plane")
	light.rotation.y = 0.0
	light.area_range = 2.5
	var edge := await snapshot()
	check(pixel(edge, 1.8).r > 0.01 and pixel(edge, 2.3).r < pixel(edge, 1.8).r and pixel(edge, 2.6).r < 0.001,
			"Smooth closest-point cutoff reaches beyond the center sphere and vanishes at range")
	light.area_range = 6.0

	# Insert a punctual light after a rectangle to exercise the clustered prefix.
	var omni := OmniLight3D.new()
	omni.position = light.position
	omni.light_color = Color.GREEN
	omni.omni_range = 4.0
	omni.light_energy = 4.0
	omni.omni_attenuation = 2.0
	rig.add_child(omni)
	var mixed := pixel(await snapshot())
	check(mixed.g > center + 0.8 and absf(mixed.r - center) < 0.005, "Omni and area light share one cluster")
	var negative := light.duplicate() as AreaLight3D
	negative.light_negative = true
	negative.light_energy *= 0.5
	rig.add_child(negative)
	check(absf(pixel(await snapshot()).r / center - 0.5) < 0.01, "Negative area light subtracts energy")
	negative.free()
	omni.free()


func textures() -> void:
	var mirror := StandardMaterial3D.new()
	mirror.metallic = 1.0
	mirror.roughness = 0.05
	wall.material_override = mirror
	var image := Image.create_empty(64, 64, false, Image.FORMAT_RGBA8)
	image.fill(Color.WHITE)
	image.fill_rect(Rect2i(0, 0, 32, 32), Color.RED)
	image.fill_rect(Rect2i(32, 0, 32, 32), Color.GREEN)
	image.fill_rect(Rect2i(0, 32, 32, 32), Color.BLUE)
	# A second tile has a distinct color and different dimensions.
	var neighbor := light.duplicate() as AreaLight3D
	neighbor.position.x = 20.0
	rig.add_child(neighbor)
	var green := Image.create_empty(128, 64, false, Image.FORMAT_RGBA8)
	green.fill(Color.GREEN)
	var other_tex := ImageTexture.create_from_image(green)
	neighbor.area_texture = other_tex
	for compressed in [false, true]:
		if compressed:
			var result := image.compress_from_channels(Image.COMPRESS_S3TC, Image.USED_CHANNELS_RGBA)
			check(result == OK and image.get_format() == Image.FORMAT_DXT5, "Construct a BC3 source texture")
		var tex := ImageTexture.create_from_image(image)
		light.area_texture = tex
		var sharp := await snapshot()
		var red := pixel(sharp, 0.5, 0.5)
		var blue := pixel(sharp, 0.5, -0.5)
		var lime := pixel(sharp, -0.5, 0.5)
		check(red.r > 0.1 and maxf(red.g, red.b) < 0.02 and blue.b > 0.1 and blue.r < 0.02
				and lime.g > 0.1 and lime.r < 0.02, "Atlas reflects native +X,+Y orientation, BC3=%s" % compressed)
		var border := pixel(sharp, 0.91, 0.5)
		check(border.r > 0.1 and border.g < 0.01, "No adjacent green tile at the reflection edge")
		digest.update(sharp.get_data())
		mirror.roughness = 0.95
		var rough := pixel(await snapshot(), 0.18, 0.18)
		var crisp := pixel(sharp, 0.18, 0.18)
		check(rough.r > 0.01 and rough.b / rough.r > crisp.b / maxf(crisp.r, 1e-5) + 0.1,
				"Rough specular samples blurred mips of the same tile")
		mirror.roughness = 0.05
		light.area_texture = null
		check(pixel(await snapshot(), 0.5, 0.5).b > 0.1, "Removing the atlas tile restores untextured emission")
	neighbor.area_texture = null
	neighbor.free()
	wall.material_override = null


func models() -> void:
	var material := YutrelMaterial.new()
	material.shader = load("res://models.slang")
	check(material.shader != null and material.shader.get_last_error().is_empty(), "Compile complex area receiver material")
	wall.material_override = material
	var names := ["SubsurfaceProfile", "ClearCoat", "Eye", "Cloth", "Hair", "TwoSidedFoliage"]
	for mode in names.size():
		material.set_shader_parameter("mode", mode)
		light.shadow_enabled = false
		var raster := pixel(await snapshot())
		light.shadow_enabled = true
		var rt := pixel(await snapshot())
		check(is_finite(raster.r) and raster.r > 0.001 and absf(rt.r - raster.r) < 0.01,
				"%s receives finite area lighting with and without RT" % names[mode])
		if mode == 3:
			check(raster.r > raster.g + 0.001, "Black cloth receives only the red sheen lobe")
	light.shadow_enabled = false
	wall.material_override = null


func run() -> void:
	root.disable_3d = true
	view = SubViewport.new()
	view.size = Vector2i(193, 137)
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)
	var scene := preload("res://editor_scene.tscn").instantiate()
	view.add_child(scene)
	rig = scene.get_node("Rig")
	rig.position.z = -4
	wall = rig.get_node("Receiver")
	light = rig.get_node("Area")
	sky = scene.get_node("Environment")
	camera = Camera3D.new()
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 6
	camera.far = 50
	view.add_child(camera)
	camera.make_current()
	digest.start(HashingContext.HASH_SHA256)
	await snapshot()
	if OS.has_environment("YUTREL_RECT_LIGHT_RELOAD_MARKER"):
		light.shadow_enabled = true
		await snapshot()
		print("RECT_LIGHT READY FOR RELOAD")
		while not FileAccess.file_exists(OS.get_environment("YUTREL_RECT_LIGHT_RELOAD_MARKER")):
			light.shadow_enabled = not light.shadow_enabled
			await create_timer(0.1).timeout
		light.shadow_enabled = false
	await direct()
	await textures()
	await models()
	await preload("res://shadows.gd").new().run(self)
	await preload("res://forward_fog.gd").new().run(self)
	await preload("res://path_tracing.gd").new().run(self)
	await preload("res://indirect.gd").new().run(self)
	light.free()
	check(pixel(await snapshot()).r < 0.001, "Last emitter was removed")
	check(not (await profile()).has("Yutrel Local Light Cluster"), "Empty light list skips clustering")
	view.free()
	print("RECT_LIGHT IMAGE ", digest.finish().hex_encode())
	print("RECT_LIGHT RUNTIME PASS" if failures == 0 else "RECT_LIGHT RUNTIME FAIL")
	quit(failures)
