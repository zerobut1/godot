extends SceneTree

const SIZE := Vector2i(257, 159)
var view: SubViewport
var camera: Camera3D
var sky: YutrelEnvironment
var sun: DirectionalLight3D
var failures := 0

var sss_shader: YutrelShader
var eye_shader: YutrelShader
var hair_shader: YutrelShader
var cloth_shader: YutrelShader
var fwd_shader: YutrelShader


func _initialize() -> void:
	run_test.call_deferred()


func check(ok: bool, message: String) -> void:
	if not ok:
		failures += 1
		push_error("SKINNING FAIL: " + message)


func snapshot(frames := 3) -> Image:
	for _i in frames:
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func is_finite_color(c: Color) -> bool:
	return is_finite(c.r) and is_finite(c.g) and is_finite(c.b) and is_finite(c.a)


func check_all_finite(img: Image, label: String) -> void:
	for y in range(0, img.get_height(), 4):
		for x in range(0, img.get_width(), 4):
			if not is_finite_color(img.get_pixel(x, y)):
				check(false, "%s: non-finite pixel at (%d, %d)" % [label, x, y])
				return


func sample_world(img: Image, world_pos: Vector3) -> Color:
	var px := Vector2i(camera.unproject_position(world_pos))
	px.x = clampi(px.x, 0, img.get_width() - 1)
	px.y = clampi(px.y, 0, img.get_height() - 1)
	return img.get_pixelv(px)


func set_sun_dir(dir_to_sun: Vector3) -> void:
	var d := dir_to_sun.normalized()
	var up := Vector3.RIGHT if absf(d.y) > 0.98 else Vector3.UP
	sun.look_at_from_position(d, Vector3.ZERO, up)


func make_quad_arrays(half_w: float, half_h: float, z: float = 0.0) -> Array:
	var arr := []
	arr.resize(Mesh.ARRAY_MAX)
	arr[Mesh.ARRAY_VERTEX] = PackedVector3Array([
		Vector3(-half_w, -half_h, z),
		Vector3(half_w, -half_h, z),
		Vector3(half_w, half_h, z),
		Vector3(-half_w, half_h, z),
	])
	arr[Mesh.ARRAY_NORMAL] = PackedVector3Array([
		Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1),
	])
	arr[Mesh.ARRAY_TANGENT] = PackedFloat32Array([
		1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1,
	])
	arr[Mesh.ARRAY_TEX_UV] = PackedVector2Array([
		Vector2(0, 1), Vector2(1, 1), Vector2(1, 0), Vector2(0, 0),
	])
	arr[Mesh.ARRAY_INDEX] = PackedInt32Array([0, 2, 1, 0, 3, 2])
	return arr


func make_skinned_quad_mesh(half_w: float, half_h: float, bone_ids: PackedInt32Array, bone_weights: PackedFloat32Array, compress: bool = false, extra_zero_weight_quad: bool = false) -> ArrayMesh:
	var arr := make_quad_arrays(half_w, half_h, 0.0)
	var verts: PackedVector3Array = arr[Mesh.ARRAY_VERTEX]
	var norms: PackedVector3Array = arr[Mesh.ARRAY_NORMAL]
	var tangs: PackedFloat32Array = arr[Mesh.ARRAY_TANGENT]
	var uvs: PackedVector2Array = arr[Mesh.ARRAY_TEX_UV]
	var idxs: PackedInt32Array = arr[Mesh.ARRAY_INDEX]
	var w_per_vert := bone_ids.size()
	var bones := PackedInt32Array()
	var weights := PackedFloat32Array()
	for _v in 4:
		for k in w_per_vert:
			bones.append(bone_ids[k])
			weights.append(bone_weights[k])

	if extra_zero_weight_quad:
		# Second quad shifted left at x=-1.4 with all-zero bone weights (must stay at bind pose).
		var ox := -1.4
		verts.append_array(PackedVector3Array([
			Vector3(ox - 0.25, -0.25, 0.0),
			Vector3(ox + 0.25, -0.25, 0.0),
			Vector3(ox + 0.25, 0.25, 0.0),
			Vector3(ox - 0.25, 0.25, 0.0),
		]))
		norms.append_array(PackedVector3Array([
			Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1),
		]))
		tangs.append_array(PackedFloat32Array([
			1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1,
		]))
		uvs.append_array(PackedVector2Array([
			Vector2(0, 1), Vector2(1, 1), Vector2(1, 0), Vector2(0, 0),
		]))
		idxs.append_array(PackedInt32Array([4, 6, 5, 4, 7, 6]))
		for _v in 4:
			for _k in w_per_vert:
				bones.append(0)
				weights.append(0.0)

	arr[Mesh.ARRAY_VERTEX] = verts
	arr[Mesh.ARRAY_NORMAL] = norms
	arr[Mesh.ARRAY_TANGENT] = tangs
	arr[Mesh.ARRAY_TEX_UV] = uvs
	arr[Mesh.ARRAY_INDEX] = idxs
	arr[Mesh.ARRAY_BONES] = bones
	arr[Mesh.ARRAY_WEIGHTS] = weights

	var flags := 0
	if w_per_vert == 8:
		flags |= Mesh.ARRAY_FLAG_USE_8_BONE_WEIGHTS
	if compress:
		flags |= Mesh.ARRAY_FLAG_COMPRESS_ATTRIBUTES
	var mesh := ArrayMesh.new()
	mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arr, [], {}, flags)
	return mesh


