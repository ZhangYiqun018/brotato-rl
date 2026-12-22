extends SceneTree

func _initialize() -> void:
	Input.set_mouse_mode(Input.MOUSE_MODE_HIDDEN)
	call_deferred("_run")

func _run() -> void:
	var root := get_root()
	var run = root.get_node("RunData")
	var utils = root.get_node("Utils")
	var items = root.get_node("ItemService")
	var zone = root.get_node("ZoneService")
	var out := File.new()
	var n := int(OS.get_environment("BROTATO_ORACLE_COUNT"))
	if n <= 0 or out.open(OS.get_environment("BROTATO_ORACLE_OUT"), File.WRITE) != OK:
		quit(2)
		return
	root.get_node("DebugService").disable_saving = true
	run.current_zone = 0
	run.reset(false)
	run.add_character(items.get_element_safe(items.characters, "character_demon"), 0)
	run.add_weapon(items.get_element_safe(items.weapons, "weapon_ghost_scepter_1"), 0, true)
	run.add_starting_items_and_weapons()
	run.current_difficulty = 6
	for effect in items.get_element_safe(items.difficulties, "", 6).effects:
		if effect != null:
			effect.apply(0)
	zone.set_current_zone(zone.get_zone_data(0))
	var main = load("res://main.tscn").instance()
	var spawner = main.get_node("EntitySpawner")
	var player = spawner.player_scene.instance()
	spawner._players = [player]
	spawner._zone_min_pos = zone.current_zone_min_position
	spawner._zone_max_pos = zone.current_zone_max_position
	player.position = zone.current_zone_max_position * 0.5
	spawner._current_wave_data = zone.get_wave_data(0, 1)
	var group = load("res://zones/zone_1_crash/000_all/group_3.tres")
	for i in range(1, n + 1):
		seed(i)
		utils.set_rng_seed(i)
		spawner.queue_to_spawn.clear()
		if utils.get_chance_success(group.spawn_chance):
			spawner.on_group_spawn_timing_reached(group)
		out.store_line("%d %d %d %d" % [i, spawner.queue_to_spawn.size(), randi(), utils.randi()])
	out.close()
	player.free()
	main.free()
	quit(0)
