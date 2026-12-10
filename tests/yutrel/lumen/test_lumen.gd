extends SceneTree

const Samples = preload("res://samples.gd")
const ROOM = preload("res://editor_scene.tscn")

var view: SubViewport
var room: Node3D
var camera: Camera3D
var sky: YutrelEnvironment
var failures := 0


func _initialize() -> void:
	run.call_deferred()


func check(condition: bool, message: String) -> void:
	if not condition:
		failures += 1
		push_error(message)


func snapshot(frames: int) -> Image:
	for i in frames:
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func finite_hdr(image: Image) -> bool:
	if image.get_size() != view.size or image.get_format() not in [
			Image.FORMAT_RGBH, Image.FORMAT_RGBAH, Image.FORMAT_RGBF, Image.FORMAT_RGBAF]:
		return false
	var linear: Image = image.duplicate()
	linear.convert(Image.FORMAT_RGBAF)
	for channel in linear.get_data().to_float32_array():
		if not is_finite(channel):
			return false
	return true


func panel(image: Image, name: String) -> Color:
	var mesh: MeshInstance3D = room.get_node("Panels/" + name)
	return Samples.probe(image, camera, mesh.global_position)


func image_hash() -> void:
	# Keep the original Surface Cache image as the disk/embedded regression fixture.
	var hit_lighting := sky.lumen_reflection_hit_lighting
	sky.lumen_reflection_hit_lighting = false
	# Fill the orthographic frustum with one plane and place only the off-screen
	# emitter in a separate surface-cache distance bin (>10m) so physical atlas
	# placement (and its per-texel R11G11B10F quantization dither) is independent
	# of process heap instance order.
	var room_camera := camera.transform
	var hidden := ["Cavity", "Floor", "Box", "Panels"]
	for node_name in hidden:
		room.get_node(node_name).hide()
	var emitter: MeshInstance3D = room.get_node("Emitter")
	var emitter_transform := emitter.transform
	emitter.position = Vector3(0, 3, 27)
	emitter.scale = Vector3(2, 2, 1)
	camera.rotation = Vector3.ZERO
	sky.sky_intensity = 0.15
	var albedo := Image.create_empty(2, 1, false, Image.FORMAT_RGBA8)
	albedo.set_pixel(0, 0, Color(0.6, 0.6, 0.6))
	albedo.set_pixel(1, 0, Color.WHITE)
	var mirror := StandardMaterial3D.new()
	mirror.metallic = 1
	# High enough roughness to avoid async hi-res surface-cache feedback latency
	# while staying below the radiance-cache cutoff (0.20) and exercising resolve/denoise.
	mirror.roughness = 0.14
	mirror.albedo_texture = ImageTexture.create_from_image(albedo)
	mirror.texture_repeat = false
	var quad := QuadMesh.new()
	quad.size = Vector2(12, 7)
	quad.material = mirror
	var screen := MeshInstance3D.new()
	screen.mesh = quad
	screen.position.z = -2
	camera.add_child(screen)
	# Warm up asynchronous Mesh Cards on a cold cache, then reset Lumen temporal state so
	# cold (disk) and warm (embedded) runs enter the deterministic 8-frame hash window in phase.
	await snapshot(4)
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	await snapshot(1)
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var image := await snapshot(8)
	check(finite_hdr(image), "Hash frame has finite linear HDR pixels")
	var left := Samples.mean(image, Vector2i(48, 72))
	var right := Samples.mean(image, Vector2i(208, 72))
	check(Samples.red_reflection(left) and Samples.red_reflection(right) and absf(right.r - left.r) > 0.2,
			"Hash includes two distinct responses to the off-screen emitter: %s, %s" % [left, right])
	var digest := HashingContext.new()
	digest.start(HashingContext.HASH_SHA256)
	digest.update(image.get_data())
	print("LUMEN IMAGE ", digest.finish().hex_encode())
	screen.free()
	emitter.transform = emitter_transform
	for node_name in hidden:
		room.get_node(node_name).show()
	camera.transform = room_camera
	sky.sky_intensity = 0
	sky.lumen_reflection_hit_lighting = hit_lighting