func make_skeleton(bone_count: int) -> Skeleton3D:
	var sk := Skeleton3D.new()
	for i in bone_count:
		sk.add_bone("bone_%04d" % i)
		sk.set_bone_rest(i, Transform3D.IDENTITY)
		if i > 0:
			sk.set_bone_parent(i, -1)
	return sk


func make_std_mat(col: Color, rough: float = 0.85, metal: float = 0.0) -> YutrelMaterial:
	var m := YutrelMaterial.new()
	m.set_shader_parameter("base_color", col)
	m.set_shader_parameter("roughness", rough)
	m.set_shader_parameter("metallic", metal)
	return m


func test_4weight_and_8weight_over_256_bones() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.show()
	sun.shadow_enabled = false
	sun.light_energy = 1.0
	sun.light_color = Color.WHITE
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	# 1A: 4-weight compressed & uncompressed + non-uniform scale + negative-scale normal test.
	for compress in [false, true]:
		var sk := make_skeleton(6)
		view.add_child(sk)
		var mi := MeshInstance3D.new()
		mi.mesh = make_skinned_quad_mesh(0.35, 0.35, PackedInt32Array([2, 3, 0, 0]), PackedFloat32Array([0.5, 0.5, 0.0, 0.0]), compress)
		mi.material_override = make_std_mat(Color(0.9, 0.2, 0.15))
		sk.add_child(mi)
		mi.skeleton = mi.get_path_to(sk)

		# Move bones 2 and 3 to +X = 0.8, +Y = 0.25 with non-uniform scale (1.4, 0.7, 1.0)
		var xform := Transform3D(Basis.from_scale(Vector3(1.4, 0.7, 1.0)), Vector3(0.8, 0.25, 0.0))
		sk.set_bone_pose_position(2, xform.origin)
		sk.set_bone_pose_scale(2, Vector3(1.4, 0.7, 1.0))
		sk.set_bone_pose_position(3, xform.origin)
		sk.set_bone_pose_scale(3, Vector3(1.4, 0.7, 1.0))

		var img := await snapshot(4)
		var c_origin := sample_world(img, Vector3(0.0, 0.0, 0.0))
		var c_moved := sample_world(img, Vector3(0.8, 0.25, 0.0))
		print("SKINNING 4w compress=%s origin=%s moved=%s" % [compress, c_origin, c_moved])
		check(c_origin.r < 0.05, "4w (compress=%s): rest origin is empty after bone move" % compress)
		check(c_moved.r > 0.35 and c_moved.r > c_moved.g * 2.5, "4w (compress=%s): quad moved to bone pose and lit properly" % compress)

		# Negative scale on X (mirror bone): normal must still face +Z (lit by +Z sun, not inverted!).
		sk.set_bone_pose_scale(2, Vector3(-1.0, 1.0, 1.0))
		sk.set_bone_pose_scale(3, Vector3(-1.0, 1.0, 1.0))
		mi.material_override.cull_mode = YutrelMaterial.CULL_MODE_DISABLED
		var img_neg := await snapshot(4)
		var c_neg := sample_world(img_neg, Vector3(0.8, 0.25, 0.0))
		print("SKINNING 4w compress=%s neg_scale=%s" % [compress, c_neg])
		check(c_neg.r > 0.35, "4w (compress=%s): negative-scale bone preserves outward normal" % compress)
		sk.queue_free()
		await process_frame

	# 1B: 310 bones (>256 uint16 indices) + 8 weights/vert + non-normalized weights + zero-weight fallback quad.
	var sk310 := make_skeleton(310)
	view.add_child(sk310)
	var b8 := PackedInt32Array([295, 297, 299, 301, 303, 305, 307, 309])
	# Intentionally sum != 1.0 (sum = 0.80) to test safe weight normalization!
	var w8 := PackedFloat32Array([0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1])
	var mi310 := MeshInstance3D.new()
	mi310.mesh = make_skinned_quad_mesh(0.35, 0.35, b8, w8, false, true)
	mi310.material_override = make_std_mat(Color(0.15, 0.85, 0.3))
	sk310.add_child(mi310)
	mi310.skeleton = mi310.get_path_to(sk310)

	for bi in b8:
		sk310.set_bone_pose_position(bi, Vector3(0.95, -0.25, 0.0))

	var img310 := await snapshot(4)
	var c_rest := sample_world(img310, Vector3(0.0, 0.0, 0.0))
	var c_hi := sample_world(img310, Vector3(0.95, -0.25, 0.0))
	var c_zero_w := sample_world(img310, Vector3(-1.4, 0.0, 0.0))
	print("SKINNING 310bones_8w rest=%s moved=%s zero_w=%s" % [c_rest, c_hi, c_zero_w])
	check(c_rest.g < 0.05, "310-bone 8w: origin empty after moving bones 295..309")
	check(c_hi.g > 0.35 and c_hi.g > c_hi.r * 2.5, "310-bone 8w: vertices bound to uint16 bones >256 moved accurately")
	check(c_zero_w.g > 0.35, "310-bone 8w: zero-weight vertices fall back cleanly to bind-pose")
	sk310.queue_free()
	await process_frame


