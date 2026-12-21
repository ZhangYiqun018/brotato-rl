extends SceneTree

const GROUPS = {
	"basic": ["spitter", "horned_spitter", "junkie", "dire_junkie", "slasher", "mad_slasher",
			"tentacle", "lamprey", "fly", "horned_fly"],
	"elites": ["butcher", "colossus", "croc", "gargoyle", "mantis", "mom", "monk", "rhino"],
	"bosses": ["invoker", "predator"]
}
const POS = Vector2(1324, 768)
var run
var items
var utils
var zone
var debug
var keys
var out := File.new()
var frame := 0
var added := []
var removed := []
var births := {}
var active := false
var metrics := {}
var states := {}
var ordered


func _initialize() -> void:
	Input.set_mouse_mode(Input.MOUSE_MODE_HIDDEN)
	call_deferred("_run")


func _run() -> void:
	var root := get_root()
	run = root.get_node("RunData")
	utils = root.get_node("Utils")
	items = root.get_node("ItemService")
	zone = root.get_node("ZoneService")
	debug = root.get_node("DebugService")
	keys = root.get_node("Keys")
	debug.disable_saving = true
	debug.invulnerable = true
	var combat := OS.get_environment("BROTATO_ORACLE_COMBAT") == "1"
	debug.no_entities = not combat
	debug.custom_wave_duration = -1 if combat else 180
	var progress = root.get_node("ProgressData")
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	items.invalidate_characters_cache()
	items.invalidate_weapons_cache()
	if out.open(OS.get_environment("BROTATO_ORACLE_OUT"), File.WRITE) != OK:
		quit(2)
		return
	connect("node_added", self, "_added")
	var trials := int(OS.get_environment("BROTATO_ORACLE_COUNT"))
	if trials < 1:
		quit(2)
		return
	if combat:
		if OS.get_environment("BROTATO_RL_ORDER_HURTS") == "1":
			ordered = load("res://mods-unpacked/rlbridge-headlessrl/mod_main.gd").new()
			ordered._hurt_order = true
			root.add_child(ordered)
		for i in range(trials):
			for wave in [9, 10]:
				yield(_fight(wave, 101+i), "completed")
		out.close()
		quit(0)
		return
	connect("node_removed", self, "_removed")
	_setup(30, 101, 6)
	_groups()
	change_scene("res://main.tscn")
	yield(self, "physics_frame")
	var main = current_scene
	if not main or not main.get("_entity_spawner"):
		quit(3)
		return
	main._wave_manager.set_physics_process(false)
	main._entity_spawner.set_physics_process(false)
	main._wave_timer.stop()
	out.store_line(JSON.print({"case":"bounds","rect":str(zone.current_zone_max_camera_rect)}))
	yield(_loot(main), "completed")
	run.current_wave = 30
	for i in range(trials):
		for group in GROUPS:
			for id in GROUPS[group]:
				yield(_shoot(main, group, id, 101+i), "completed")
	out.close()
	main.queue_free()
	yield(self, "physics_frame")
	quit(0)


func _setup(wave: int, s: int, difficulty: int) -> void:
	seed(s)
	utils.set_rng_seed(s)
	run.current_zone = 0
	run.reset(false)
	run.is_endless_run = true
	run.add_character(items.get_element_safe(items.characters, "character_demon"), 0)
	if wave < 30:
		run.add_weapon(items.get_element_safe(items.weapons, "weapon_ghost_scepter_1"), 0, true)
	run.add_starting_items_and_weapons()
	run.current_difficulty = difficulty
	for effect in items.get_element_safe(items.difficulties, "", difficulty).effects:
		if effect != null:
			effect.apply(0)
	run.current_run_accessibility_settings = get_root().get_node("ProgressData").settings.enemy_scaling.duplicate()
	run.current_wave = wave
	if wave < 30:
		run.reset_elites_spawn()
		run.init_elites_spawn()
		run.init_events_nightmare()
		run.init_bosses_spawn()
	else:
		run.elites_spawn.clear()
	run.constant_projectile = 0
	items.init_unlocked_pool()
	zone.set_current_zone(zone.get_zone_data(0))


func _groups() -> void:
	for s in range(1, 1025):
		seed(s)
		var wave = zone.get_wave_data(0, 30)
		var groups := []
		for i in range(wave.groups_data.size()-6, wave.groups_data.size()):
			var g = wave.groups_data[i]
			var unit = g.wave_units_data.back()
			groups.append([g.spawn_timing, int(g.spawn_edge_of_map), g.area, int(g.repeating_interval),
					unit.unit_scene.resource_path.get_file().get_basename(), unit.min_number, unit.max_number])
		out.store_line(JSON.print({"case":"groups", "seed":s, "groups":groups, "next":randi()}))


func _spawn(main, group, id):
	var scene = load("res://entities/units/enemies/crash_zone/%s/%s/%s.tscn" % [group, id, id])
	var spawner = main._entity_spawner
	var args = spawner._spawn_entity_args
	args._init(POS, 1 if group == "basic" else 4)
	return spawner.spawn_entity(scene, args)


func _added(node: Node) -> void:
	if not active:
		return
	if not metrics.empty():
		if node.get_parent() == current_scene._player_projectiles:
			metrics.shots += 1
		return
	if node.get_parent() == current_scene._enemy_projectiles:
		added.append(frame)
		births[node.get_instance_id()] = frame


func _removed(node: Node) -> void:
	if active and births.has(node.get_instance_id()):
		removed.append(frame - births[node.get_instance_id()])
		births.erase(node.get_instance_id())