func hot_reload() -> void:
	var before := await snapshot(12)
	check(Samples.red_reflection(panel(before, "Mirror")), "Room is lit before shader reload")
	if OS.has_environment("YUTREL_LUMEN_RELOAD_MARKER"):
		print("LUMEN READY FOR RELOAD")
		while not FileAccess.file_exists(OS.get_environment("YUTREL_LUMEN_RELOAD_MARKER")):
			await create_timer(0.1).timeout
	var after := await snapshot(8)
	check(finite_hdr(after) and Samples.red_reflection(panel(after, "Mirror"))
			and Samples.red_bleed(Samples.probe(after, camera, Samples.RECEIVER)), "Lighting survives shader reload")


func radiosity() -> void:
	# The sun is parallel to the receiver. Remove emission, sky and screen
	# history as light sources so only the illuminated red wall can contribute.
	room.get_node("Emitter").hide()
	sky.lumen_screen_traces_enabled = false
	sky.lumen_radiance_cache_enabled = false
	sky.lumen_radiosity_enabled = false
	var first := await snapshot(24)
	var single := Samples.probe(first, camera, Samples.RECEIVER)
	sky.lumen_radiosity_enabled = true
	var bounced := await snapshot(32)
	var multi := Samples.probe(bounced, camera, Samples.RECEIVER)
	print("LUMEN CAVITY single=%s multi=%s" % [single, multi])
	check(finite_hdr(first) and finite_hdr(bounced), "Cavity has finite HDR radiance")
	check(Samples.red_bleed(single), "Sunlit red wall illuminates the shadowed white receiver")
	check(Samples.red_bleed(multi) and multi.r > single.r * 1.04 + 0.002, "Radiosity increases cavity radiance")


func short_range_ao() -> void:
	# Isolate diffuse sky lighting on the box and floor from colored bounces.
	room.get_node("Cavity").hide()
	room.get_node("Panels").hide()
	sky.sky_intensity = 1
	sky.lumen_short_range_ao_enabled = false
	var baseline := await snapshot(40)
	sky.lumen_short_range_ao_enabled = true
	var shaded := await snapshot(16)
	var before := Samples.crevice(baseline, camera)
	var after := Samples.crevice(shaded, camera)
	var open_before := Samples.probe(baseline, camera, Samples.OPEN_FLOOR).get_luminance()
	var open_after := Samples.probe(shaded, camera, Samples.OPEN_FLOOR).get_luminance()
	print("LUMEN AO contact=%.4f->%.4f open=%.4f->%.4f" % [before, after, open_before, open_after])
	check(before > 0.05 and after < before * 0.96, "Short-range AO darkens the floor touching the box")
	check(open_before > 0.2 and absf(open_after - open_before) < 0.08 * open_before, "Open floor retains its illumination")
	room.get_node("Cavity").show()
	room.get_node("Panels").show()
	room.get_node("Emitter").show()
	sky.sky_intensity = 0
	sky.lumen_radiance_cache_enabled = true
	sky.lumen_screen_traces_enabled = true


func reflection_quad(parent: Node3D, size: Vector2, pos: Vector3, yaw: float, material: StandardMaterial3D) -> MeshInstance3D:
	var quad := QuadMesh.new()
	quad.size = size
	quad.material = material
	var instance := MeshInstance3D.new()
	instance.mesh = quad
	instance.position = pos
	instance.rotation.y = yaw
	parent.add_child(instance)
	return instance


