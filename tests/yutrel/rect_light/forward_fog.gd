extends RefCounted


func check_forward(test, blocker: MeshInstance3D) -> void:
	var light: AreaLight3D = test.light
	var wall: MeshInstance3D = test.wall
	var reference: Color = test.pixel(await test.snapshot())
	var glass := StandardMaterial3D.new()
	glass.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	glass.albedo_color.a = 0.65
	glass.metallic_specular = 0.0
	var forward := YutrelMaterial.new()
	forward.shader = load("res://rect_forward.slang")
	test.check(forward.shader != null and forward.shader.get_last_error().is_empty(), "Compile the rect forward material")
	for transparent in [true, false]:
		wall.material_override = glass if transparent else forward
		light.shadow_enabled = false
		var lit: Color = test.pixel(await test.snapshot())
		var expected := reference.r * (glass.albedo_color.a if transparent else 1.0)
		test.check(lit.r > 0.1 and absf(lit.r - expected) < 0.02 and maxf(lit.g, lit.b) < 0.002,
				"Red atlas diffuse matches the opaque integral on transparent=%s (%s)" % [transparent, lit])
		light.shadow_enabled = true
		light.shadow_opacity = 0.75
		var blocked: Color = test.pixel(await test.snapshot())
		test.check(absf(blocked.r / maxf(lit.r, 0.001) - 0.25) < 0.02,
				"Full occlusion honors shadow opacity on transparent=%s" % transparent)

	# The public forward API must hide the counts and flags packed in the high bits.
	var omni := OmniLight3D.new()
	omni.position.z = 2.0
	omni.light_color = Color.BLUE
	omni.omni_range = 6.0
	test.rig.add_child(omni)
	forward.set_shader_parameter("mode", 1)
	var meta: Color = test.pixel(await test.snapshot())
	test.check(absf(meta.r - 1.0) < 0.01 and absf(meta.g - 1.0) < 0.01 and meta.b > 0.99,
			"Forward reports two global lights and two clustered lights with shadows")
	forward.set_shader_parameter("mode", 0)
	light.shadow_enabled = false
	var mixed: Color = test.pixel(await test.snapshot())
	test.check(mixed.r > 0.1 and mixed.b > 0.05 and mixed.g < 0.002, "Forward shades both punctual and rect indices")
	omni.free()
	blocker.hide()

	wall.material_override = glass
	glass.metallic = 1.0
	glass.roughness = 0.12
	var specular: Image = await test.snapshot()
	var center: Color = test.pixel(specular)
	test.check(center.r > 0.05 and center.g < 0.002 and center.r > 4.0 * test.pixel(specular, 2.0).r,
			"Transparent GGX representative point stays inside the colored source")

	# A rear panel behind the camera forces analytical secondary-hit shading.
	wall.material_override = forward
	forward.set_shader_parameter("mode", 2)
	var panel := MeshInstance3D.new()
	var quad := QuadMesh.new()
	quad.size = Vector2(4, 4)
	panel.mesh = quad
	panel.rotation.y = PI
	panel.position.z = 6.0
	test.rig.add_child(panel)
	light.position.z = 5.0
	light.rotation.y = PI
	var reflected: Color = test.pixel(await test.snapshot(5))
	test.check(reflected.r > 0.1 and maxf(reflected.g, reflected.b) < 0.002, "Forward RT hit receives the red rect source")
	panel.free()


