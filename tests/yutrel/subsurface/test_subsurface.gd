extends SceneTree

# Partial 8x8 tiles exercise the classify/dispatch bounds on both axes.
const SIZE := Vector2i(162, 101)
const EDGE := 81
var view: SubViewport
var camera: Camera3D
var sky: YutrelEnvironment
var sun: DirectionalLight3D
var profile := YutrelSubsurfaceProfile.new()
var material := YutrelMaterial.new()
var failures := 0
var material_changes := 0


func _initialize() -> void:
	run_test.call_deferred()


func check(ok: bool, message: String) -> void:
	if not ok:
		failures += 1
		push_error(message)


func snapshot(frames := 3) -> Image:
	for i in frames:
		await process_frame
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func rgb_error(c: Color) -> float:
	return maxf(absf(c.r), maxf(absf(c.g), absf(c.b)))


func image_error(a: Image, b: Image) -> float:
	var error := 0.0
	for y in SIZE.y:
		for x in SIZE.x:
			error = maxf(error, rgb_error(a.get_pixel(x, y) - b.get_pixel(x, y)))
	return error


func column(image: Image, x: int) -> Color:
	var total := Color(0, 0, 0, 0)
	for y in range(16, SIZE.y - 16):
		total += image.get_pixel(x, y)
	return total / float(SIZE.y - 32)


func test_resource() -> void:
	var other := YutrelSubsurfaceProfile.new()
	check(other.transmission_tint == Color.WHITE, "Default transmission has no extra spectral filter")
	var id := other.get_profile_id()
	check(id > 0 and id <= 255 and id != profile.get_profile_id(), "Profiles have distinct 8-bit IDs")
	other = null
	other = YutrelSubsurfaceProfile.new()
	check(other.get_profile_id() == id, "Release recycles a profile slot")
	material.changed.connect(func(): material_changes += 1)
	material.subsurface_profile = profile
	check(material.subsurface_profile == profile, "Material retains the shared profile")
	var before := material_changes
	profile.mean_free_path_distance = 6.0
	profile.transmission_strength = 0.7
	check(is_equal_approx(profile.mean_free_path_distance, 6.0) and
			is_equal_approx(profile.transmission_strength, 0.7) and material_changes == before + 2,
			"Profile edits notify the material")
	material.subsurface_profile = other
	before = material_changes
	profile.transmission_tint = Color.RED
	check(material_changes == before, "Replacing a profile disconnects the old resource")
	material.subsurface_profile = profile
	var path := "user://skin_profile.tres"
	check(ResourceSaver.save(profile, path) == OK, "Save profile as a reusable resource")
	var saved := ResourceLoader.load(path, "YutrelSubsurfaceProfile", ResourceLoader.CACHE_MODE_IGNORE) as YutrelSubsurfaceProfile
	check(saved != null and saved.mean_free_path_color.is_equal_approx(profile.mean_free_path_color)
			and saved.mean_free_path_distance == profile.mean_free_path_distance
			and saved.transmission_tint == Color.RED and is_equal_approx(saved.transmission_strength, 0.7)
			and saved.get_profile_id() != profile.get_profile_id(), "Reloaded profile preserves parameters and receives its own live slot")
	profile.transmission_strength = 0.0
	profile.transmission_tint = Color.WHITE


func test_uniform() -> void:
	material.set_shader_parameter("surface_mode", 0)
	var reference := await snapshot()
	check(reference.get_format() in [Image.FORMAT_RGBH, Image.FORMAT_RGBAH, Image.FORMAT_RGBF, Image.FORMAT_RGBAF],
			"Readback preserves linear HDR")
	var center := reference.get_pixelv(SIZE / 2)
	check(center.b > 0.05, "Reference plane receives direct light")
	material.set_shader_parameter("surface_mode", 1)
	for opacity: float in [0.0, 0.25, 1.0]:
		material.set_shader_parameter("opacity", opacity)
		var flat := await snapshot()
		var error := image_error(reference, flat)
		var gain := column(flat, EDGE).get_luminance() / center.get_luminance()
		print("SUBSURFACE uniform opacity=%s max_rgb_error=%.7f gain=%.6f" % [opacity, error, gain])
		check(error < 0.001 and absf(gain - 1.0) < 0.002, "Flat plane matches StandardSurface at opacity %s" % opacity)
	profile.scatter_tint = Color(0.5, 1, 1)
	check(image_error(reference, await snapshot()) < 0.001, "Scatter tint preserves uniform diffuse radiance")
	material.subsurface_profile = null
	check(image_error(reference, await snapshot()) < 0.001, "Unbound materials use immutable white-tinted skin slot zero")
	material.subsurface_profile = profile
	profile.scatter_tint = Color.WHITE


