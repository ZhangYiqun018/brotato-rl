extends SceneTree

var out := File.new()
var main
var run
var keys
var spawner
var player
var weapons := {}
var characters := {}
var targets := []
var taken := false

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
	progress.refresh_active_update_data()
	var items = get_root().get_node("ItemService")
	items.invalidate_items_cache()
	items.invalidate_characters_cache()
	items.invalidate_weapons_cache()
	for c in items.characters:
		characters[c.my_id] = c
	for w in items.weapons:
		weapons[w.my_id] = w
	for service in ["SoundManager", "SoundManager2D"]:
		get_root().get_node(service).set_process(false)
	run = get_root().get_node("RunData")
	keys = get_root().get_node("Keys")
	main = Node.new()
	get_root().add_child(main)
	current_scene = main
	main.set_script(load("res://main.gd"))
	main.set_physics_process(false)
	main.set_process(false)
	main._player_projectiles = Node2D.new()
	main.add_child(main._player_projectiles)
	main._wave_timer = Timer.new()
	main.add_child(main._wave_timer)
	main._wave_timer.start(1000)
	spawner = load("res://global/entity_spawner.gd").new()
	main._entity_spawner = spawner
	var scene = load("res://main.tscn").get_state()
	for i in scene.get_node_property_count(0):
		var key = scene.get_node_property_name(0, i)
		if key in ["gold_pickup_sounds", "gold_alt_pickup_sounds"]:
			main.set(key, scene.get_node_property_value(0, i))
	run.connect("healing_effect", main, "on_healing_effect")
	out.store_line(JSON.print(Engine.get_version_info().hash))
	for c in cases:
		yield(self, "idle_frame")
		yield(_case(c), "completed")
	spawner.free()
	out.close()
	quit()

func _setup(c):
	seed(123)
	run.reset(false)
	run.add_character(characters[c.character], 0)
	if c.weapon != "-":
		run.add_weapon(weapons[c.weapon], 0, true)
	run.add_starting_items_and_weapons()
	run.current_difficulty = 0
	run.current_wave = 1
	run.current_zone = 0
	var zones = get_root().get_node("ZoneService")
	zones.set_current_zone(zones.get_zone_data(0))
	run.add_stat(keys.stat_attack_speed_hash, int(c.attack), 0)
	run.add_stat(keys.stat_speed_hash, int(c.speed), 0)
	run.add_stat(keys.stat_range_hash, int(c.reach), 0)
	var effects = run.get_player_effects(0)
	effects[keys.piercing_hash] += int(c.pierce)
	effects[keys.bounce_hash] += int(c.bounce)
	effects[keys.pickup_range_hash] += int(c.pickup)
	get_root().get_node("Utils").reset_stat_cache(0)
	player = load("res://entities/units/player/player.tscn").instance()
	player.position = Vector2(900, 700)
	main.add_child(player)
	player.init(Vector2.ZERO, zones.current_zone_max_position, [player], spawner)
	main._players = [player]
	player.apply_items_effects()
	player.set_physics_process(false)
	player.collision_mask = 0
	if c.mode in ["gold", "fruit"]:
		player.current_stats.health -= int(c.injury)
	if c.weapon == "-":
		return null
	var w = player.current_weapons[0]
	w.set_physics_process(false)
	for d in [Vector2(82, 13), Vector2(128, -32), Vector2(186, 46)]:
		var u = load("res://entities/units/enemies/crash_zone/basic/chaser/chaser.tscn").instance()
		u.position = w.global_position + d
		main.add_child(u)
		u.init(Vector2.ZERO, zones.current_zone_max_position, [player], spawner)
		u.mode = RigidBody2D.MODE_KINEMATIC
		u.set_physics_process(false)
		u.set_process(false)
		u.collision_mask = 0
		u._hurtbox.disable()
		targets.append(u)
	spawner.enemies = targets
	if c.mode != "start":
		w._current_cooldown = 3
	return w

func _picked(_item, _index):
	taken = true

func _item(c):
	taken = false
	var item
	if c.mode == "gold":
		item = load("res://items/materials/gold.tscn").instance()
	else:
		item = load("res://items/consumables/consumable.tscn").instance()
		item.consumable_data = load("res://items/consumables/fruit/fruit_data.tres")
	main.add_child(item)
	item.connect("picked_up", self, "_picked")
	main._pool[main._gold_pool_id] = []
	main._pool[main._consumable_pool_id] = []
	item.connect("picked_up", main, "on_gold_picked_up" if c.mode == "gold" else "on_consumable_picked_up")
	var pos = player.position + Vector2(c.distance, 0)
	item.drop(pos, 0, pos)
	return item

