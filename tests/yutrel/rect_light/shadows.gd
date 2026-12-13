extends RefCounted


# Average per-pixel visibility across a small patch so two shadow rays per
# pixel can resolve the penumbra without depending on a particular frame.
func visibility(test, lit: Image, shadow: Image, x := 0.0) -> float:
	var total := 0.0
	for i in range(-3, 4):
		for j in range(-7, 8):
			var u := x + i * 0.05
			var v := j * 0.05
			var reference: Color = test.pixel(lit, u, v)
			var sample_color: Color = test.pixel(shadow, u, v)
			total += sample_color.r / maxf(reference.r, 1e-5)
	return total / 105.0


func run(test) -> void:
	var light: AreaLight3D = test.light
	var rig: Node3D = test.rig
	var camera: Camera3D = test.camera
	var old_opacity := light.shadow_opacity
	var old_shadows := light.shadow_enabled
	var old_light := light.transform
	var old_camera := camera.transform
	var old_rig := rig.transform
	var box := BoxMesh.new()
	box.size = Vector3(1.5, 3.0, 0.05)
	var blocker := MeshInstance3D.new()
	blocker.mesh = box
	blocker.position.z = 1.0
	blocker.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_SHADOWS_ONLY
	rig.add_child(blocker)

	# The blocker is halfway from the receiver to a two-metre-wide source.
	# Its umbra ends near x=0.5 and the far penumbra edge is near x=2.5.
	light.shadow_enabled = false
	var lit: Image = await test.snapshot()
	light.shadow_enabled = true
	light.shadow_opacity = 1.0
	var shadow: Image = await test.snapshot()
	var stages: PackedStringArray = await test.profile()
	test.check(stages.has("Yutrel RT Scene Update"), "Rect shadows build the ray tracing scene")
	test.check(test.pixel(lit).r > 0.1 and visibility(test, lit, shadow) < 0.02, "Opaque rect umbra")
	var soft := visibility(test, lit, shadow, 1.25)
	test.check(soft > 0.1 and soft < 0.9, "Partially visible rect produces a penumbra (%f)" % soft)
	test.check(visibility(test, lit, shadow, 3.0) > 0.98, "The shadow ends outside the penumbra")
	light.shadow_opacity = 0.6
	var partial: Image = await test.snapshot()
	test.check(absf(visibility(test, lit, partial) - 0.4) < 0.015, "Shadow opacity attenuates only the occluded fraction")

	# Turn the receiver into a horizontal floor. Half of the vertical emitter
	# extends underground. A box immediately under the floor must have no
	# effect, even on pixels where both sampled directions are below it.
	rig.rotation.x = -PI / 2.0
	camera.global_transform = Transform3D(rig.global_basis, rig.to_global(Vector3(0, 0, 4)))
	light.position = Vector3(2, 0, 0)
	light.rotation.y = PI / 2.0
	light.shadow_opacity = 1.0
	light.shadow_enabled = false
	box.size = Vector3(0.2, 3.0, 1.2)
	blocker.position = Vector3(1, 0, -0.61)
	var floor_lit: Image = await test.snapshot()
	light.shadow_enabled = true
	var floor_shadow: Image = await test.snapshot()
	var above := visibility(test, floor_lit, floor_shadow)
	test.check(test.pixel(floor_lit).r > 0.01 and absf(above - 1.0) < 0.01,
			"An underground blocker cannot shadow the opaque floor (%f)" % above)
	blocker.position.z = 0.61
	var blocked: Image = await test.snapshot()
	test.check(visibility(test, floor_lit, blocked) < 0.65, "A blocker above the floor still occludes the visible half")

	blocker.free()
	rig.transform = old_rig
	camera.transform = old_camera
	light.transform = old_light
	light.shadow_enabled = old_shadows
	light.shadow_opacity = old_opacity