func test_blend_shapes_and_combined() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.show()
	sun.shadow_enabled = false
	sun.light_energy = 1.0
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	for mode in [Mesh.BLEND_SHAPE_MODE_NORMALIZED, Mesh.BLEND_SHAPE_MODE_RELATIVE]:
		var mode_name := "NORMALIZED" if mode == Mesh.BLEND_SHAPE_MODE_NORMALIZED else "RELATIVE"
		var base := make_quad_arrays(0.32, 0.32, 0.0)
		var bs0 := []
		bs0.resize(Mesh.ARRAY_MAX)
		var bs1 := []
		bs1.resize(Mesh.ARRAY_MAX)

		var base_v: PackedVector3Array = base[Mesh.ARRAY_VERTEX]
		var v0 := PackedVector3Array()
		var v1 := PackedVector3Array()
		for p in base_v:
			if mode == Mesh.BLEND_SHAPE_MODE_NORMALIZED:
				v0.append(p + Vector3(0.9, 0.0, 0.0))
				v1.append(p + Vector3(0.0, 0.6, 0.0))
			else:
				v0.append(Vector3(0.9, 0.0, 0.0))
				v1.append(Vector3(0.0, 0.6, 0.0))
		bs0[Mesh.ARRAY_VERTEX] = v0
		bs0[Mesh.ARRAY_NORMAL] = PackedVector3Array([Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1)])
		bs0[Mesh.ARRAY_TANGENT] = base[Mesh.ARRAY_TANGENT]
		bs1[Mesh.ARRAY_VERTEX] = v1
		bs1[Mesh.ARRAY_NORMAL] = PackedVector3Array([Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1)])
		bs1[Mesh.ARRAY_TANGENT] = base[Mesh.ARRAY_TANGENT]

		var mesh := ArrayMesh.new()
		mesh.blend_shape_mode = mode
		mesh.add_blend_shape("shift_x")
		mesh.add_blend_shape("shift_y")
		mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, base, [bs0, bs1], {}, 0)

		var mi := MeshInstance3D.new()
		mi.mesh = mesh
		mi.material_override = make_std_mat(Color(0.2, 0.45, 0.95))
		view.add_child(mi)

		# Rest pose (w = 0, 0)
		var img0 := await snapshot(4)
		check(sample_world(img0, Vector3(0, 0, 0)).b > 0.35, "BlendShape %s: rest pose visible at origin" % mode_name)

		# Combined superposition (w0 = 0.5, w1 = 0.5) -> target center (0.45, 0.30, 0.0) in both modes!
		mi.set_blend_shape_value(0, 0.5)
		mi.set_blend_shape_value(1, 0.5)
		var img1 := await snapshot(4)
		var c_orig := sample_world(img1, Vector3(0.0, 0.0, 0.0))
		var c_sup := sample_world(img1, Vector3(0.45, 0.30, 0.0))
		print("SKINNING bs_%s orig=%s sup=%s" % [mode_name, c_orig, c_sup])
		check(c_sup.b > 0.35 and c_sup.b > c_sup.r * 2.0, "BlendShape %s: multi-shape superposition reaches (0.45, 0.30)" % mode_name)

		mi.queue_free()
		await process_frame

	# Combined Skeleton + Blend Shape: morph +X=0.6, then bone translate +Y=0.5 -> (0.6, 0.5, 0.0).
	var sk := make_skeleton(2)
	view.add_child(sk)
	var base_c := make_quad_arrays(0.32, 0.32, 0.0)
	base_c[Mesh.ARRAY_BONES] = PackedInt32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])
	base_c[Mesh.ARRAY_WEIGHTS] = PackedFloat32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])
	var bs_c := []
	bs_c.resize(Mesh.ARRAY_MAX)
	bs_c[Mesh.ARRAY_VERTEX] = PackedVector3Array([Vector3(0.6, 0, 0), Vector3(0.6, 0, 0), Vector3(0.6, 0, 0), Vector3(0.6, 0, 0)])
	bs_c[Mesh.ARRAY_NORMAL] = base_c[Mesh.ARRAY_NORMAL]
	bs_c[Mesh.ARRAY_TANGENT] = base_c[Mesh.ARRAY_TANGENT]
	var mesh_c := ArrayMesh.new()
	mesh_c.blend_shape_mode = Mesh.BLEND_SHAPE_MODE_RELATIVE
	mesh_c.add_blend_shape("dx")
	mesh_c.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, base_c, [bs_c], {}, 0)

	var mi_c := MeshInstance3D.new()
	mi_c.mesh = mesh_c
	mi_c.material_override = make_std_mat(Color(0.95, 0.75, 0.15))
	sk.add_child(mi_c)
	mi_c.skeleton = mi_c.get_path_to(sk)
	mi_c.set_blend_shape_value(0, 1.0)
	sk.set_bone_pose_position(1, Vector3(0.0, 0.5, 0.0))

	var img_c := await snapshot(4)
	var c_comb := sample_world(img_c, Vector3(0.6, 0.5, 0.0))
	var c_orig_c := sample_world(img_c, Vector3(0.0, 0.0, 0.0))
	print("SKINNING combined orig=%s combined=%s" % [c_orig_c, c_comb])
	check(c_orig_c.r < 0.05 and c_comb.r > 0.35 and c_comb.g > 0.25, "Combined skeleton + blend shape reaches (0.6, 0.5)")
	sk.queue_free()
	await process_frame