func _move(frame, petrol):
	if frame == 6:
		Input.action_press("button_move_right")
	if frame == 26:
		Input.action_press("button_move_down")
	if frame == 46:
		Input.action_release("button_move_right")
	if frame == 61:
		Input.action_release("button_move_down")
		Input.action_press("button_move_left")
	if frame == 76:
		Input.action_release("button_move_left")
	if petrol and frame == 14:
		player.apply_petrol_effect()
	if petrol and frame == 49:
		player.notify_petrol_exit()

func _aim(w, mode, frame):
	if mode == "tie":
		targets[0].position = w.global_position + Vector2(100, 20)
		targets[1].position = w.global_position + Vector2(100 if frame >= 3 else 1200, -20)
	elif mode == "edge":
		var radius = w.current_stats.max_range
		targets[0].position = w.global_position + Vector2(radius + (51.25 if frame <= 8 else 50.5), 0)
		targets[1].position = w.global_position + Vector2(radius + 80, -20)
		targets[2].position = w.global_position + Vector2(radius + 160, 20)
	else:
		targets[0].position = w.global_position + Vector2(82 + frame % 56, 13 + frame % 20)
		targets[1].position = w.global_position + Vector2(128.25 - frame % 56, -32)

func _children(w):
	# unit.gd:730-741 在命中窗口的首帧注入一次命中。
	var data = w._hitbox.projectiles_on_hit
	if data.empty():
		return
	var args = load("res://singletons/weapon_service_spawn_projectile_args.gd").new()
	args.from_player_index = 0
	var service = get_root().get_node("WeaponService")
	for i in data[0]:
		service.manage_special_spawn_projectile(w._current_target[0], data[1], rand_range(-PI, PI), data[2], spawner, w, args)

func _weapon(w):
	var target = -1 if w._current_target.empty() else targets.find(w._current_target[0])
	var pose = []
	if "next_attack_type" in w:
		pose = [w.sprite.position.x, w.sprite.position.y, w.sprite.rotation]
		if not w._hitbox._collision.disabled:
			var center = w._hitbox._collision.global_position
			pose.append_array([center.x, center.y])
	return [target, w._nb_shots_taken, w._is_shooting, not w._hitbox._collision.disabled,
		w._current_cooldown, w.rotation, w._current_shoot_spread, pose, w.current_stats.max_range,
		w.global_position.x, w.global_position.y]

func _draws(frame):
	var probe = randi()
	seed(29000 + frame)
	var draws := []
	for i in 1024:
		var x = randi()
		if x == probe:
			return draws
		draws.append(x)
	quit(3)
	return draws

func _projectile(p, w, weapon):
	var chance = 0.0
	for effect in p._hitbox.effects:
		if effect.get_script().resource_path == "res://effects/weapons/exploding_effect.gd":
			chance = effect.chance
	var shot = [p.position.x, p.position.y, p.velocity.angle(), p.velocity.length(), p._piercing, p._bounce, chance]
	if weapon.begins_with("weapon_slingshot") or weapon.begins_with("weapon_shuriken"):
		p.bounce(w._current_target[0])
		shot.append_array([p.velocity.angle(), p._bounce])
	return shot

func _case(c):
	var w = _setup(c)
	var item
	var active := false
	if w:
		_aim(w, c.mode, 0)
	yield(self, "physics_frame")
	yield(self, "idle_frame")
	if c.mode in ["fruit", "gold"]:
		item = _item(c)
	if w:
		w.set_physics_process(true)
	player.set_physics_process(c.mode == "move")
	yield(self, "physics_frame")
	out.store_line(JSON.print(c.name))
	for frame in range(1, c.frames + 1):
		seed(29000 + frame)
		if w:
			_aim(w, c.mode, frame)
		if c.mode == "move":
			_move(frame, c.distance != 0)
		if c.mode == "hurt" and frame in [2, 4, 15, 29]:
			player.on_damage_effect(int(c.injury), false, true)
		yield(self, "idle_frame")
		yield(create_timer(0.0), "timeout")
		yield(self, "physics_frame")
		var shots := []
		var loot := []
		if item:
			loot = [player._item_attract_area.get_child(0).shape.radius, item.attracted_by == player,
				taken, item.position.x, item.position.y, item._current_speed]
		if w:
			var hit = not w._hitbox._collision.disabled
			if hit and not active:
				_children(w)
			active = hit
		for p in main._player_projectiles.get_children():
			shots.append(_projectile(p, w, c.weapon))
			p.free()
		var positions := []
		for target in targets:
			positions.append([target.position.x, target.position.y])
		var v = player._last_move_input
		var timer = int(ceil(player._invincibility_timer.time_left * 60.0 - 0.00001))
		out.store_line(JSON.print([frame, player.position.x, player.position.y, v.x, v.y, timer,
			player.current_stats.health, loot, _weapon(w) if w else [], shots, _draws(frame), positions]))
	if item:
		item.free()
	for target in targets:
		target.free()
	targets.clear()
	player.free()