func test_searchlight_width() -> void:
	# At 1 mm/pixel the area under the normalized dark-side step response
	# is E[max(X, 0)] = E[r]/pi = (0.25*d + 0.75*3*d)/pi, in mm.
	camera.size = SIZE.y * 0.001
	sun.look_at_from_position(Vector3.RIGHT, Vector3.ZERO, Vector3.UP)
	profile.mean_free_path_distance = 1.2
	profile.mean_free_path_color = Color(1.0, 0.57, 0.467)
	material.set_shader_parameter("albedo", Vector3(0.72, 0.37, 0.25))
	material.set_shader_parameter("grazing_step", true)
	material.set_shader_parameter("opacity", 0.0)
	var lit := column(await snapshot(), EDGE + 3)
	check(lit.b > 0.005, "Tangent light resolves the lit side of the step")
	for opacity: float in [0.5, 1.0]:
		material.set_shader_parameter("opacity", opacity)
		var step := await snapshot()
		var area := Color(0, 0, 0, 0)
		for x in EDGE:
			area += column(step, x)
		var d_mm := Vector3(area.r / lit.r, area.g / lit.g, area.b / lit.b) * (PI / 2.5)
		print("SUBSURFACE SearchLight opacity=%s inferred_d_mm=%s" % [opacity, d_mm])
		# SearchLight gives (2.07, 0.976, 0.633) before GBuffer quantization.
		# Allow 20% for the finite 24-tap disk, pixel grid and truncated tail.
		check(absf(d_mm.x / opacity - 2.07) < 0.41 and absf(d_mm.y / opacity - 0.976) < 0.195,
				"The DMFP and opacity set the physical diffusion length")
		if opacity == 1.0:
			var edge := column(step, EDGE - 3)
			var red := edge.r / lit.r
			var green := edge.g / lit.g
			print("SUBSURFACE normalized step at 2.5 mm red=%.5f green=%.5f" % [red, green])
			check(red > 0.14 and red < 0.26 and red > 1.5 * green and red < 2.6 * green
					and absf(d_mm.z - 0.633) < 0.127, "Terminator is warm without saturated red spill")

	# Match the radius using the profile scale, isolating the near-cutoff opacity blend.
	var low_opacity := 38.0 / 255.0
	material.set_shader_parameter("opacity", low_opacity)
	var fading := column(await snapshot(), EDGE - 1)
	material.set_shader_parameter("opacity", 1.0)
	profile.world_unit_scale = low_opacity
	var scaled := column(await snapshot(), EDGE - 1)
	check(scaled.r > 0.001 and absf(fading.r / scaled.r - (low_opacity - 0.1) * 10.0) < 0.01,
			"Opacity fades the scattered delta near the cutoff at equal physical radii")
	profile.world_unit_scale = 1.0
	profile.mean_free_path_color = Color(0.0, 0.57, 0.467)
	var zero_red := column(await snapshot(), EDGE - 1)
	check(absf(zero_red.r) < 0.0001 and zero_red.g > 0.001, "Zero red DMFP leaves that channel sharp")
	profile.mean_free_path_color = Color(1.0, 0.57, 0.467)
	camera.size = 0.5
	sun.transform = Transform3D.IDENTITY
	profile.mean_free_path_distance = 6.0
	material.set_shader_parameter("grazing_step", false)
	material.set_shader_parameter("albedo", Vector3(0.5, 0.4, 0.3))