func test_full_pipeline_shading_shadows_lumen_forward_transparent_pt() -> void:
	# 3A: Custom deferred shading models (SSS, Eye, Hair, Cloth) + Transparent + Custom @domain(forward) on skinned meshes.
	sky.sky_intensity = 0.25
	sky.sky_color = Color(0.5, 0.6, 0.8)
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.show()
	sun.shadow_enabled = true
	sun.light_energy = 1.2
	set_sun_dir(Vector3(0.3, 0.2, 0.9))

	var sk := make_skeleton(6)
	view.add_child(sk)

	var sss_prof := YutrelSubsurfaceProfile.new()
	var m_sss := YutrelMaterial.new()
	m_sss.shader = sss_shader
	m_sss.subsurface_profile = sss_prof

	var m_eye := YutrelMaterial.new()
	m_eye.shader = eye_shader

	var m_hair := YutrelMaterial.new()
	m_hair.shader = hair_shader

	var m_cloth := YutrelMaterial.new()
	m_cloth.shader = cloth_shader

	var m_trans := YutrelMaterial.new()
	m_trans.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND
	m_trans.set_shader_parameter("base_color", Color(0.1, 0.9, 0.9, 0.5))
	m_trans.set_shader_parameter("roughness", 0.3)

	var m_fwd := YutrelMaterial.new()
	m_fwd.shader = fwd_shader
	m_fwd.set_shader_parameter("albedo", Vector3(0.2, 0.9, 0.25))
	m_fwd.set_shader_parameter("extrude", 0.02)

	var mats := [m_sss, m_eye, m_hair, m_cloth, m_trans, m_fwd]
	var targets := [
		Vector3(-1.35, 0.35, 0.0),
		Vector3(-0.8, 0.35, 0.0),
		Vector3(-0.25, 0.35, 0.0),
		Vector3(0.3, 0.35, 0.0),
		Vector3(0.85, 0.35, 0.0),
		Vector3(1.35, 0.35, 0.0),
	]
	for i in mats.size():
		var mi := MeshInstance3D.new()
		mi.mesh = make_skinned_quad_mesh(0.22, 0.22, PackedInt32Array([i, 0, 0, 0]), PackedFloat32Array([1.0, 0.0, 0.0, 0.0]))
		mi.material_override = mats[i]
		sk.add_child(mi)
		mi.skeleton = mi.get_path_to(sk)
		sk.set_bone_pose_position(i, targets[i])

	var img_mats := await snapshot(5)
	check_all_finite(img_mats, "All shading models on skinned meshes")
	for i in mats.size():
		var c := sample_world(img_mats, targets[i])
		var luma := maxf(c.r, maxf(c.g, c.b))
		print("SKINNING shading_model[%d] color=%s" % [i, c])
		check(luma > 0.08, "Skinned shading model %d renders non-black at deformed bone position" % i)

	sk.queue_free()
	await process_frame

	# 3B: CSM + RT Shadows + Dynamic BLAS Refit tracking moving skinned caster (both standard and @domain(forward)).
	sky.sky_intensity = 0.0
	sun.light_energy = 1.5
	sun.shadow_enabled = true
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	var receiver := MeshInstance3D.new()
	var rq := QuadMesh.new()
	rq.size = Vector2(3.6, 2.2)
	receiver.mesh = rq
	receiver.position = Vector3(0.0, 0.0, -0.8)
	receiver.material_override = make_std_mat(Color(1.0, 1.0, 1.0))
	view.add_child(receiver)

	var sk_sh := make_skeleton(2)
	view.add_child(sk_sh)
	var caster := MeshInstance3D.new()
	caster.mesh = make_skinned_quad_mesh(0.32, 0.32, PackedInt32Array([1, 0, 0, 0]), PackedFloat32Array([1.0, 0.0, 0.0, 0.0]))
	caster.position = Vector3(0.0, 0.0, 0.2)
	caster.material_override = make_std_mat(Color(0.2, 0.2, 0.2))
	sk_sh.add_child(caster)
	caster.skeleton = caster.get_path_to(sk_sh)

	# Also verify custom @domain(forward) shadow caster deforms in CSM!
	var fwd_caster := MeshInstance3D.new()
	fwd_caster.mesh = make_skinned_quad_mesh(0.28, 0.28, PackedInt32Array([1, 0, 0, 0]), PackedFloat32Array([1.0, 0.0, 0.0, 0.0]))
	fwd_caster.position = Vector3(0.0, -0.65, 0.2)
	fwd_caster.material_override = m_fwd
	sk_sh.add_child(fwd_caster)
	fwd_caster.skeleton = fwd_caster.get_path_to(sk_sh)

	for sh_mode in [YutrelEnvironment.SHADOW_MODE_CSM, YutrelEnvironment.SHADOW_MODE_RAY_TRACED]:
		var mname := "CSM" if sh_mode == YutrelEnvironment.SHADOW_MODE_CSM else "RT"
		sky.shadow_mode = sh_mode
		# Pose A: bone at x = -0.7 (casts shadow on receiver at x = -0.7, receiver at x = +0.7 is lit)
		sk_sh.set_bone_pose_position(1, Vector3(-0.7, 0.0, 0.0))
		var img_a := await snapshot(6)
		var lit_r := sample_world(img_a, Vector3(0.7, 0.0, -0.8))
		var sh_l := sample_world(img_a, Vector3(-0.7, 0.0, -0.8))
		# Pose B: bone moves to x = +0.7 -> shadow MUST move from left to right (proves BLAS refit & CSM sync!)
		sk_sh.set_bone_pose_position(1, Vector3(0.7, 0.0, 0.0))
		var img_b := await snapshot(6)
		var lit_l := sample_world(img_b, Vector3(-0.7, 0.0, -0.8))
		var sh_r := sample_world(img_b, Vector3(0.7, 0.0, -0.8))
		print("SKINNING shadow_%s A(shL=%s litR=%s) B(litL=%s shR=%s)" % [mname, sh_l, lit_r, lit_l, sh_r])
		check(lit_r.r > 0.4 and sh_l.r < lit_r.r * 0.4, "%s: Pose A casts shadow on left" % mname)
		check(lit_l.r > 0.4 and sh_r.r < lit_l.r * 0.4, "%s: Pose B dynamic refit moves shadow to right" % mname)

	sk_sh.queue_free()
	receiver.queue_free()
	await process_frame

	# 3C: Lumen Reflections (Dynamic BLAS Refit + Hit Lighting).
	sky.sky_intensity = 0.1
	sky.sky_color = Color(0.05, 0.05, 0.08)
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	sun.light_energy = 1.0
	set_sun_dir(Vector3(0.0, 0.2, 1.0))

	# Mirror behind origin facing +Z (toward camera), bright red skinned quad BEHIND camera (off-screen!) reflecting in mirror!
	var mirror := MeshInstance3D.new()
	var mq := QuadMesh.new()
	mq.size = Vector2(3.0, 2.0)
	mirror.mesh = mq
	mirror.position = Vector3(0.0, 0.0, -0.5)
	mirror.material_override = make_std_mat(Color(1.0, 1.0, 1.0), 0.02, 1.0)
	view.add_child(mirror)

	var sk_lumen := make_skeleton(2)
	view.add_child(sk_lumen)
	var hero := MeshInstance3D.new()
	# Quad facing -Z (toward the mirror!) positioned behind the camera at z=+2.8 so it is visible ONLY in the mirror!
	var h_arr := make_quad_arrays(0.45, 0.45, 0.0)
	h_arr[Mesh.ARRAY_INDEX] = PackedInt32Array([0, 1, 2, 0, 2, 3])
	h_arr[Mesh.ARRAY_NORMAL] = PackedVector3Array([Vector3(0, 0, -1), Vector3(0, 0, -1), Vector3(0, 0, -1), Vector3(0, 0, -1)])
	h_arr[Mesh.ARRAY_BONES] = PackedInt32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])
	h_arr[Mesh.ARRAY_WEIGHTS] = PackedFloat32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])
	var h_mesh := ArrayMesh.new()
	h_mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, h_arr)
	hero.mesh = h_mesh
	hero.position = Vector3(0.0, 0.0, 2.8)
	var hero_mat := make_std_mat(Color(1.0, 0.05, 0.05), 0.8, 0.0)
	hero_mat.set_shader_parameter("emissive_color", Color(4.0, 0.1, 0.1))
	hero_mat.set_shader_parameter("emissive_strength", 1.0)
	hero.material_override = hero_mat
	sk_lumen.add_child(hero)
	hero.skeleton = hero.get_path_to(sk_lumen)

	sk_lumen.set_bone_pose_position(1, Vector3(-0.7, 0.0, 0.0))
	var img_l1 := await snapshot(8)
	var refl_l1 := sample_world(img_l1, Vector3(-0.4, 0.0, -0.5))
	var refl_r1 := sample_world(img_l1, Vector3(0.4, 0.0, -0.5))

	sk_lumen.set_bone_pose_position(1, Vector3(0.7, 0.0, 0.0))
	var img_l2 := await snapshot(8)
	var refl_l2 := sample_world(img_l2, Vector3(-0.4, 0.0, -0.5))
	var refl_r2 := sample_world(img_l2, Vector3(0.4, 0.0, -0.5))
	print("SKINNING lumen_refl A(L=%s R=%s) B(L=%s R=%s)" % [refl_l1, refl_r1, refl_l2, refl_r2])
	check(refl_l1.r > 0.5 and refl_l1.r > refl_r1.r * 2.0, "Lumen reflection sees off-screen skinned hero on left via dynamic BLAS")
	check(refl_r2.r > 0.5 and refl_r2.r > refl_l2.r * 2.0, "Lumen reflection tracks dynamic BLAS refit to right")

	# 3D: Path Tracer with animated skinned mesh (accumulation reset & convergence).
	mirror.hide()
	hero.position = Vector3(0.0, 0.0, 0.0)
	var pt_mesh := make_skinned_quad_mesh(0.4, 0.4, PackedInt32Array([1, 0, 0, 0]), PackedFloat32Array([1.0, 0.0, 0.0, 0.0]))
	hero.mesh = pt_mesh
	var saved_gi_mode := sky.gi_mode
	var saved_pt_accum := sky.pt_accumulate
	sky.gi_mode = YutrelEnvironment.GI_MODE_PATH_TRACING
	sky.pt_accumulate = true
	sk_lumen.set_bone_pose_position(1, Vector3(-0.6, 0.0, 0.0))
	var img_pt1 := await snapshot(6)
	var pt_l1 := sample_world(img_pt1, Vector3(-0.6, 0.0, 0.0))
	var pt_r1 := sample_world(img_pt1, Vector3(0.6, 0.0, 0.0))
	sk_lumen.set_bone_pose_position(1, Vector3(0.6, 0.0, 0.0))
	var img_pt2 := await snapshot(6)
	var pt_l2 := sample_world(img_pt2, Vector3(-0.6, 0.0, 0.0))
	var pt_r2 := sample_world(img_pt2, Vector3(0.6, 0.0, 0.0))
	sky.gi_mode = saved_gi_mode
	sky.pt_accumulate = saved_pt_accum
	print("SKINNING pathtracer A(L=%s R=%s) B(L=%s R=%s)" % [pt_l1, pt_r1, pt_l2, pt_r2])
	check(pt_l1.r > 0.5 and pt_r1.r < 0.25, "Path Tracer renders skinned mesh at Pose A")
	check(pt_r2.r > 0.5 and pt_l2.r < 0.25, "Path Tracer updates & resets accumulation on skinned bone move to Pose B")

	sk_lumen.queue_free()
	mirror.queue_free()
	await process_frame