func _shoot(main, group, id, s):
	seed(s)
	utils.set_rng_seed(s)
	frame = 0
	added.clear()
	removed.clear()
	births.clear()
	active = true
	var enemy = _spawn(main, group, id)
	enemy.mode = RigidBody2D.MODE_STATIC
	for i in range(3600):
		frame = i+1
		yield(self, "physics_frame")
	active = false
	out.store_line(JSON.print({"case":"shot","id":id,"seed":s,"count":added.size(),
			"added":added,"life":removed,"alive":births.size(),"pos":str(enemy.global_position),
			"player":str(main._players[0].global_position),"hp":enemy.max_stats.health}))
	for node in main._enemy_projectiles.get_children():
		node.queue_free()
	main._entity_spawner.enemies.clear()
	main._entity_spawner.bosses.clear()
	main._entity_spawner.queue_to_spawn_summons.clear()
	enemy.queue_free()
	yield(self, "physics_frame")


func _gold(main) -> int:
	var total := 0
	for gold in main._active_golds:
		total += gold.value
	return total


func _loot(main):
	var chaser = _spawn(main, "basic", "chaser")
	chaser.stats = chaser.stats.duplicate()
	chaser.stats.can_drop_consumables = false
	chaser.mode = RigidBody2D.MODE_STATIC
	var spawner = main._entity_spawner
	var args = spawner._spawn_entity_args
	args._init(POS, 2)
	var tree = spawner.spawn_entity(load("res://entities/units/neutral/tree.tscn"), args)
	tree.stats = tree.stats.duplicate()
	tree.stats.can_drop_consumables = false
	run.current_wave = 9
	run.set_bonus_gold(2)
	main.spawn_loot(tree, 2, utils.default_die_args)
	for _i in range(5):
		yield(self, "physics_frame")
	var boosted := _gold(main)
	var before = run.get_player_gold(0)
	run.add_stat(keys.stat_harvesting_hash, 10, 0)
	main.manage_harvesting()
	out.store_line(JSON.print({"case":"harvest","tree":boosted,"gold":run.get_player_gold(0)-before,
			"materials":_gold(main)-boosted,"bonus":run.bonus_gold}))
	run.add_stat(keys.stat_harvesting_hash, -10, 0)
	main.spawn_gold(main.MAX_GOLDS-main._active_golds.size(), POS, 0)
	for _i in range(main.MAX_GOLDS):
		yield(self, "physics_frame")
	if main._active_golds.size() != main.MAX_GOLDS:
		quit(4)
		return
	for wave in [9, 10]:
		run.current_wave = wave
		for difficulty in [0, 6]:
			run.current_difficulty = difficulty
			for endless in [false, true]:
				run.is_endless_run = endless
				for horde in [false, true]:
					main._is_horde_wave = horde
					for unit in [chaser, tree]:
						var initial := _gold(main)
						for i in range(4096):
							seed(100000*wave+i)
							main.spawn_loot(unit, 1 if unit == chaser else 2, utils.default_die_args)
						out.store_line(JSON.print({"case":"loot", "wave":wave,"danger":difficulty,
								"endless":int(endless),"horde":int(horde),"tree":int(unit == tree),
								"value":_gold(main)-initial}))
	main._is_horde_wave = false
	spawner.enemies.clear()
	spawner.neutrals.clear()
	for node in main._active_golds:
		node.queue_free()
	main._active_golds.clear()
	tree.queue_free()
	chaser.queue_free()
	yield(self, "physics_frame")


func _fight(wave, s):
	_setup(wave,s,6)
	metrics = {"case":"combat", "wave":wave, "seed":s, "ordered":int(ordered != null),
			"shots":0, "hits":0, "drops":0, "chaser":0, "damaged":0, "repeat":0}
	change_scene("res://main.tscn")
	yield(self,"physics_frame")
	var main = current_scene
	main._entity_spawner.connect("enemy_respawned",self,"_enemy")
	main._entity_spawner.connect("neutral_respawned",self,"_enemy")
	main.connect("gold_spawned",self,"_drop")
	for enemy in main._entity_spawner.enemies:
		_enemy(enemy)
	active = true
	var actions := ["analog_move_right", "analog_move_down", "analog_move_left", "analog_move_up"]
	for i in range(3599):
		if i%90 == 0:
			for action in actions:
				Input.action_release(action)
			Input.action_press(actions[int(i/90)%4])
		yield(self, "physics_frame")
		if main._players[0].dead:
			quit(5)
			return
	for action in actions:
		Input.action_release(action)
	active = false
	out.store_line(JSON.print(metrics))
	out.flush()
	states.clear()
	main.queue_free()
	yield(self,"physics_frame")


func _enemy(enemy):
	if ordered != null:
		ordered._install_hurt_order(enemy)
	states[enemy.get_instance_id()] = enemy.max_stats.health
	if not enemy.is_connected("health_updated",self,"_hurt"):
		enemy.connect("health_updated",self,"_hurt")
		enemy.connect("died",self,"_dead")


func _hurt(enemy, hp, maximum):
	var key = enemy.get_instance_id()
	if not active or not states.has(key) or states[key] <= hp:
		return
	metrics.hits += 1
	if states[key] < maximum:
		metrics.repeat += 1
	if enemy.filename.ends_with("chaser.tscn"):
		metrics.damaged += 1
	states[key] = hp


func _dead(enemy, _args):
	if active and not _args.cleaning_up and enemy.can_drop_loot:
		metrics.chaser += int(enemy.filename.ends_with("chaser.tscn"))


func _drop():
	if active:
		metrics.drops += 1
