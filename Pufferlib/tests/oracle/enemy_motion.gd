extends SceneTree

var out := File.new()
var player
var spawner
var zones
var run
var main
var events := []
var preparing := false

func _initialize():
	call_deferred("_run")

func _run():
	var input := File.new()
	if input.open(OS.get_environment("BROTATO_ORACLE_IN"), File.READ) != OK or out.open(OS.get_environment("BROTATO_ORACLE_OUT"), File.WRITE) != OK:
		quit(2)
		return
	var cases = parse_json(input.get_as_text())
	input.close()
	var progress = get_root().get_node("ProgressData")
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	var service = get_root().get_node("ItemService")
	service.invalidate_items_cache()
	service.invalidate_characters_cache()
	zones = get_root().get_node("ZoneService")
	# sound_manager_parent.gd:42-59 在空闲帧抽取音调，独立于物理步进。
	for service_name in ["SoundManager", "SoundManager2D"]:
		get_root().get_node(service_name).set_process(false)
	run = get_root().get_node("RunData")
	run.reset(false)
	progress.apply_run_dlc_stats(progress.get_dlc_stats_for_update_data(progress.dlc_ids, false))
	for c in service.characters:
		if c.my_id == "character_bull":
			run.add_character(c, 0)
	run.add_starting_items_and_weapons()
	run.current_wave = 1
	run.current_difficulty = 0
	run.current_zone = 0
	zones.set_current_zone(zones.get_zone_data(0))
	get_root().get_node("Utils").reset_stat_cache(0)
	main = Node.new()
	get_root().add_child(main)
	current_scene = main
	main.set_script(load("res://main.gd"))
	main.set_physics_process(false)
	main.set_process(false)
	main._enemy_projectiles = Node2D.new()
	main.add_child(main._enemy_projectiles)
	main._generation_structure_zone_manager = load("res://singletons/generation_zone_manager.gd").new()
	main._wave_timer = Timer.new()
	main.add_child(main._wave_timer)
	main._wave_timer.start(1000)
	player = load("res://entities/units/player/player.tscn").instance()
	main.add_child(player)
	player.set_physics_process(false)
	player.set_process(false)
	player.collision_layer = 0
	player.collision_mask = 0
	player.disable_hurtbox()
	spawner = load("res://global/entity_spawner.gd").new()
	out.store_line(JSON.print([Engine.get_version_info().hash, zones.current_zone_max_position.x, zones.current_zone_max_position.y]))
	for c in cases:
		yield(self, "idle_frame")
		yield(_case(c), "completed")
	spawner.free()
	player.free()
	main._generation_structure_zone_manager.free()
	out.close()
	quit()

func _spawn(path, pos, speed):
	var u = load(path).instance()
	u.position = pos
	main.add_child(u)
	u.init(Vector2.ZERO, zones.current_zone_max_position, [player], spawner)
	u.current_stats.speed = speed
	u.connect("wanted_to_spawn_an_enemy", self, "_summon")
	return u

func _summon(scene, pos, _source, _charmed):
	events.append(["spawn", scene.resource_path, pos.x, pos.y])

func _animation(anim, unit):
	if not preparing and unit.is_shooting_anim(anim):
		events.append(["prepare"])
		preparing = true