func measure_motion(img: Image, pixel: Vector2i) -> Vector2:
	var c := img.get_pixelv(pixel).linear_to_srgb()
	return Vector2.from_angle(c.h * TAU) * c.v * 16.0


func test_skinned_motion_vectors_and_upscaler() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.show()
	sun.shadow_enabled = false
	sun.light_energy = 1.0
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	var sk := make_skeleton(2)
	view.add_child(sk)
	var mi := MeshInstance3D.new()
	mi.mesh = make_skinned_quad_mesh(0.45, 0.45, PackedInt32Array([1, 0, 0, 0]), PackedFloat32Array([1.0, 0.0, 0.0, 0.0]))
	mi.material_override = make_std_mat(Color(0.85, 0.25, 0.25))
	sk.add_child(mi)
	mi.skeleton = mi.get_path_to(sk)

	# Keep MeshInstance3D root transform 100% stationary! Move ONLY bone 1.
	view.debug_draw = Viewport.DEBUG_DRAW_MOTION_VECTORS
	sk.set_bone_pose_position(1, Vector3(-0.08, 0.0, 0.0))
	sk.force_update_all_bone_transforms()
	# First frame / settled pose -> zero motion vector.
	var img_still := await snapshot(3)
	var p0 := camera.unproject_position(Vector3(-0.08, 0.0, 0.0))
	var mv_still := measure_motion(img_still, Vector2i(p0))
	print("SKINNING mv_still=%s" % [mv_still])
	check(mv_still.length() < 0.02, "Skinned MV: stationary pose produces zero velocity")

	# Move bone 1 in a single frame (velocity ~9 px, well inside 16 px HSV debug clamp) -> exact non-zero pixel velocity!
	sk.set_bone_pose_position(1, Vector3(0.06, 0.04, 0.0))
	sk.force_update_all_bone_transforms()
	var p1 := camera.unproject_position(Vector3(0.06, 0.04, 0.0))
	var expected_mv := p0 - p1
	var img_move := await snapshot(1)
	var mv_move := measure_motion(img_move, Vector2i(p1))
	print("SKINNING mv_move=%s expected=%s" % [mv_move, expected_mv])
	check(mv_move.length() > 2.0 and mv_move.distance_to(expected_mv) < 0.15, "Skinned MV: stationary root + moving bone outputs exact per-vertex velocity")

	# Next frame paused -> returns immediately to zero!
	var img_pause := await snapshot(1)
	var mv_pause := measure_motion(img_pause, Vector2i(p1))
	print("SKINNING mv_pause=%s" % [mv_pause])
	check(mv_pause.length() < 0.02, "Skinned MV: paused pose returns to zero velocity")

	# Teleport reset -> bone moves, but instance_teleport zeroes velocity!
	sk.set_bone_pose_position(1, Vector3(-0.12, -0.05, 0.0))
	sk.force_update_all_bone_transforms()
	RenderingServer.instance_teleport(mi.get_instance())
	var p2 := camera.unproject_position(Vector3(-0.12, -0.05, 0.0))
	var img_tp := await snapshot(1)
	var mv_tp := measure_motion(img_tp, Vector2i(p2))
	print("SKINNING mv_teleport=%s" % [mv_tp])
	check(mv_tp.length() < 0.02, "Skinned MV: instance_teleport resets skinned velocity to zero")

	view.debug_draw = Viewport.DEBUG_DRAW_DISABLED

	# FSR2 temporal upscaler stability while animating.
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	sky.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_QUALITY
	for step in 8:
		var t := float(step) * 0.1
		sk.set_bone_pose_position(1, Vector3(sin(t) * 0.3, cos(t) * 0.15, 0.0))
		var img_fsr := await snapshot(1)
		check_all_finite(img_fsr, "FSR2 skinned animation step %d" % step)
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF

	sk.queue_free()
	await process_frame


