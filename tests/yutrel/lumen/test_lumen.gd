extends SceneTree

signal stages_ready(stages: PackedStringArray)

const Samples = preload("res://samples.gd")
const ROOM = preload("res://editor_scene.tscn")

var view: SubViewport
var room: Node3D
var camera: Camera3D
var sky: YutrelEnvironment
var failures := 0
var deep := OS.get_environment("YUTREL_TEST_DEEP") == "1"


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
	# Exercise World Cache lookup on an off-screen emitter for the disk/embedded hash.
	var hit_lighting := sky.lumen_reflection_hit_lighting
	sky.lumen_reflection_hit_lighting = false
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
	# Stay below the radiance-cache cutoff (0.20) while exercising resolve and denoise.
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
	# Reset Lumen history so disk and embedded runs enter the hash window in phase.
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


func world_cache_light_function() -> void:
	# The sun is parallel to the white receiver. With a black sky, no emitter,
	# and one cache bounce, only the sunlit red wall can supply the red light.
	room.get_node("Emitter").hide()
	sky.lumen_screen_traces_enabled = false
	sky.lumen_radiance_cache_enabled = false
	var bounces := sky.lumen_world_cache_max_bounces
	sky.lumen_world_cache_max_bounces = 1
	var lit := await snapshot(24)
	var baseline := Samples.probe(lit, camera, Samples.RECEIVER)
	check(finite_hdr(lit) and Samples.red_bleed(baseline), "Sunlit red wall illuminates the white receiver")

	# Leave screen lighting untouched. Only valid world-space hits on the
	# sun-facing wall should use the material's transmission parameter.
	var shader := YutrelShader.new()
	shader.code = """// @domain(light_function)
import yutrel_light_function;
public struct MaterialParams { public float transmission = 1.0; };
public float evaluate_light_function(LightFunctionInput input, MaterialParams params)
{
	bool wall = input.is_world_pass && input.world_pos.x > 3.0 && input.light_dir.x < -0.99;
	bool footprint = length(cross(input.world_ddx, input.world_ddy)) > 0.0;
	bool view = input.camera_pos.z > 6.0 && input.frame_index > 0 && isfinite(input.time);
	return wall && footprint && view ? params.transmission : 1.0;
}
"""
	check(shader.get_last_error().is_empty(), "World Cache light function compiles: %s" % shader.get_last_error())
	var material := YutrelMaterial.new()
	material.shader = shader
	material.set_shader_parameter("transmission", 0.1)
	var function := YutrelLightFunction.new()
	function.material = material
	room.get_node("Cavity/Sun").add_child(function)
	var dimmed := await snapshot(40)
	var attenuated := Samples.probe(dimmed, camera, Samples.RECEIVER)
	material.set_shader_parameter("transmission", 1.0)
	var restored := await snapshot(24)
	var recovered := Samples.probe(restored, camera, Samples.RECEIVER)
	print("LUMEN WORLD CACHE LIGHT FUNCTION full=%s dim=%s restored=%s" % [baseline, attenuated, recovered])
	check(finite_hdr(dimmed) and attenuated.r > 0.03 * baseline.r and attenuated.r < 0.3 * baseline.r,
			"Directional light function attenuates the World Cache bounce on the white receiver")
	check(finite_hdr(restored) and Samples.red_bleed(recovered) and recovered.r > 0.6 * baseline.r,
			"Changing light function parameters restores indirect sunlight")
	function.free()
	sky.lumen_world_cache_max_bounces = bounces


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
	var floor_mesh: MeshInstance3D = room.get_node("Floor")
	var leaf := YutrelMaterial.new()
	leaf.shader = load("res://layer_probe.slang")
	leaf.set_shader_parameter("mode", 2)
	floor_mesh.material_override = leaf
	var foliage := Samples.crevice(await snapshot(32), camera)
	check(absf(foliage - 0.5 * (before + after)) < 0.06 * before,
			"Foliage halves the contact loss after diffuse multibounce: %f" % foliage)
	floor_mesh.material_override = null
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
	var cache_bounces := sky.lumen_world_cache_max_bounces
	sky.lumen_world_cache_max_bounces = 1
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
	sky.lumen_world_cache_max_bounces = cache_bounces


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
	sky.lumen_reflection_enabled = false
	var gather := await snapshot(8)
	check(finite_hdr(gather) and panel(gather, "Rough").r > 0.06, "Screen probes supply rough specular with reflections disabled")
	sky.lumen_radiance_cache_enabled = true
	sky.lumen_reflection_enabled = true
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

	# Isolate World Cache volume HWRT without directional radiance probes.
	stain.material_override = null
	var world_volume := await snapshot(32)
	var world_bleed := Samples.probe(world_volume, camera, point)
	check(finite_hdr(world_volume) and Samples.red_bleed(world_bleed)
			and world_bleed.r > 0.2 * bleed.r and world_bleed.r < 4.0 * bleed.r,
			"World Cache lights the diffuse volume without radiance probes: %s vs %s" % [world_bleed, bleed])

	fixture.free()
	emitter.visible = emitter_visible
	sun.visible = sun_visible
	sky.sky_mode = old_mode
	sky.sky_color = old_color
	sky.sky_intensity = old_intensity
	sky.lumen_translucency_volume_enabled = old_volume
	sky.lumen_radiance_cache_enabled = old_cache