func test_terminator() -> void:
	material.set_shader_parameter("light_step", true)
	material.set_shader_parameter("opacity", 0.0)
	var hard := await snapshot()
	material.set_shader_parameter("opacity", 1.0)
	var scattered := await snapshot()
	var dark := column(hard, EDGE - 3)
	var lit := column(hard, EDGE + 3)
	var bleed := column(scattered, EDGE - 3)
	print("SUBSURFACE step dark=%s lit=%s scatter=%s" % [dark, lit, bleed])
	check(rgb_error(dark) < 0.0001 and lit.b > 0.05, "Unscattered lighting has a sharp terminator")
	check(bleed.r > 0.01 and bleed.r / lit.r > 1.5 * bleed.g / lit.g and bleed.g > bleed.b,
			"Longer red mean free path carries warm light across the terminator")
	check(scattered.get_data() == (await snapshot()).get_data(), "Disabled upscaling produces deterministic taps")
	profile.scatter_tint = Color(0.5, 1, 1)
	var tinted := column(await snapshot(), EDGE - 3)
	check(absf(tinted.r - bleed.r * profile.scatter_tint.srgb_to_linear().r) < 0.001
			and absf(tinted.g - bleed.g) < 0.001, "Scatter tint blends only the diffused delta in linear space")
	profile.scatter_tint = Color.BLACK
	check(image_error(hard, await snapshot()) < 0.001, "Black scatter tint restores unblurred lighting")
	profile.scatter_tint = Color.WHITE
	# Keep identical screen coverage and profile IDs, but pull the dark half forward
	# by 60 cm. Only the reconstructed 3D distance distinguishes the two surfaces.
	var foreground := MeshInstance3D.new()
	var half_plane := QuadMesh.new()
	half_plane.size = Vector2(1, 3)
	foreground.mesh = half_plane
	foreground.material_override = material
	foreground.position = Vector3(-0.5, 0.0, 0.6)
	view.add_child(foreground)
	var separated := column(await snapshot(), EDGE - 3)
	check(separated.r < 0.05 * bleed.r, "Depth separation suppresses transport across overlapping SSS surfaces")
	foreground.free()
	# On either side of an SSS/standard boundary, a homogeneous receiver preserves its radiance.
	for mode in [2, 3]:
		material.set_shader_parameter("surface_mode", mode)
		check(image_error(hard, await snapshot()) < 0.001, "No bleed or edge darkening at material boundary %d" % mode)
	material.set_shader_parameter("surface_mode", 1)

	# Isolate both GGX lobes with zero diffuse albedo, then compare their profile with the
	# highlight measured by subtracting diffuse-only from the fully scattered frame.
	material.set_shader_parameter("highlight", 0.5)
	material.set_shader_parameter("albedo", Vector3.ZERO)
	var primary := await snapshot()
	material.set_shader_parameter("lobe_weight", 1.0)
	var secondary := await snapshot()
	material.set_shader_parameter("opacity", 0.0)
	check(image_error(primary, await snapshot()) < 0.001, "Zero opacity restores the primary GGX lobe")
	material.set_shader_parameter("opacity", 1.0)
	material.set_shader_parameter("lobe_weight", 0.4)
	var spec := await snapshot()
	var peak := column(spec, EDGE + 2)
	var a := column(primary, EDGE + 2)
	var b := column(secondary, EDGE + 2)
	check(a.r > b.r + 0.05 and rgb_error(peak - a.lerp(b, 0.4)) < 0.005,
			"Dual-lobe GGX interpolates distinct primary and secondary responses")
	material.set_shader_parameter("albedo", Vector3(0.5, 0.4, 0.3))
	var combined := await snapshot()
	var outside_error := 0.0
	for y in SIZE.y:
		for x in range(EDGE + 24, SIZE.x):
			var response := combined.get_pixel(x, y) - scattered.get_pixel(x, y)
			outside_error = maxf(outside_error, rgb_error(response - spec.get_pixel(x, y)))
	var stripe_diff_loss := column(scattered, EDGE + 2).r - (column(combined, EDGE + 2).r - peak.r)
	print("SUBSURFACE separated highlight peak=%s outside_error=%.7f stripe_energy_preservation=%.7f" % [peak, outside_error, stripe_diff_loss])
	# A dielectric F0 of 0.04 bounds the diffuse energy removed inside the highlight.
	check(outside_error < 0.003 and stripe_diff_loss > 0.005 * lit.r and stripe_diff_loss < 0.045 * lit.r
			and rgb_error(column(spec, EDGE - 1)) < 0.0001,
			"Scattering preserves the sharp specular stripe with direct diffuse energy preservation")

	# Different SSS profile IDs across the terminator must not bleed into each other (P1 #12).
	var profile_b := YutrelSubsurfaceProfile.new()
	profile_b.mean_free_path_distance = 6.0
	profile_b.scatter_tint = Color.WHITE
	material.set_shader_parameter("highlight", 0.0)
	material.set_shader_parameter("lobe_weight", 0.0)
	material.set_shader_parameter("alt_profile_id", profile_b.get_profile_id())
	material.set_shader_parameter("split_profile_test", true)
	var cross_profile_bleed := column(await snapshot(), EDGE - 3)
	print("SUBSURFACE cross_profile_isolation bleed=%s" % [cross_profile_bleed])
	check(rgb_error(cross_profile_bleed) < 0.0001, "Burley SSS isolates distinct Skin subsurface profile IDs")
	material.set_shader_parameter("split_profile_test", false)