func hit_lighting_reflections() -> void:
	var room_camera := camera.transform
	camera.transform = Transform3D(Basis.IDENTITY, Vector3(32, 0, 0))
	var fixture := Node3D.new()
	camera.add_child(fixture)
	var radiosity_enabled := sky.lumen_radiosity_enabled
	sky.lumen_radiosity_enabled = false
	var metal := StandardMaterial3D.new()
	metal.metallic = 1
	metal.roughness = 0
	var primary := reflection_quad(fixture, Vector2(3, 1.5), Vector3(0, 0, -2), 0, metal)
	var white := StandardMaterial3D.new()
	white.metallic_specular = 0
	var receiver := reflection_quad(fixture, Vector2(3, 1.5), Vector3(0, 0, 2), PI, white)
	check(camera.is_position_behind(receiver.global_position), "Hit lighting receiver is behind the camera")
	var sun := DirectionalLight3D.new()
	sun.rotation.y = atan2(0.6, -0.8)
	sun.light_energy = 1.0 / 0.8
	sun.shadow_enabled = true
	fixture.add_child(sun)
	# One metre in front of the receiver, this strip casts a shadow 0.75 m to its left.
	var blocker := reflection_quad(fixture, Vector2(0.36, 1.0), Vector3(0.25, 0, 1), 0, white)
	blocker.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_DOUBLE_SIDED
	# The right-hand part of the primary sees a 45-degree mirror, then a blue emitter along +X.
	reflection_quad(fixture, Vector2(0.9, 1.3), Vector3(0.95, 0, 1), 0.75 * PI, metal)
	var blue := StandardMaterial3D.new()
	blue.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	blue.albedo_color = Color.BLACK
	blue.emission_enabled = true
	blue.emission = Color.BLUE
	blue.emission_energy_multiplier = 2
	reflection_quad(fixture, Vector2(1.3, 1.3), Vector3(3, 0, 1), -0.5 * PI, blue)

	sky.lumen_reflection_max_bounces = 1
	var single := await snapshot(12)
	var lit := Samples.probe(single, camera, primary.to_global(Vector3(-0.85, 0, 0))).get_luminance()
	var shadow := Samples.probe(single, camera, primary.to_global(Vector3(-0.5, 0, 0))).get_luminance()
	var mirror_point := primary.to_global(Vector3(0.95, 0, 0))
	# White Lambertian, NoL = 0.8, non-physical light_energy = 1 / 0.8 => incident radiance = PI / 0.8.
	check(finite_hdr(single) and absf(lit - 1.0) < 0.18 and shadow < 0.12,
			"Reflected direct light has unit radiance beside a crisp shadow: lit=%s shadow=%s" % [lit, shadow])
	sun.shadow_enabled = false
	var unshadowed := await snapshot(8)
	var restored := Samples.probe(unshadowed, camera, primary.to_global(Vector3(-0.5, 0, 0))).get_luminance()
	var first := Samples.probe(unshadowed, camera, mirror_point)
	check(absf(restored - lit) < 0.15, "Disabling inline shadows restores reflected direct light: %s" % restored)

	sky.lumen_reflection_max_bounces = 2
	var double_bounce := await snapshot(8)
	var second := Samples.probe(double_bounce, camera, mirror_point)
	check(finite_hdr(double_bounce) and first.b < 0.12 and absf(second.b - 2.0) < 0.35 and maxf(second.r, second.g) < 0.12,
			"Only the second mirror bounce reaches the blue HDR emitter: one=%s two=%s" % [first, second])
	fixture.free()
	camera.transform = room_camera
	sky.lumen_radiosity_enabled = radiosity_enabled