func test_lifecycle_churn_skeleton_switch_and_resize() -> void:
	sky.sky_intensity = 0.15
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	sun.show()
	sun.shadow_enabled = true
	set_sun_dir(Vector3(0.2, 0.3, 0.9))

	# 5A: Rapid create/destroy churn of skinned instances (exercising deferred slot reclamation & dynamic BLAS cleanup).
	var deep := OS.get_environment("YUTREL_TEST_DEEP") == "1"
	var waves := 4 if deep else 1
	for wave in waves:
		var nodes: Array[Node3D] = []
		for k in 8:
			var sk := make_skeleton(16)
			view.add_child(sk)
			var mi := MeshInstance3D.new()
			mi.mesh = make_skinned_quad_mesh(0.18, 0.18, PackedInt32Array([k % 16, 0, 0, 0]), PackedFloat32Array([1.0, 0.0, 0.0, 0.0]))
			mi.material_override = make_std_mat(Color(0.2 + 0.1 * k, 0.5, 0.8 - 0.05 * k))
			sk.add_child(mi)
			mi.skeleton = mi.get_path_to(sk)
			sk.set_bone_pose_position(k % 16, Vector3(-1.2 + k * 0.35, -0.3 + wave * 0.2, 0.0))
			nodes.append(sk)
		await snapshot(2)
		for n in nodes:
			n.queue_free()
		await snapshot(2)

	# 5B: Runtime skeleton attach -> switch -> detach + viewport resize (odd tiny -> standard).
	var sk_a := make_skeleton(3)
	var sk_b := make_skeleton(3)
	view.add_child(sk_a)
	view.add_child(sk_b)
	sk_a.set_bone_pose_position(1, Vector3(-0.7, 0.0, 0.0))
	sk_b.set_bone_pose_position(1, Vector3(0.7, 0.0, 0.0))

	var mi := MeshInstance3D.new()
	mi.mesh = make_skinned_quad_mesh(0.32, 0.32, PackedInt32Array([1, 0, 0, 0]), PackedFloat32Array([1.0, 0.0, 0.0, 0.0]))
	mi.material_override = make_std_mat(Color(0.9, 0.3, 0.8))
	view.add_child(mi)

	# Attach sk_a
	mi.skeleton = mi.get_path_to(sk_a)
	var img_a := await snapshot(4)
	check(sample_world(img_a, Vector3(-0.7, 0.0, 0.0)).r > 0.3, "Runtime skeleton attach sk_a")

	# Switch to sk_b + resize viewport to tiny odd size then back!
	mi.skeleton = mi.get_path_to(sk_b)
	view.size = Vector2i(65, 43)
	await snapshot(2)
	view.size = SIZE
	var img_b := await snapshot(4)
	check(sample_world(img_b, Vector3(0.7, 0.0, 0.0)).r > 0.3, "Runtime skeleton switch sk_b + viewport resize")

	# Detach skeleton -> returns to rigid rest pose at origin!
	mi.skeleton = NodePath()
	var img_det := await snapshot(4)
	check(sample_world(img_det, Vector3(0.0, 0.0, 0.0)).r > 0.3 and sample_world(img_det, Vector3(0.7, 0.0, 0.0)).r < 0.1,
			"Runtime skeleton detach returns to rigid rest pose")

	mi.queue_free()
	sk_a.queue_free()
	sk_b.queue_free()
	await process_frame