func test_lighting_paths() -> void:
	material.set_shader_parameter("light_step", false)
	sun.hide()
	sky.sky_color = Color.WHITE
	sky.sky_intensity = 0.5
	var indirect := await snapshot()
	check(column(indirect, EDGE).b > 0.1, "IBL lights the split receiver")

	# Equal primary & secondary lobe roughness must be invariant to dual_lobe_weight (P1 #10).
	material.set_shader_parameter("highlight", 0.5)
	material.set_shader_parameter("secondary_roughness", 0.38)
	material.set_shader_parameter("lobe_weight", 0.0)
	var eq_w0 := column(await snapshot(), EDGE + 2)
	material.set_shader_parameter("lobe_weight", 1.0)
	var eq_w1 := column(await snapshot(), EDGE + 2)
	print("SUBSURFACE dual_lobe_equal_roughness ibl w0=%s w1=%s diff=%.7f" % [eq_w0, eq_w1, rgb_error(eq_w0 - eq_w1)])
	check(rgb_error(eq_w0 - eq_w1) < 0.0005, "Equal-roughness dual-lobe IBL is invariant to lobe_weight")
	material.set_shader_parameter("secondary_roughness", 0.75)
	material.set_shader_parameter("lobe_weight", 0.0)
	material.set_shader_parameter("highlight", 0.0)
	sky.sky_intensity = 0.0
	var local := OmniLight3D.new()
	local.position = Vector3(0.12, 0.0, 0.3)
	local.omni_range = 3.0
	view.add_child(local)
	check(column(await snapshot(), EDGE).b > 0.01, "Local raster light reaches the split receiver")
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	local.shadow_enabled = true
	check(column(await snapshot(), EDGE).b > 0.01, "RT-shadowed local light reaches the split receiver")
	local.free()
	sky.sky_intensity = 1.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var lumen := column(await snapshot(16), EDGE)
	check(is_finite(lumen.r) and lumen.b > 0.01, "Lumen composite lights the split receiver")
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.sky_intensity = 0.0
	sun.show()
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.fov = 27
	material.set_shader_parameter("light_step", true)
	check(column(await snapshot(), EDGE - 3).r > 0.005, "Perspective camera preserves physical scattering")
	sky.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_NATIVE_AA
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	var temporal := column(await snapshot(12), EDGE - 3)
	check(is_finite(temporal.r) and temporal.r > 0.005, "FSR2 Native AA resolves the scattered terminator")