func layered_indirect() -> void:
	var old_camera := camera.transform
	var old_distance := sky.lumen_max_trace_distance
	var old_rc := sky.lumen_radiance_cache_enabled
	var old_tv := sky.lumen_translucency_volume_enabled
	var old_refl := sky.lumen_reflection_enabled
	var sun: DirectionalLight3D = room.get_node("Cavity/Sun")
	var was_visible := sun.visible
	sun.hide()
	camera.transform = Transform3D(Basis.IDENTITY, Vector3(32, 0, 0))
	var fixture := Node3D.new()
	camera.add_child(fixture)
	sky.lumen_radiance_cache_enabled = false
	sky.lumen_reflection_enabled = false
	sky.lumen_translucency_volume_enabled = true
	sky.lumen_max_trace_distance = 21.0
	var emitter := StandardMaterial3D.new()
	emitter.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	emitter.albedo_color = Color.BLACK
	emitter.emission_enabled = true
	emitter.emission = Color.RED
	emitter.emission_energy_multiplier = 4.0
	var source := reflection_quad(fixture, Vector2(5, 5), Vector3(0, 0, 3), PI, emitter)
	var receiver := reflection_quad(fixture, Vector2(8, 5), Vector3(0, 0, -3), 0, StandardMaterial3D.new())
	var mat := YutrelMaterial.new()
	mat.shader = load("res://layer_probe.slang")
	mat.subsurface_profile = YutrelSubsurfaceProfile.new()
	receiver.material_override = mat

	# Interleaved columns share one probe field. A mixture of two convolutions
	# is linear in coverage even when specular tracing is turned off.
	var opaque := await snapshot(40)
	var sss := Vector3.ZERO
	for x in range(108, 147):
		for y in range(56, 88):
			sss[x % 3] += opaque.get_pixel(x, y).r
	sss /= 13.0 * 32.0
	check(finite_hdr(opaque) and sss.z > sss.x + 0.05 and absf(sss.y - 0.5 * (sss.x + sss.z)) < 0.06 * sss.z,
			"SPG resolves independent primary and secondary roughnesses: %s" % sss)

	# At 21 m trace range, the volume ends at 8.4 m (13 logarithmic slices).
	# At slice 12.75, a white rough metal and a white Lambertian both get 50% of
	# the same irradiance. A black base cannot steer the coat's normal.
	source.scale = Vector3(3, 3, 1)
	receiver.position.z = -(pow(2.0, 12.75 / 4.0) - 1.0)
	mat.set_shader_parameter("mode", 1)
	mat.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND
	# Keep an opaque GBuffer surface beyond the volume to seed fresh paths
	# to the emitter without adding any red light.
	var backing := StandardMaterial3D.new()
	backing.albedo_color = Color.BLACK
	backing.metallic_specular = 0.0
	reflection_quad(fixture, Vector2(10, 6), Vector3(0, 0, -9), 0, backing)
	var transparent := await snapshot(48)
	var tv := Vector4.ZERO
	for x in range(96, 160):
		for y in range(56, 88):
			tv[x % 4] += transparent.get_pixel(x, y).r
	tv /= 16.0 * 32.0
	check(finite_hdr(transparent) and tv.x > 0.01 and absf(tv.y - tv.x) < 0.06 * tv.x,
			"Translucency fallback fades irradiance once: %s" % tv)
	check(tv.z > 0.0001 and absf(tv.w - tv.z) < 0.06 * tv.z, "Coat fallback uses its own normal: %s" % tv)
	if deep:
		# Repeat the boundary measurement after a sky cut clears volume history.
		var old_color := sky.sky_color
		var old_mode := sky.sky_mode
		var old_intensity := sky.sky_intensity
		sky.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
		sky.sky_color = Color.BLUE
		sky.sky_intensity = 1.0
		var with_sky := await snapshot(48)
		var red := Vector2.ZERO
		for x in range(96, 160):
			if (x & 2) == 0:
				for y in range(56, 88):
					red[x % 2] += with_sky.get_pixel(x, y).r
		check(red.x > 0.01 and absf(red.y - red.x) < 0.06 * red.x, "Sky and volume blend once at the boundary: %s" % red)
		sky.sky_color = old_color
		sky.sky_mode = old_mode
		sky.sky_intensity = old_intensity

	fixture.free()
	camera.transform = old_camera
	sun.visible = was_visible
	sky.lumen_max_trace_distance = old_distance
	sky.lumen_radiance_cache_enabled = old_rc
	sky.lumen_translucency_volume_enabled = old_tv
	sky.lumen_reflection_enabled = old_refl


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


