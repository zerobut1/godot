@tool
extends EditorPlugin


func _enter_tree() -> void:
	run.call_deferred()


func _add_skinned_mesh(scene: Node3D) -> Skeleton3D:
	var arrays := SphereMesh.new().surface_get_arrays(0)
	var count: int = arrays[Mesh.ARRAY_VERTEX].size()
	var bones := PackedInt32Array()
	var weights := PackedFloat32Array()
	bones.resize(4 * count)
	weights.resize(4 * count)
	for i in count:
		weights[4 * i] = 1.0
	arrays[Mesh.ARRAY_BONES] = bones
	arrays[Mesh.ARRAY_WEIGHTS] = weights
	var mesh := ArrayMesh.new()
	mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
	var skeleton := Skeleton3D.new()
	skeleton.add_bone("root")
	scene.add_child(skeleton)
	var actor := MeshInstance3D.new()
	actor.mesh = mesh
	actor.material_override = StandardMaterial3D.new()
	skeleton.add_child(actor)
	actor.skeleton = actor.get_path_to(skeleton)
	return skeleton


func _gi_control(inspector: EditorInspector, env: YutrelEnvironment) -> OptionButton:
	for property: EditorProperty in inspector.find_children("*", "EditorProperty", true, false):
		if property.get_edited_object() == env and property.get_edited_property() == &"gi_mode":
			for child in property.get_children():
				if child is OptionButton:
					return child
	return null


func run() -> void:
	for i in 35:
		await get_tree().process_frame
	EditorInterface.open_scene_from_path("res://editor_scene.tscn")
	EditorInterface.set_main_screen_editor("3D")
	await get_tree().process_frame
	var scene := EditorInterface.get_edited_scene_root() as Node3D
	var view := EditorInterface.get_editor_viewport_3d(0)
	var lc = Engine.get_singleton("LuisaCompute")
	if not scene or not view or not view.get_camera_3d() or not lc:
		push_error("Luisa editor viewport is unavailable")
		get_tree().quit(1)
		return

	var skeleton := _add_skinned_mesh(scene)
	var env := scene.get_node("Environment") as YutrelEnvironment
	# Hide grid and edit gizmos while retaining the viewport and tool layers.
	var camera := view.get_camera_3d()
	camera.cull_mask &= ~((1 << 25) | (1 << 26))
	EditorInterface.get_selection().clear()
	EditorInterface.get_selection().add_node(env)
	EditorInterface.edit_node(env)
	await get_tree().process_frame
	var inspector := EditorInterface.get_inspector()
	inspector.expand_all_folding()
	await get_tree().process_frame
	var control := _gi_control(inspector, env)
	if not control or env.gi_mode != YutrelEnvironment.GI_MODE_LUMEN or lc.is_initialized():
		push_error("Expected the Lumen Inspector before the first Luisa dispatch")
		get_tree().quit(1)
		return

	inspector.ensure_control_visible(control)
	var popup := control.get_popup()
	# The unified runner uses --single-window. Exercise a separate swapchain
	# for this popup on display servers that support native subwindows.
	popup.force_native = DisplayServer.has_feature(DisplayServer.FEATURE_SUBWINDOWS)
	control.show_popup()
	RenderingServer.force_draw()
	await get_tree().process_frame
	var index := -1
	for i in control.item_count:
		if control.get_item_metadata(i) == YutrelEnvironment.GI_MODE_PATH_TRACING:
			index = i
			break
	if index < 0 or not popup.visible or (popup.force_native and popup.is_embedded()):
		push_error("GI mode popup did not open with Path Tracing available")
		get_tree().quit(1)
		return
	# Match PopupMenu::activate_item and let the Inspector apply the edit.
	popup.hide()
	popup.id_pressed.emit(popup.get_item_id(index))
	popup.index_pressed.emit(index)
	# Reuse the first frame's fence before validating initialization.
	for i in range(RenderingServer.get_rendering_device().get_frame_delay() + 1):
		RenderingServer.force_draw()
		await get_tree().process_frame
	if env.gi_mode != YutrelEnvironment.GI_MODE_PATH_TRACING or not lc.is_initialized():
		push_error("Inspector GI change did not start the Luisa path tracer")
		get_tree().quit(1)
		return
	# Drive continuous skinned-mesh motion across the 128-frame periodic full
	# TLAS rebuild boundary while interactive path tracing + HZB compute run.
	for i in range(132):
		skeleton.set_bone_pose_rotation(0, Quaternion(Vector3.UP, float(i + 1) * 0.05))
		RenderingServer.force_draw()
		await get_tree().process_frame
	print("LUISA_COMPUTE EDITOR PASS")
	get_tree().quit(0)