func reflections() -> void:
	var hit_lighting := sky.lumen_reflection_hit_lighting
	var max_bounces := sky.lumen_reflection_max_bounces
	sky.lumen_reflection_hit_lighting = false
	check(camera.is_position_behind(room.get_node("Emitter").global_position), "Reflection source is behind the camera")
	var lit := await snapshot(24)
	var mirror := panel(lit, "Mirror")
	var glossy := panel(lit, "Glossy")
	var transition := panel(lit, "Transition")
	var rough := panel(lit, "Rough")
	print("LUMEN PANELS mirror=%s glossy=%s transition=%s rough=%s" % [mirror, glossy, transition, rough])
	check(Samples.red_reflection(mirror) and Samples.red_reflection(glossy), "Mirror and glossy panels reflect the red emitter")
	check(rough.r > 0.06 and transition.r > 0.8 * minf(glossy.r, rough.r), "Rough specular remains lit across the reflection fade")
	# Sample the interior and both sides of the fade panel, including each material boundary.
	for x in range(33):
		var local_x := lerpf(-0.6, 1.48, x / 32.0)
		var point: Vector3 = room.get_node("Panels").to_global(Vector3(local_x, 0, 0))
		var color := lit.get_pixelv(Samples.pixel(lit, camera, point))
		check(color.r > 0.5 * minf(glossy.r, rough.r), "Dark seam at roughness ramp x=%.3f" % local_x)
	sky.lumen_screen_traces_enabled = false
	var hwrt := await snapshot(12)
	check(Samples.red_reflection(panel(hwrt, "Mirror")), "HWRT preserves the off-screen mirror reflection without screen traces")
	sky.lumen_radiance_cache_enabled = false
	sky.lumen_reflection_hit_lighting = true
	var no_cache := await snapshot(4)
	check(Samples.red_reflection(panel(no_cache, "Mirror")), "Mirror HWRT remains valid without the radiance cache")
	sky.lumen_reflections_enabled = false
	var gather := await snapshot(8)
	check(finite_hdr(gather) and panel(gather, "Rough").r > 0.06, "Screen probes supply rough specular with reflections disabled")
	sky.lumen_radiance_cache_enabled = true
	sky.lumen_reflections_enabled = true
	sky.lumen_screen_traces_enabled = true
	check(Samples.red_reflection(panel(await snapshot(12), "Mirror")), "Traced reflections recover")
	sky.lumen_screen_traces_enabled = false
	sky.lumen_radiance_cache_enabled = false
	await hit_lighting_reflections()
	sky.lumen_radiance_cache_enabled = true
	sky.lumen_screen_traces_enabled = true
	sky.lumen_reflection_hit_lighting = hit_lighting
	sky.lumen_reflection_max_bounces = max_bounces


