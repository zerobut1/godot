extends RefCounted


func run(test) -> void:
	var sky: YutrelEnvironment = test.sky
	var camera: Camera3D = test.camera
	var light: AreaLight3D = test.light
	var old_camera := camera.transform
	var old_projection := camera.projection
	var old_light := light.transform
	var old_range := light.area_range
	var old_energy := light.light_energy
	var old_shadows := light.shadow_enabled
	var old_material: Material = test.wall.material_override
	var settings := {
		"gi_mode": YutrelEnvironment.GI_MODE_OFF,
		"rt_reflection_enabled": false,
		"rt_reflection_half_resolution": false,
		"lumen_world_cache_path_downsample_factor": 2,
		"lumen_world_cache_max_frames_accumulated": 4,
		"lumen_world_cache_max_bounces": 1,
		"lumen_screen_traces_enabled": false,
		"lumen_radiance_cache_enabled": false,
		"lumen_reflections_enabled": false,
		"lumen_reflection_hit_lighting": true,
	}
	var previous := {}
	for key in settings:
		previous[key] = sky.get(key)
		sky.set(key, settings[key])

	# A rear panel receives all direct light. The camera sees only the front
	# wall on the dark side of the emitter, eliminating direct and screen hits.
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.global_position = test.rig.to_global(Vector3.BACK)
	var matte := StandardMaterial3D.new()
	matte.metallic_specular = 0
	var mesh := QuadMesh.new()
	mesh.size = Vector2(6, 6)
	mesh.material = matte
	var panel := MeshInstance3D.new()
	panel.mesh = mesh
	panel.rotation.y = PI
	panel.position.z = 4
	test.rig.add_child(panel)
	light.rotation.y = PI
	light.position.z = 2.8
	light.area_range = 1.8
	light.light_energy = 12.0
	light.shadow_enabled = true
	test.check(camera.is_position_behind(panel.global_position), "Bounce panel is off screen")
	var dark: Color = test.pixel(await test.snapshot())
	test.check(dark.get_luminance() < 0.001, "Receiver behind the emitter stays dark without indirect light")

	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var white: Color = test.pixel(await test.snapshot(32))
	test.check(minf(white.r, minf(white.g, white.b)) > 0.01, "White rect bounces through the Lumen World Cache (%s)" % white)
	var red := Image.create_empty(64, 64, false, Image.FORMAT_RGBA8)
	red.fill(Color.RED)
	var tex := ImageTexture.create_from_image(red)
	light.area_texture = tex
	var bounce: Color = test.pixel(await test.snapshot(48))
	test.check(bounce.r > 0.01 and bounce.r > 4.0 * maxf(bounce.g, bounce.b),
			"Red atlas tile changes the Lumen bounce on the white wall (%s)" % bounce)

	var mirror := StandardMaterial3D.new()
	mirror.metallic = 1.0
	mirror.roughness = 0.02
	test.wall.material_override = mirror
	sky.lumen_reflections_enabled = true
	# The reflected point lies beyond the center range but within reach of the near edge.
	light.position.x = 1.5
	test.check(light.position.distance_to(panel.position) > light.area_range, "Reflected hit is outside the punctual sphere")
	var hit: Color = test.pixel(await test.snapshot(16))
	test.check((await test.profile()).has("Yutrel Lumen Refl HWRT HitLight"), "Mirror uses Lumen hit lighting")
	test.check(hit.r > 0.1 and maxf(hit.g, hit.b) < 0.02,
			"Lumen hit lighting sees the textured rect beyond its center range (%s)" % hit)

	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.rt_reflection_enabled = true
	var reflection: Color = test.pixel(await test.snapshot(8))
	test.check((await test.profile()).has("Yutrel RT Reflection Trace"), "Mirror uses the standalone RT reflection pass")
	test.check(reflection.r > 0.1 and maxf(reflection.g, reflection.b) < 0.02,
			"RT reflections see the red rect on the off-screen panel (%s)" % reflection)
	sky.rt_reflection_enabled = false
	test.wall.material_override = old_material
	light.position.x = 0.0
	var volume := YutrelDDGIVolume.new()
	volume.position.z = 1.8
	volume.size = Vector3(5, 5, 5)
	volume.probe_counts = Vector3i(5, 5, 5)
	volume.rays_per_probe = 256
	volume.hysteresis = 0.4
	volume.probe_classification = false
	volume.probe_relocation = false
	test.rig.add_child(volume)
	sky.gi_mode = YutrelEnvironment.GI_MODE_DDGI
	var ddgi: Color = test.pixel(await test.snapshot(24))
	test.check((await test.profile()).has("Yutrel DDGI Trace"), "Volume uses DDGI probe tracing")
	test.check(ddgi.r > 0.006 and ddgi.r > 4.0 * maxf(ddgi.g, ddgi.b),
			"DDGI carries the red atlas tint to the out-of-range receiver (%s)" % ddgi)

	light.area_texture = null
	volume.free()
	panel.free()
	light.transform = old_light
	light.area_range = old_range
	light.light_energy = old_energy
	light.shadow_enabled = old_shadows
	camera.transform = old_camera
	camera.projection = old_projection
	for key in previous:
		sky.set(key, previous[key])
	await test.snapshot()