func read_stages() -> void:
	var rd := RenderingServer.get_rendering_device()
	var stages := PackedStringArray()
	for i in rd.get_captured_timestamps_count():
		stages.append(rd.get_captured_timestamp_name(i))
	stages_ready.emit.call_deferred(stages)


func check_cache_stages() -> void:
	# Readbacks can leave a transfer-only frame in the timestamp ring.
	for i in 6:
		await RenderingServer.frame_post_draw
	RenderingServer.call_on_render_thread(read_stages)
	var stages: PackedStringArray = await stages_ready
	check(stages.has("Yutrel Lumen World Cache"), "Lumen updates the World Cache")


func world_cache_reflections() -> void:
	var old_camera := camera.transform
	var old_color := sky.sky_color
	var old_hit_lighting := sky.lumen_reflection_hit_lighting
	var sun: DirectionalLight3D = room.get_node("Cavity/Sun")
	sun.hide()
	sky.sky_color = Color.BLUE
	sky.sky_intensity = 1
	sky.lumen_reflection_hit_lighting = false
	sky.lumen_world_cache_max_bounces = 1
	camera.transform = Transform3D(Basis.IDENTITY, Vector3(32, 0, 0))
	var fixture := Node3D.new()
	fixture.position = camera.position
	room.add_child(fixture)
	var metal := StandardMaterial3D.new()
	metal.metallic = 1
	metal.roughness = 0
	var mirror := reflection_quad(fixture, Vector2(3, 1.5), Vector3(0, 0, -2), 0, metal)
	var white := StandardMaterial3D.new()
	white.metallic_specular = 0
	var receiver := reflection_quad(fixture, Vector2(4, 2), Vector3(0, 0, 2), PI, white)
	var rect := AreaLight3D.new()
	rect.rotation.y = PI
	rect.position.z = 0.5
	rect.area_size = Vector2(2, 2)
	rect.area_range = 3
	rect.area_normalize_energy = true
	rect.light_energy = 4
	rect.light_color = Color.RED
	rect.shadow_enabled = true
	fixture.add_child(rect)

	# The mirror sees a white panel behind the camera. The red rectangle
	# faces the panel. Only a continuation ray from that panel sees blue sky.
	var point := mirror.global_position
	var single := await snapshot(16)
	var direct := Samples.probe(single, camera, point)
	check(finite_hdr(single) and Samples.red_reflection(direct) and direct.b < 0.08,
			"One cache bounce reflects only the red rectangle: %s" % direct)
	if deep:
		# Fill several light groups with small lights outside the panel's reach.
		# Only the final rectangle can contribute, even with a one-candidate budget.
		var budget := sky.lumen_world_cache_max_local_light_candidate_samples
		sky.lumen_world_cache_max_local_light_candidate_samples = 1
		for i in 108:
			var omni := OmniLight3D.new()
			omni.position = Vector3(-12 if i % 2 == 0 else 12, 0, 1)
			omni.omni_range = 0.5
			fixture.add_child(omni)
		var dense := Samples.probe(await snapshot(16), camera, point)
		check(Samples.red_reflection(dense) and absf(dense.r - direct.r) < 0.25 * direct.r,
				"World Cache preserves the rectangle among 108 out-of-range lights: %s vs %s" % [dense, direct])
		sky.lumen_world_cache_max_local_light_candidate_samples = budget
	# At one bounce all paths start on the mirror and end on the panel.
	# The mirror itself has no entry. A 16-slot table forces collisions.
	YutrelEnvironment.set_viewport_debug_view(view.get_viewport_rid(), YutrelEnvironment.DEBUG_VIEW_LUMEN_OVERVIEW)
	var missing := Samples.probe(await snapshot(3), camera, point)
	sky.lumen_world_cache_max_entries_log2 = 4
	var collision := Samples.probe(await snapshot(3), camera, point)
	check(missing.r > 0.9 and missing.g > 0.9 and missing.b < 0.1, "Missing cache entry is yellow: %s" % missing)
	check(collision.r > 0.9 and collision.g < 0.1 and collision.b > 0.9, "Full probe chain is magenta: %s" % collision)
	YutrelEnvironment.set_viewport_debug_view(view.get_viewport_rid(), YutrelEnvironment.DEBUG_VIEW_FINAL)
	sky.lumen_world_cache_max_entries_log2 = 16
	sky.lumen_world_cache_max_bounces = 3
	sky.lumen_world_cache_filter_lookup = false
	var multi := await snapshot(24)
	var bounced := Samples.probe(multi, camera, point)
	check(finite_hdr(multi) and bounced.r > direct.r * 0.5 and bounced.b > 0.3 and bounced.b < 1.3,
			"Diffuse continuation adds blue sky to reflected red direct light: %s" % bounced)
	camera.position.x += 0.6
	var shifted := Samples.probe(await snapshot(8), camera, point)
	check(shifted.r > 0.5 * bounced.r and shifted.b > 0.3, "Moving the camera preserves the reflected panel: %s" % shifted)
	rect.light_color = Color.GREEN
	var changed := await snapshot(20)
	var green := Samples.probe(changed, camera, point)
	check(finite_hdr(changed) and green.g > 0.25 and green.r < green.g * 0.25,
			"Changing the local light replaces stale red radiance: %s" % green)
	receiver.position.x += 6
	var moved := await snapshot(12)
	var clear := Samples.probe(moved, camera, point)
	check(finite_hdr(moved) and clear.g < 0.08 and clear.b > 0.7,
			"Moving the reflected panel exposes the blue sky: %s" % clear)
	receiver.position.x -= 6
	sky.lumen_reflection_hit_lighting = true
	var hit_lit := await snapshot(12)
	var hit := Samples.probe(hit_lit, camera, point)
	check(finite_hdr(hit_lit) and hit.g > green.g * 0.5 and hit.g < green.g * 1.6 and hit.b > 0.2,
			"Hit lighting retains indirect blue without doubling direct green: %s vs %s" % [hit, green])
	print("LUMEN WORLD CACHE mirror=%s multi=%s changed=%s hit=%s moved=%s" % [direct, bounced, green, hit, clear])
	fixture.free()
	camera.transform = old_camera
	sun.show()
	sky.sky_color = old_color
	sky.sky_intensity = 0
	sky.lumen_reflection_hit_lighting = old_hit_lighting