func translucency_gi() -> void:
	var old_mode := sky.sky_mode
	var old_color := sky.sky_color
	var old_intensity := sky.sky_intensity
	var old_volume := sky.lumen_translucency_volume_enabled
	var old_cache := sky.lumen_radiance_cache_enabled
	var emitter: MeshInstance3D = room.get_node("Emitter")
	var sun: DirectionalLight3D = room.get_node("Cavity/Sun")
	var emitter_visible := emitter.visible
	var sun_visible := sun.visible
	var fixture := Node3D.new()
	room.add_child(fixture)

	# Enclose the open sides of the existing cavity, including its off-camera emitter.
	var black := StandardMaterial3D.new()
	black.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	black.albedo_color = Color.BLACK
	var shell_mesh := BoxMesh.new()
	shell_mesh.size = Vector3(96, 96, 96)
	shell_mesh.material = black
	var shell := MeshInstance3D.new()
	shell.mesh = shell_mesh
	fixture.add_child(shell)
	var matte := StandardMaterial3D.new()
	matte.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	matte.albedo_color = Color(1, 1, 1, 0.75)
	matte.roughness = 0.85
	matte.metallic_specular = 0
	var stain := reflection_quad(fixture, Vector2(1, 1), Samples.RECEIVER + Vector3(0, 0, 0.35), 0, matte)
	stain.basis = camera.basis
	var point := stain.global_position
	# A black backing isolates the foreground contribution after alpha blending.
	var backing := reflection_quad(fixture, Vector2(1.1, 1.1), stain.position - stain.basis.z * 0.03, 0, black)
	backing.basis = stain.basis

	sun.hide()
	emitter.hide()
	sky.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	sky.sky_color = Color(0.2, 0.4, 1.0)
	sky.sky_intensity = 4.0
	sky.lumen_radiance_cache_enabled = true
	sky.lumen_translucency_volume_enabled = true
	var shadowed := await snapshot(48)
	var dark := Samples.probe(shadowed, camera, point)
	check(finite_hdr(shadowed) and dark.b < 0.12, "Enclosed translucent stain blocks blue sky: %s" % dark)

	sky.lumen_translucency_volume_enabled = false
	var fallback := await snapshot(8)
	var bright := Samples.probe(fallback, camera, point)
	check(finite_hdr(fallback) and bright.b > 0.35, "Disabling the volume restores blue sky IBL: %s" % bright)

	sky.sky_intensity = 0.0
	sky.lumen_translucency_volume_enabled = true
	emitter.show()
	var bounced := await snapshot(48)
	var bleed := Samples.probe(bounced, camera, point)
	check(finite_hdr(bounced) and bleed.r > 0.04 and bleed.r > 2.0 * maxf(bleed.g, bleed.b),
			"Translucent diffuse receives the red emitter with zero sky intensity: %s" % bleed)

	var glossy := StandardMaterial3D.new()
	glossy.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	glossy.albedo_color = Color(0.02, 0.02, 0.02, 0.5)
	glossy.roughness = 0.05
	glossy.metallic = 0
	glossy.metallic_specular = 0.5
	stain.material_override = glossy
	var reflected := await snapshot(24)
	var spec := Samples.probe(reflected, camera, point)
	sky.lumen_radiance_cache_enabled = false
	var no_cache := await snapshot(32)
	var local := Samples.probe(no_cache, camera, point)
	check(finite_hdr(reflected) and spec.r > 0.002 and spec.r > 2.0 * maxf(spec.g, spec.b),
			"Glossy translucent surface reflects the red emitter with the radiance cache: %s" % spec)
	check(finite_hdr(no_cache), "Glossy translucent surface remains finite without the radiance cache")
	check(spec.r > local.r + 0.002, "Directional cache reflection exceeds the diffuse-only fallback: %s vs %s" % [spec, local])
	print("LUMEN TRANSLUCENCY shadow=%s sky=%s bleed=%s glossy=%s no_cache=%s" % [dark, bright, bleed, spec, local])

	fixture.free()
	emitter.visible = emitter_visible
	sun.visible = sun_visible
	sky.sky_mode = old_mode
	sky.sky_color = old_color
	sky.sky_intensity = old_intensity
	sky.lumen_translucency_volume_enabled = old_volume
	sky.lumen_radiance_cache_enabled = old_cache


func switch_modes() -> void:
	room.get_node("Emitter").hide()
	for mode in [YutrelEnvironment.GI_MODE_DDGI, YutrelEnvironment.GI_MODE_OFF, YutrelEnvironment.GI_MODE_LUMEN]:
		sky.gi_mode = mode
		var image := await snapshot(24 if mode == YutrelEnvironment.GI_MODE_LUMEN else 3)
		var color := Samples.probe(image, camera, Samples.RECEIVER)
		print("LUMEN GI mode=%d receiver=%s" % [mode, color])
		check(finite_hdr(image), "Finite viewport after switch to GI mode %d" % mode)
		if mode == YutrelEnvironment.GI_MODE_LUMEN:
			check(Samples.red_bleed(color), "Lumen restores cavity lighting on re-entry")
		else:
			check(color.r < 0.03, "The previous Lumen bounce is gone in GI mode %d" % mode)


func run() -> void:
	root.disable_3d = true
	view = SubViewport.new()
	view.size = Vector2i(256, 144)
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)
	room = ROOM.instantiate()
	view.add_child(room)
	camera = room.get_node("Camera")
	camera.make_current()
	sky = room.get_node("Sky")
	sky.tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	await image_hash()
	await hot_reload()
	await radiosity()
	await short_range_ao()
	await reflections()
	await translucency_gi()
	await switch_modes()
	print("LUMEN RUNTIME PASS" if failures == 0 else "LUMEN RUNTIME FAIL")
	quit(failures)
