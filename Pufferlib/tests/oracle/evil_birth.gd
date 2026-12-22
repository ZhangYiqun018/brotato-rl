extends SceneTree
func _initialize() -> void:
	Input.set_mouse_mode(Input.MOUSE_MODE_HIDDEN)
	call_deferred("_run")

func _run() -> void:
	var root := get_root()
	var zone = root.get_node("ZoneService")
	zone.set_current_zone(zone.get_zone_data(0))
	var out := File.new()
	if out.open(OS.get_environment("BROTATO_ORACLE_OUT"), File.WRITE) != OK:
		quit(2)
		return
	var body := StaticBody2D.new()
	body.collision_layer = 2
	var shape := CollisionShape2D.new()
	shape.shape = CircleShape2D.new()
	shape.shape.radius = 24
	body.add_child(shape)
	root.add_child(body)
	body.position = Vector2(1024, 756)
	var scene = load("res://entities/units/enemies/crash_zone/basic/evil_mob/evil_mob.tscn")
	for group in [false, true]:
		var birth = load("res://entities/birth/entity_group_birth.tscn" if group else "res://entities/birth/entity_birth.tscn").instance()
		root.add_child(birth)
		var request = load("res://global/spawn_request.gd").new(1, scene, body.position)
		birth.start(request)
		yield(self, "physics_frame")
		for frame in range(1, 2 * int(birth.time_before_spawn) + 2):
			if birth._current_time_before_spawn <= 1 and birth._colliding_with_player:
				seed(71)
			yield(self, "physics_frame")
			out.store_line(JSON.print([group, frame, birth._current_time_before_spawn,
				birth.position.x, birth.position.y, birth._colliding_with_player, birth.is_physics_processing()]))
		birth.free()
	out.close()
	quit(0)