func test_transmission(plane: MeshInstance3D) -> void:
	plane.hide()
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.sky_intensity = 0.0
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 0.5
	camera.far = 3.0 # Preserve sub-millimeter depth precision for the thin slabs.
	camera.position = Vector3(0.0, 0.0, 1.0)
	camera.rotation = Vector3.ZERO
	material.set_shader_parameter("light_step", false)
	material.set_shader_parameter("surface_mode", 1)
	material.set_shader_parameter("opacity", 1.0)
	material.set_shader_parameter("highlight", 0.0)
	material.set_shader_parameter("lobe_weight", 0.0)
	profile.mean_free_path_color = Color(1.0, 0.57, 0.467, 1.0)
	profile.mean_free_path_distance = 1.2
	profile.world_unit_scale = 1.0
	profile.scatter_tint = Color.WHITE
	profile.transmission_tint = Color.WHITE

	var slab := MeshInstance3D.new()
	var slab_mesh := BoxMesh.new()
	slab_mesh.size = Vector3(0.6, 0.6, 0.008)
	slab.mesh = slab_mesh
	slab.material_override = material
	view.add_child(slab)

	var blocker := MeshInstance3D.new()
	var wall_mesh := BoxMesh.new()
	wall_mesh.size = Vector3(2.0, 2.0, 0.05)
	blocker.mesh = wall_mesh
	var wall_mat := YutrelMaterial.new()
	wall_mat.set_shader_parameter("base_color", Color(0.2, 0.2, 0.2, 1.0))
	blocker.material_override = wall_mat
	blocker.position = Vector3(0.0, 0.0, -0.2)
	blocker.hide()
	view.add_child(blocker)

	# 1. Front-lit slab: transmission_strength=1.0 must match 0.0 (no front double-counting).
	sun.show()
	sun.shadow_enabled = false
	sun.light_energy = 2.0
	sun.look_at_from_position(Vector3(0.0, 0.0, 1.0), Vector3.ZERO, Vector3.UP)
	profile.transmission_strength = 0.0
	var front_off := (await snapshot()).get_pixelv(SIZE / 2)
	profile.transmission_strength = 1.0
	var front_on := (await snapshot()).get_pixelv(SIZE / 2)
	print("SUBSURFACE transmission front_diff=%.6f" % rgb_error(front_on - front_off))
	check(rgb_error(front_on - front_off) < 0.0005, "Front-lit skin has zero backlit transmission leak")

	# An opaque caster 1.5 mm from the front face lies inside the old 2 mm ray minimum.
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	sun.shadow_enabled = true
	wall_mesh.size.z = 0.0005
	blocker.position.z = 0.00575
	blocker.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_SHADOWS_ONLY
	blocker.show()
	check(rgb_error((await snapshot()).get_pixelv(SIZE / 2)) < 0.0005, "RT visibility retains a close front blocker")
	blocker.hide()
	blocker.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON
	wall_mesh.size.z = 0.05
	blocker.position.z = -0.2
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM

	# 2. Backlit 8mm slab: strength=0 is dark; strength=1 transmits warm red glow.
	sun.look_at_from_position(Vector3(0.0, 0.0, -1.0), Vector3.ZERO, Vector3.UP)
	sun.shadow_enabled = true
	profile.transmission_strength = 0.0
	var back_off := (await snapshot()).get_pixelv(SIZE / 2)
	profile.transmission_strength = 1.0
	var back_8mm := (await snapshot()).get_pixelv(SIZE / 2)
	print("SUBSURFACE transmission back_off=%s back_8mm=%s" % [back_off, back_8mm])
	check(rgb_error(back_off) < 0.0005, "transmission_strength=0 disables backlit glow")
	check(back_8mm.r > 0.015 and back_8mm.r > back_8mm.g * 2.5 and back_8mm.g > back_8mm.b * 1.5,
			"Backlit 8mm slab transmits warm red-dominant Burley glow")

	# Both paths must include albedo once, so it divides out of the back/front ratio.
	# The forward phase relative to 1/pi is (1+g)/(4*(1-g)^2) with g=0.35.
	slab_mesh.size = Vector3(0.6, 0.6, 0.002)
	var back_2mm := (await snapshot()).get_pixelv(SIZE / 2)
	var dmfp_mm := profile.mean_free_path_color.srgb_to_linear() * 12.0
	var albedo := Vector3(0.5, 0.4, 0.3)
	for channel: int in 3:
		var d := float(dmfp_mm[channel]) / (3.5 + 100.0 * pow(albedo[channel] - 0.33, 4.0))
		var e := exp(-2.0 / (3.0 * d))
		var predicted := float(front_on[channel]) * (1.35 / (4.0 * 0.65 * 0.65)) * 0.25 * (e * e * e + 3.0 * e)
		check(absf(float(back_2mm[channel]) - predicted) < 0.05 * predicted, "2mm neutral Burley transmission channel %d" % channel)
	profile.transmission_tint = Color(1.0, 0.32, 0.2)
	var tinted := (await snapshot()).get_pixelv(SIZE / 2)
	check(rgb_error(tinted - back_2mm * profile.transmission_tint.srgb_to_linear()) < 0.001,
			"An authored transmission tint is applied exactly once")
	profile.transmission_tint = Color.WHITE
	slab_mesh.size = Vector3(0.6, 0.6, 0.0005)
	var thin := (await snapshot()).get_pixelv(SIZE / 2)
	print("SUBSURFACE transmission back_0.5mm=%s back_2mm=%s tinted=%s" % [thin, back_2mm, tinted])
	check(thin.g > back_2mm.g and back_2mm.g > back_8mm.g, "A 0.5mm closed slab survives the entry bias")

	# 3. Thickness attenuation (24mm vs 8mm) & thick 150mm skull rejection.
	slab_mesh.size = Vector3(0.6, 0.6, 0.024)
	var back_24mm := (await snapshot()).get_pixelv(SIZE / 2)
	slab_mesh.size = Vector3(0.6, 0.6, 0.15)
	var back_150mm := (await snapshot()).get_pixelv(SIZE / 2)
	print("SUBSURFACE transmission back_24mm=%s back_150mm=%s" % [back_24mm, back_150mm])
	check(back_8mm.r > back_24mm.r * 2.5 and back_24mm.r > 0.001,
			"Thicker 24mm slab attenuates transmission exponentially")
	check(back_24mm.r / maxf(back_24mm.g, 1e-5) > back_8mm.r / maxf(back_8mm.g, 1e-5),
			"Thicker slab shifts transmission further toward red")
	check(rgb_error(back_150mm) < 0.0005, "Thick 150mm object rejects transmission with zero light leak")

	# An open sheet cannot use a nearby, unrelated front face as its exit.
	slab.hide()
	plane.show()
	blocker.position.z = -0.027
	blocker.show()
	sun.shadow_enabled = false
	check(rgb_error((await snapshot()).get_pixelv(SIZE / 2)) < 0.0005, "Open sheet rejects a false exit 2mm behind it")
	blocker.mesh = plane.mesh
	blocker.rotation.y = PI
	blocker.position.z = -0.002
	check(rgb_error((await snapshot()).get_pixelv(SIZE / 2)) < 0.0005, "Another mesh's back face cannot close an open sheet")
	blocker.rotation.y = 0.0
	blocker.mesh = wall_mesh
	sun.shadow_enabled = true
	blocker.position.z = -0.2
	plane.hide()
	slab.show()

	# 4. External shadow blocker behind 8mm slab extinguishes directional backlit glow,
	# and directional shadow_opacity=0.0 lets light pass cleanly (P1 #11).
	slab_mesh.size = Vector3(0.6, 0.6, 0.008)
	blocker.show()
	sun.shadow_opacity = 1.0
	var sun_blocked := (await snapshot()).get_pixelv(SIZE / 2)
	sun.shadow_opacity = 0.0
	var sun_zero_opacity := (await snapshot()).get_pixelv(SIZE / 2)
	sun.shadow_opacity = 1.0
	print("SUBSURFACE transmission sun_blocked=%s sun_zero_opacity=%s" % [sun_blocked, sun_zero_opacity])
	check(rgb_error(sun_blocked) < 0.0005, "Opaque blocker behind thin slab shadows directional transmission")
	check(rgb_error(sun_zero_opacity - back_8mm) < 0.0005, "Directional shadow_opacity=0 passes through blocker")
	wall_mesh.size.z = 0.0005
	blocker.position.z = -0.0045
	check(rgb_error((await snapshot()).get_pixelv(SIZE / 2)) < 0.0005, "Exit bias preserves a blocker 0.25mm behind the slab")
	wall_mesh.size.z = 0.05
	blocker.position.z = -0.2

	# 4b. Oblique backlit slab (mu = 0.5 -> 2x true ray thickness = 16mm vs 8mm perpendicular, P0 #2).
	blocker.hide()
	sun.look_at_from_position(Vector3(0.8660254, 0.0, -0.5), Vector3.ZERO, Vector3.UP)
	var back_oblique := (await snapshot()).get_pixelv(SIZE / 2)
	print("SUBSURFACE transmission back_oblique_60deg=%s (vs perp_8mm=%s)" % [back_oblique, back_8mm])
	check(back_oblique.r > 0.001 and back_oblique.r < back_8mm.r * 0.25,
			"Oblique backlit ray measures true path thickness h/mu along L")

	# 5. Local SpotLight3D backlit transmission and blocker occlusion.
	sun.hide()
	blocker.hide()
	var spot := SpotLight3D.new()
	spot.light_energy = 6.0
	spot.spot_range = 6.0
	spot.spot_angle = 45.0
	spot.shadow_enabled = true
	view.add_child(spot)
	spot.look_at_from_position(Vector3(0.0, 0.0, -1.2), Vector3.ZERO, Vector3.UP)
	var spot_open := (await snapshot()).get_pixelv(SIZE / 2)
	blocker.show()
	var spot_blocked := (await snapshot()).get_pixelv(SIZE / 2)
	print("SUBSURFACE transmission spot_open=%s spot_blocked=%s" % [spot_open, spot_blocked])
	check(spot_open.r > 0.02 and spot_open.r > spot_open.g * 2.5,
			"Local SpotLight3D drives backlit subsurface transmission")
	check(rgb_error(spot_blocked) < 0.0005,
			"Opaque blocker behind thin slab shadows local SpotLight3D transmission")

	spot.free()
	blocker.free()
	slab.free()
	plane.show()


