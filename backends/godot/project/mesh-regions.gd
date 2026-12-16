# Mesh regions (spec format §37) through IpropAsset on the shared
# binding-mesh fixture: the contract, pinned pixels through two half-image
# quads, and the argument errors.
#
# Usage (headless):
#   godot --headless --path . --script res://mesh-regions.gd -- <binding-fixtures-dir>
extends SceneTree

const CANVAS := [0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1]

var failures := 0

func demand(condition: bool, message: String) -> void:
	if not condition:
		printerr("FAIL ", message)
		failures += 1

# Two triangles over global u in [x0, x1].
func quad(x0: float, x1: float) -> Array:
	return [x0, 0, x1, 0, x1, 1, x0, 0, x1, 1, x0, 1]

func host_mesh(right_from: float) -> Dictionary:
	var indices := PackedInt32Array()
	for i in 12:
		indices.append(i)
	return {
		"indices": indices,
		"uvs": PackedFloat32Array(quad(0.0, 0.5) + quad(right_from, right_from + 0.5)),
		"regions": [
			{"name": "left", "triangles": PackedInt32Array([0, 1]), "uvs": PackedFloat32Array(CANVAS)},
			{"name": "right", "triangles": PackedInt32Array([2, 3]), "uvs": PackedFloat32Array(CANVAS)},
		],
	}

func refused(asset: IpropAsset, mesh: Dictionary, text: String) -> void:
	asset.mesh = mesh
	demand(asset.generate(0) == null, "generation fails: " + text)
	var error: Dictionary = asset.last_error
	demand(error.get("status") == 4 and error.get("reason") == 4000 and error.get("stage") == 3, "an argument error: " + text)
	demand(String(error.get("message", "")).contains(text), "the message holds '" + text + "'")

func _init() -> void:
	var args := OS.get_cmdline_user_args()
	if args.size() != 1:
		printerr("usage: godot --headless --script mesh-regions.gd -- <binding-fixtures-dir>")
		quit(2)
		return
	var fixtures: String = args[0]
	var asset := IpropAsset.new()
	demand(asset.load_file(fixtures.path_join("binding-mesh.iprop")) == OK, "load binding-mesh")
	demand(asset.mesh_contract == {
		"regions": [{"name": "left", "optional": false}, {"name": "right", "optional": true}],
		"draws": [{"region": 0, "width": 0, "height": 0}, {"region": 1, "width": 2, "height": 2}],
	}, "the contract")
	var plain := IpropAsset.new()
	demand(plain.load_file(fixtures.path_join("bindings.iprop")) == OK, "load bindings")
	demand(plain.mesh_contract.is_empty(), "no contract")

	asset.mesh = host_mesh(0.5)
	var image := asset.generate(3)
	var rough: Image = asset.get_image(IpropAsset.IMAGE_ROUGHNESS)
	demand(image != null and rough != null and image.get_size() == Vector2i(8, 4), "the image and its roughness map")
	if image != null and rough != null:
		var data := image.get_data()
		var values := rough.get_data()
		for y in 4:
			for x in 8:
				var at := (y * 8 + x) * 4
				var pixel := data.slice(at, at + 4)
				var value := values.slice(at, at + 4)
				demand(pixel == (PackedByteArray([255, 0, 0, 255]) if x < 4 else PackedByteArray([0, 255, 0, 255])), "pixel %d,%d" % [x, y])
				demand(value == (PackedByteArray([0x40, 0x40, 0x40, 255]) if x < 4 else PackedByteArray([255, 255, 255, 255])), "roughness %d,%d" % [x, y])

	refused(asset, {}, "mesh region 'left' is required but was not supplied")
	refused(asset, host_mesh(0.0), "cover the same atlas texel")
	refused(asset, {"indices": [0, 1, 2]}, "mesh needs indices")
	refused(plain, host_mesh(0.5), "does not enable mesh_regions")
	if failures > 0:
		quit(1)
		return
	print("Godot mesh regions: PASS contract, pinned pixels and roughness, argument errors")
	quit(0)