func emit_deterministic_image_hash() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	sun.show()
	sun.shadow_enabled = false
	sun.light_energy = 1.0
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	var sk := make_skeleton(300)
	view.add_child(sk)
	var mi := MeshInstance3D.new()
	mi.mesh = make_skinned_quad_mesh(0.45, 0.45, PackedInt32Array([299, 0, 0, 0]), PackedFloat32Array([1.0, 0.0, 0.0, 0.0]))
	mi.material_override = make_std_mat(Color(0.3, 0.7, 0.9))
	sk.add_child(mi)
	mi.skeleton = mi.get_path_to(sk)
	sk.set_bone_pose_position(299, Vector3(0.25, 0.15, 0.0))

	var img := await snapshot(4)
	check_all_finite(img, "Deterministic hash image")
	var ctx := HashingContext.new()
	ctx.start(HashingContext.HASH_SHA256)
	ctx.update(img.get_data())
	print("SKINNING IMAGE ", ctx.finish().hex_encode())
	sk.queue_free()
	await process_frame


func test_skinned_custom0_preservation() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.hide()

	var sk := make_skeleton(3)
	view.add_child(sk)
	var arr := make_quad_arrays(0.32, 0.32, 0.0)
	arr[Mesh.ARRAY_BONES] = PackedInt32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])
	arr[Mesh.ARRAY_WEIGHTS] = PackedFloat32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])
	var c0 := PackedByteArray()
	c0.resize(32)
	for v in 4:
		c0.encode_half(v * 8 + 0, 0.25)
		c0.encode_half(v * 8 + 2, 0.75)
		c0.encode_half(v * 8 + 4, 0.50)
		c0.encode_half(v * 8 + 6, 1.0)
	arr[Mesh.ARRAY_CUSTOM0] = c0
	var mesh := ArrayMesh.new()
	mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arr, [], {}, Mesh.ARRAY_CUSTOM_RGBA_HALF << Mesh.ARRAY_FORMAT_CUSTOM0_SHIFT)

	var surf_sh := YutrelShader.new()
	surf_sh.code = """
import yutrel_material;
public struct MaterialParams { public float gain = 1.0; };
public UnlitSurface evaluate_material(SurfaceInput input, MaterialParams p) {
	UnlitSurface s = default_unlit(input);
	s.color = input.custom0.rgb * p.gain;
	return s;
}
"""
	var fwd_sh := YutrelShader.new()
	fwd_sh.code = """
// @domain(forward)
// @queue(opaque)
// @prepass(enabled=true)
// @forward(depth_test=equal, depth_write=false, blend=opaque)
import yutrel_forward;
public struct MaterialParams { public float gain = 1.0; };
public float4 evaluate_forward(ForwardInput input, MaterialParams p) {
	return float4(input.custom0.rgb * p.gain, 1.0);
}
"""
	check(surf_sh.get_last_error().is_empty() and fwd_sh.get_last_error().is_empty(), "Compile skinned custom0 test shaders")

	var mi := MeshInstance3D.new()
	mi.mesh = mesh
	var surf_mat := YutrelMaterial.new()
	surf_mat.shader = surf_sh
	mi.material_override = surf_mat
	sk.add_child(mi)
	mi.skeleton = mi.get_path_to(sk)
	var dst := Vector3(0.65, -0.2, 0.0)
	sk.set_bone_pose_position(1, dst)

	var cs := sample_world(await snapshot(4), dst)
	check(absf(cs.r - 0.25) < 0.015 and absf(cs.g - 0.75) < 0.015 and absf(cs.b - 0.50) < 0.015,
			"SkinningPass preserves ARRAY_CUSTOM0 on deformed @domain(surface) mesh: %s" % [cs])

	var fwd_mat := YutrelMaterial.new()
	fwd_mat.shader = fwd_sh
	mi.material_override = fwd_mat
	var cf := sample_world(await snapshot(4), dst)
	check(absf(cf.r - 0.25) < 0.015 and absf(cf.g - 0.75) < 0.015 and absf(cf.b - 0.50) < 0.015,
			"SkinningPass preserves ARRAY_CUSTOM0 on deformed @domain(forward) mesh: %s" % [cf])

	sk.queue_free()
	await process_frame