func test_builtin_subsurface_preset(plane: MeshInstance3D) -> void:
	plane.hide()
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.sky_intensity = 0.0
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 0.5
	camera.far = 3.0
	camera.position = Vector3(0.0, 0.0, 1.0)
	camera.rotation = Vector3.ZERO

	var sss_profile := YutrelSubsurfaceProfile.new()
	sss_profile.mean_free_path_color = Color(1.0, 0.35, 0.25, 1.0)
	sss_profile.mean_free_path_distance = 1.2
	sss_profile.world_unit_scale = 1.0
	sss_profile.transmission_strength = 1.0

	var sss_mat := YutrelMaterial.new()
	sss_mat.shader_type = YutrelMaterial.SHADER_SUBSURFACE
	sss_mat.subsurface_profile = sss_profile
	sss_mat.set_shader_parameter("base_color", Color(0.95, 0.80, 0.72, 1.0))
	sss_mat.set_shader_parameter("subsurface_opacity", 1.0)

	var slab := MeshInstance3D.new()
	var slab_mesh := BoxMesh.new()
	slab_mesh.size = Vector3(0.6, 0.6, 0.008)
	slab.mesh = slab_mesh
	slab.material_override = sss_mat
	view.add_child(slab)

	sun.show()
	sun.light_energy = 3.0
	sun.shadow_enabled = true
	sun.look_at_from_position(Vector3(0.0, 0.0, -1.0), Vector3.ZERO, Vector3.UP)
	var backlit_on := (await snapshot(4)).get_pixelv(SIZE / 2)
	sss_mat.set_shader_parameter("subsurface_opacity", 0.0)
	var backlit_off := (await snapshot(4)).get_pixelv(SIZE / 2)
	print("SUBSURFACE builtin_preset on=%s off=%s" % [backlit_on, backlit_off])
	check(backlit_on.r > 0.02 and backlit_on.r > backlit_on.b * 1.5 and backlit_off.r < 0.002,
			"Built-in SHADER_SUBSURFACE preset binds YutrelSubsurfaceProfile and evaluates transmission")
	slab.free()


func run_test() -> void:
	test_resource()
	root.disable_3d = true
	view = SubViewport.new()
	view.size = SIZE
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)
	camera = Camera3D.new()
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 0.5
	camera.position.z = 1.0
	view.add_child(camera)
	camera.make_current()
	sky = YutrelEnvironment.new()
	sky.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	sky.output_debanding_enabled = false
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sky.rtao_enabled = false
	sky.rt_reflection_enabled = false
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	view.add_child(sky)
	sun = DirectionalLight3D.new()
	view.add_child(sun)
	material.shader = load("res://skin.slang")
	check(material.shader != null and material.shader.get_last_error().is_empty(), "Compile procedural skin shader")
	var plane := MeshInstance3D.new()
	var quad := QuadMesh.new()
	quad.size = Vector2(3, 3)
	plane.mesh = quad
	plane.material_override = material
	view.add_child(plane)
	await test_uniform()
	await test_searchlight_width()
	await test_terminator()
	await test_lighting_paths()
	await test_transmission(plane)
	await test_builtin_subsurface_preset(plane)
	print("SUBSURFACE RUNTIME PASS" if failures == 0 else "SUBSURFACE RUNTIME FAIL")
	quit(failures)