func world_cache() -> void:
	# Disable screen and probe fallback paths to isolate the cache lookup.
	sky.lumen_screen_traces_enabled = false
	sky.lumen_radiance_cache_enabled = false
	await check_cache_stages()
	var lit := await snapshot(24)
	var world := Samples.probe(lit, camera, Samples.RECEIVER)
	check(finite_hdr(lit) and Samples.red_bleed(world), "World Cache lights the cavity receiver: %s" % world)
	YutrelEnvironment.set_viewport_debug_view(view.get_viewport_rid(), YutrelEnvironment.DEBUG_VIEW_LUMEN_OVERVIEW)
	var debug := await snapshot(12)
	var cached := Samples.probe(debug, camera, Samples.RECEIVER)
	check(finite_hdr(debug) and Samples.red_bleed(cached), "World Cache view shows cached indirect lighting: %s" % cached)
	YutrelEnvironment.set_viewport_debug_view(view.get_viewport_rid(), YutrelEnvironment.DEBUG_VIEW_FINAL)
	await world_cache_reflections()
	await check_cache_stages()
	var restored := await snapshot(24)
	check(finite_hdr(restored) and Samples.red_bleed(Samples.probe(restored, camera, Samples.RECEIVER)),
			"World Cache restores diffuse lighting after table resizing and camera changes")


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
	sky.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	await image_hash()
	await hot_reload()
	await world_cache_light_function()
	await short_range_ao()
	await reflections()
	await translucency_gi()
	await layered_indirect()
	await switch_modes()
	await world_cache()
	print("LUMEN RUNTIME PASS" if failures == 0 else "LUMEN RUNTIME FAIL")
	quit(failures)