func run_test() -> void:
	root.disable_3d = true
	view = SubViewport.new()
	view.size = SIZE
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)

	sky = YutrelEnvironment.new()
	sky.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	sky.sky_color = Color(0.0, 0.0, 0.0)
	sky.sky_intensity = 0.0
	sky.auto_exposure_enabled = false
	sky.bloom_enabled = false
	sky.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	view.add_child(sky)

	camera = Camera3D.new()
	camera.position = Vector3(0.0, 0.0, 2.2)
	camera.fov = 60.0
	camera.current = true
	view.add_child(camera)

	sun = DirectionalLight3D.new()
	view.add_child(sun)

	sss_shader = load("res://skin_sss.slang")
	eye_shader = load("res://skin_eye.slang")
	hair_shader = load("res://skin_hair.slang")
	cloth_shader = load("res://skin_cloth.slang")
	fwd_shader = load("res://skin_forward.slang")

	await test_4weight_and_8weight_over_256_bones()
	await test_blend_shapes_and_combined()
	await test_full_pipeline_shading_shadows_lumen_forward_transparent_pt()
	await test_skinned_motion_vectors_and_upscaler()
	await test_lifecycle_churn_skeleton_switch_and_resize()
	await test_skinned_custom0_preservation()
	await emit_deterministic_image_hash()

	if failures == 0:
		print("SKINNING PASS")
	else:
		print("SKINNING FAILURES=%d" % failures)
	quit(failures)
