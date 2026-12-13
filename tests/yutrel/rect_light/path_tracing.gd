extends RefCounted


func _mean_rgb(image: Image, radius: int) -> Vector3:
	var center := Vector2i(Vector2(image.get_size()) * 0.5)
	var total := Vector3.ZERO
	for y in range(-radius, radius + 1):
		for x in range(-radius, radius + 1):
			var c := image.get_pixelv(center + Vector2i(x, y))
			total += Vector3(c.r, c.g, c.b)
	return total / pow(2 * radius + 1, 2)


func run(test) -> void:
	var sky: YutrelEnvironment = test.sky
	var light: AreaLight3D = test.light
	var old_mode := sky.gi_mode
	var old_spp := sky.pt_samples_per_pixel
	var old_bounces := sky.pt_max_bounces
	var old_accumulate := sky.pt_accumulate
	var old_opacity := light.shadow_opacity
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	var direct := _mean_rgb(await test.snapshot(), 8)
	sky.pt_max_bounces = 1
	sky.pt_samples_per_pixel = 8
	sky.pt_accumulate = true
	sky.gi_mode = YutrelEnvironment.GI_MODE_PATH_TRACING
	test.check((await test.profile()).has("Yutrel Luisa Path Tracer"), "Luisa path tracer dispatched")
	var traced := _mean_rgb(await test.snapshot(12), 8)
	test.check(direct.x > 0.1 and absf(traced.x / direct.x - 1.0) < 0.01,
			"Luisa diffuse NEE agrees with analytical lighting within 1%% (%.5f vs %.5f)" % [traced.x, direct.x])

	# Replacing the light texture invalidates accumulated samples, even when the tile size is unchanged.
	var image := Image.create_empty(64, 64, false, Image.FORMAT_RGBA8)
	image.fill(Color.GREEN)
	var green := ImageTexture.create_from_image(image)
	light.area_texture = green
	var tint := _mean_rgb(await test.snapshot(5), 8)
	test.check(traced.y > 0.1 and tint.x < 0.001 and tint.z < 0.001 and absf(tint.y / traced.y - 1.0) < 0.01,
			"Luisa NEE uses the new green atlas tile without white history")
	light.area_texture = null

	# A shadow-only blocker occludes the +X half of the emitter. Only the blue
	# half should remain visible. A center or average texture fetch would be purple.
	image.fill(Color.BLUE)
	image.fill_rect(Rect2i(0, 0, 32, 64), Color.RED)
	var split := ImageTexture.create_from_image(image)
	light.area_texture = split
	light.shadow_enabled = true
	light.shadow_opacity = 1.0
	var box := BoxMesh.new()
	box.size = Vector3(1.5, 2.0, 0.02)
	var blocker := MeshInstance3D.new()
	blocker.mesh = box
	blocker.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_SHADOWS_ONLY
	blocker.position = Vector3(0.75, 0, 1)
	test.rig.add_child(blocker)
	var blue := _mean_rgb(await test.snapshot(12), 2)
	blocker.position.x = -0.75
	var red := _mean_rgb(await test.snapshot(12), 2)
	test.check(blue.z > 0.3 * traced.z and blue.x < 0.12 * blue.z and blue.y < 0.001 and
			red.x > 0.3 * traced.x and red.z < 0.12 * red.x and red.y < 0.001,
			"Luisa NEE samples mip zero at each visible point on the textured emitter")
	blocker.free()
	light.area_texture = null
	light.shadow_enabled = false
	light.shadow_opacity = old_opacity
	sky.gi_mode = old_mode
	sky.pt_max_bounces = old_bounces
	sky.pt_samples_per_pixel = old_spp
	sky.pt_accumulate = old_accumulate
	await test.snapshot()
