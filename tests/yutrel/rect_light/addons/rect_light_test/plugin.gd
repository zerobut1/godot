@tool
extends EditorPlugin

var failures := 0


func _enter_tree() -> void:
	run.call_deferred()


func check(condition: bool, message: String) -> void:
	if not condition:
		failures += 1
		push_error(message)


func find_menu(node: Node) -> MenuButton:
	if node is MenuButton and node.text == "Yutrel":
		return node
	for child in node.get_children(true):
		var menu := find_menu(child)
		if menu:
			return menu
	return null


func capture(view: Viewport) -> Image:
	for i in 3:
		await get_tree().process_frame
		RenderingServer.force_draw()
	return view.get_texture().get_image()


func run() -> void:
	for i in 35:
		await get_tree().process_frame
	EditorInterface.open_scene_from_path("res://editor_scene.tscn")
	EditorInterface.set_main_screen_editor("3D")
	await get_tree().process_frame
	var scene := EditorInterface.get_edited_scene_root()
	var view := EditorInterface.get_editor_viewport_3d()
	var menu := find_menu(view.get_parent().get_parent())
	if not menu or not scene:
		push_error("Area light editor viewport unavailable")
		get_tree().quit(1)
		return

	# Adding a hidden sun switches off the editor's preview sunlight.
	var hidden_sun := DirectionalLight3D.new()
	hidden_sun.hide()
	scene.add_child(hidden_sun)
	EditorInterface.get_selection().clear()
	var camera := view.get_camera_3d()
	camera.cull_mask = (1 << 20) - 1
	var rig: Node3D = scene.get_node("Rig")
	rig.global_transform = Transform3D(camera.global_basis, camera.global_position - camera.global_basis.z * 4)
	var center := Vector2i(camera.unproject_position(rig.global_position))
	var wall: MeshInstance3D = rig.get_node("Receiver")
	var light: AreaLight3D = rig.get_node("Area")
	var sky: YutrelEnvironment = scene.get_node("Environment")
	var saved_gi_mode := sky.gi_mode
	var direct := await capture(view)
	var white := direct.get_pixelv(center)
	check(white.r > 0.2 and absf(white.r - white.b) < 0.01, "Editor sees the white rectangle")
	light.shadow_enabled = true
	check(absf((await capture(view)).get_pixelv(center).r - white.r) < 0.005,
			"Unoccluded soft shadows preserve direct illumination")
	var image := Image.create_empty(64, 64, false, Image.FORMAT_RGBA8)
	image.fill(Color.RED)
	var tex := ImageTexture.create_from_image(image)
	light.area_texture = tex
	var red := await capture(view)
	check(red.get_pixelv(center).r > 0.2 and red.get_pixelv(center).b < 0.01, "Editor sees the new atlas tile")
	sky.pt_accumulate = true
	sky.gi_mode = YutrelEnvironment.GI_MODE_PATH_TRACING
	var traced := (await capture(view)).get_pixelv(center)
	check(traced.r > 0.2 and traced.b < 0.01, "Reference path tracer samples the same atlas")
	light.area_texture = null
	sky.gi_mode = saved_gi_mode
	menu.get_popup().id_pressed.emit(YutrelEnvironment.DEBUG_VIEW_FINAL)
	check(absf((await capture(view)).get_pixelv(center).b - white.b) < 0.01, "Removing the texture restores white")
	var digest := HashingContext.new()
	digest.start(HashingContext.HASH_SHA256)
	digest.update(direct.get_data())
	digest.update(red.get_data())
	print("RECT_LIGHT IMAGE ", digest.finish().hex_encode())
	print("RECT_LIGHT EDITOR PASS" if failures == 0 else "RECT_LIGHT EDITOR FAIL")
	get_tree().quit(failures)