func check_transmission(test, blocker: MeshInstance3D) -> void:
	var light: AreaLight3D = test.light
	test.wall.hide()
	var profile := YutrelSubsurfaceProfile.new()
	profile.mean_free_path_color = Color.WHITE
	profile.mean_free_path_distance = 1.2
	profile.transmission_strength = 0.0
	var skin := YutrelMaterial.new()
	skin.shader = load("res://models.slang")
	skin.subsurface_profile = profile
	var slab := MeshInstance3D.new()
	var box := BoxMesh.new()
	box.size = Vector3(3.0, 3.0, 0.004)
	slab.mesh = box
	slab.material_override = skin
	test.rig.add_child(slab)
	light.position.z = -1.5
	light.rotation.y = PI
	light.shadow_enabled = true
	light.shadow_opacity = 1.0
	blocker.position.z = -0.5
	blocker.hide()
	var off: Color = test.pixel(await test.snapshot())
	profile.transmission_strength = 1.0
	var backlit: Color = test.pixel(await test.snapshot())
	test.check(off.r < 0.001 and backlit.r > 0.01 and maxf(backlit.g, backlit.b) < 0.001,
			"Only backlit Burley transmission carries the red atlas source through a 4 mm slab (%s)" % backlit)
	blocker.show()
	test.check(test.pixel(await test.snapshot()).r < 0.001, "A rear blocker occludes rect transmission past the slab exit")
	slab.free()
	test.wall.show()


func check_fog(test, blocker: MeshInstance3D) -> void:
	var light: AreaLight3D = test.light
	var sky: YutrelEnvironment = test.sky
	var black := StandardMaterial3D.new()
	black.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	black.albedo_color = Color.BLACK
	test.wall.material_override = black
	var settings := {
		"fog_enabled": true,
		"fog_density": 0.15,
		"fog_height_falloff": 0.01,
		"fog_inscattering_color": Color.BLACK,
		"fog_volumetric_enabled": true,
		"fog_volumetric_view_distance": 10.0,
		"fog_volumetric_temporal_reprojection": false,
		"fog_volumetric_indirect_intensity": 0.0,
		"fog_volumetric_local_light_intensity": 1.0,
		"fog_volumetric_scattering_distribution": 0.0,
	}
	var previous := {}
	for key in settings:
		previous[key] = sky.get(key)
		sky.set(key, settings[key])

	# Side-light the entire center column. The screen stays black except for scattering.
	light.position = Vector3(2, 0, 2)
	light.rotation.y = PI / 2.0
	light.light_energy = 20.0
	light.shadow_enabled = false
	var box := blocker.mesh as BoxMesh
	box.size = Vector3(0.05, 6, 8)
	blocker.position = Vector3(1, 0, 2)
	blocker.show()
	var unshadowed: Color = test.pixel(await test.snapshot(4))
	light.shadow_enabled = true
	var blocked: Color = test.pixel(await test.snapshot(4))
	blocker.hide()
	var open: Color = test.pixel(await test.snapshot(4))
	test.check(unshadowed.r > 0.02 and maxf(unshadowed.g, unshadowed.b) < 0.002,
			"Volume scattering samples the red atlas tile (%s)" % unshadowed)
	test.check(blocked.r < unshadowed.r * 0.1 and open.r > unshadowed.r * 0.9,
			"A side blocker casts a volumetric rect shadow (%s, %s)" % [blocked, open])
	for key in previous:
		sky.set(key, previous[key])


func run(test) -> void:
	var light: AreaLight3D = test.light
	var old_light := light.transform
	var old_energy := light.light_energy
	var old_opacity := light.shadow_opacity
	var old_shadows := light.shadow_enabled
	var old_material: Material = test.wall.material_override
	var old_mode: int = test.sky.shadow_mode
	test.sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	var red := Image.create_empty(64, 64, false, Image.FORMAT_RGBA8)
	red.fill(Color.RED)
	var tex := ImageTexture.create_from_image(red)
	light.area_texture = tex
	var blocker := MeshInstance3D.new()
	var box := BoxMesh.new()
	box.size = Vector3(2.0, 2.0, 0.05)
	blocker.mesh = box
	blocker.position.z = 1.0
	blocker.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_SHADOWS_ONLY
	test.rig.add_child(blocker)
	await check_forward(test, blocker)
	await check_transmission(test, blocker)
	await check_fog(test, blocker)
	blocker.free()
	light.area_texture = null
	light.transform = old_light
	light.light_energy = old_energy
	light.shadow_enabled = old_shadows
	light.shadow_opacity = old_opacity
	test.wall.material_override = old_material
	test.sky.shadow_mode = old_mode