func _case(c):
	player.position = Vector2(c.px, c.py)
	player.current_stats.speed = c.speed
	player._current_movement = Vector2.DOWN if c.speed else Vector2.ZERO
	seed(123)
	var other
	var hole
	if c.mode == "avoid":
		hole = load("res://entities/gpe/hole/hole.gd").new()
		hole.position = Vector2(750, 650)
		main.add_child(hole)
	if c.mode == "gold":
		for pos in [Vector2(80, 1100), Vector2(1700, 440)]:
			var gold = load("res://items/materials/gold.tscn").instance()
			gold.position = pos
			main._active_golds.append(gold)
	if c.kind == "brachiosaurus_foot":
		other = _spawn(c.mother, Vector2(100, 200), 0)
		other.set_physics_process(false)
	var u = _spawn(c.path, Vector2(c.x, c.y), 120)
	if c.mode.ends_with("behavior"):
		var extra = load("res://entities/units/movement_behaviors/" + c.mode + ".gd").new()
		u.add_child(extra)
		u._current_movement_behavior = extra.init(u)
		if "_phase" in extra:
			extra._phase = 0.5
	if c.mode == "wall":
		other = StaticBody2D.new()
		other.collision_layer = 128
		other.position = Vector2(2176, 768)
		var shape = CollisionShape2D.new()
		shape.shape = RectangleShape2D.new()
		shape.shape.extents = Vector2(128, 1024)
		other.add_child(shape)
		main.add_child(other)
	if c.mode == "pair":
		other = _spawn(c.path, Vector2(c.x + 12, c.y + 3), 120)
	if c.mode == "center":
		u._current_movement_behavior = u._states[0][2]
		u._current_attack_behavior = u._states[0][3]
	var m = u._current_movement_behavior
	if "movement_behavior_before_target_detection" in m:
		m.movement_behavior_before_target_detection._actual = 240
	if "_actual" in m:
		m._actual = 240
	if "_actual_target_range" in m:
		m._actual_target_range = 300.0
	if "_distance_from_player" in m:
		m._distance_from_player = Vector2(144, 192)
	var a = u._current_attack_behavior
	if a.has_method("force_evolution"):
		a.force_evolution()
		a = u._current_attack_behavior
	if "_current_cd" in a:
		a._current_cd = c.cd
	if "_current_initial_cooldown" in a:
		a._current_initial_cooldown = 0
	u._animation_player.connect("animation_started", self, "_animation", [u])
	preparing = false
	out.store_line(JSON.print([c.name, m.get_script().resource_path, a.get_script().resource_path]))
	events.clear()
	seed(15001)
	yield(self, "physics_frame")
	if c.mode in ["edge", "right"]:
		u.first_attack_done = true
		m.move_to_new_edge()
	for frame in range(1, c.frames + 1):
		player.position.y += c.speed / 60.0
		if c.mode == "player_movement_behavior":
			if frame == 11:
				Input.action_press("button_move_left")
			if frame == 41:
				Input.action_release("button_move_left")
		var charging = u._move_locked
		var jumping = "_is_jumping" in a and a._is_jumping
		yield(self, "idle_frame")
		var facing = sign(u.sprite.scale.x)
		if c.mode in ["burst", "no_burst"] and frame == c.frames:
			u.shoot_projs_on_death = c.mode == "burst"
			u.die()
		yield(create_timer(0.0), "timeout")
		preparing = u.is_playing_shoot_animation()
		if "_charge_direction" in a and u._move_locked != charging:
			events.append(["charge" if u._move_locked else "unlock"])
		if "_is_jumping" in a and a._is_jumping != jumping:
			events.append(["jump" if a._is_jumping else "land"])
		for p in main._enemy_projectiles.get_children():
			events.append(["bullet", p.global_position.x, p.global_position.y, p.velocity.x, p.velocity.y, p._hitbox.damage])
			p.free()
		var v = u._last_move_input
		var cd = a._current_cd if "_current_cd" in a else 0
		if "_timer" in a:
			cd = a._timer * 60.0
		# 不改写游戏脚本，按下一个随机数的位置重建本帧消耗的 PCG 序列。
		var probe = randi()
		seed(15000 + frame)
		var draws := []
		for i in 1024:
			var x = randi()
			if x == probe:
				break
			draws.append(x)
		if draws.size() == 1024:
			quit(3)
			return
		seed(15001 + frame)
		yield(self, "physics_frame")
		var pos = u.global_position
		var separation = pos.distance_to(other.global_position) if c.mode == "pair" else 0
		out.store_line(JSON.print([frame, pos.x, pos.y, v.x, v.y, v.normalized().x, v.normalized().y, cd, events, draws, facing, separation]))
		events.clear()
	u.free()
	for gold in main._active_golds:
		gold.free()
	main._active_golds.clear()
	zones.forbidden_circles.clear()
	if hole:
		hole.free()
	if other:
		other.free()
