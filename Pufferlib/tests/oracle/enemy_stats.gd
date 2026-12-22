extends SceneTree

var out := File.new()
var run
var entity
var service
var zones
var utils
var keys
var progress
var player
var spawner
var main
var units := {}
var items := {}
var character

func _initialize():
	call_deferred("_run")

func _run():
	if out.open(OS.get_environment("BROTATO_ORACLE_OUT"), File.WRITE) != OK:
		quit(2)
		return
	run = get_root().get_node("RunData")
	entity = get_root().get_node("EntityService")
	service = get_root().get_node("ItemService")
	zones = get_root().get_node("ZoneService")
	utils = get_root().get_node("Utils")
	keys = get_root().get_node("Keys")
	progress = get_root().get_node("ProgressData")
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	service.invalidate_items_cache()
	service.invalidate_characters_cache()
	for it in service.items:
		items[it.my_id] = it
	for c in service.characters:
		if c.my_id == "character_bull":
			character = c
	var input := File.new()
	if input.open(OS.get_environment("BROTATO_ORACLE_IN"), File.READ) != OK:
		quit(3)
		return
	while not input.eof_reached():
		var path = input.get_line()
		if path != "":
			units[path] = load(path)
	input.close()
	out.store_line(JSON.print({"engine": Engine.get_version_info(), "dlcs": progress.available_dlc_ids}))
	var scene := Node.new()
	get_root().add_child(scene)
	current_scene = scene
	scene.set_script(load("res://main.gd"))
	player = load("res://entities/units/player/player.tscn").instance()
	spawner = load("res://global/entity_spawner.gd").new()
	main = scene
	for danger in [0, 6]:
		_setup(danger, "-")
		for endless in [false, true]:
			for wave in [1, 5, 10, 15, 20, 25, 30, 40, 60, 100, 200, 300, 500, 999]:
				_stats(wave, endless, "-")
	for item in ["item_alien_baby", "item_flare", "item_snail"]:
		_setup(6, item)
		_stats(30, true, item)
	_setup(6, "item_fish_hook")
	_stats(40, true, "item_fish_hook")
	_setup(6, "item_snail")
	for i in range(9):
		run.add_item(items.item_snail, 0)
	utils.reset_stat_cache(0)
	_stats(5, false, "snail_stack")
	var waves = load(get_script().resource_path.get_base_dir() + "/enemy_waves.gd").new()
	for danger in range(7):
		_setup(danger, "-")
		for zone in zones.zones:
			run.current_zone = zone.my_id
			zones.set_current_zone(zone)
			out.store_line(JSON.print({"zone": zone.my_id, "danger": danger,
				"data": waves.dump(self, zone)}))
	spawner.free()
	player.free()
	out.close()
	quit()

func _setup(danger, item):
	run.reset(false)
	progress.apply_run_dlc_stats(progress.get_dlc_stats_for_update_data(progress.dlc_ids, false))
	run.add_character(character, 0)
	run.add_starting_items_and_weapons()
	run.current_difficulty = danger
	for effect in service.get_element(service.difficulties, keys.empty_hash, danger).effects:
		effect.apply(0)
	if item != "-":
		run.add_item(items[item], 0)
	utils.reset_stat_cache(0)
	run.players_data[0].current_level = 100

func _stats(wave, endless, item):
	run.current_wave = wave
	run.is_endless_run = endless
	entity.factor_cache.clear()
	for path in units:
		if item == "item_fish_hook" and not "/neutral" in path:
			continue
		var zone = 1 if "/abyss/" in path or "/dlc_1/" in path else (2 if "jungle" in path else 0)
		run.current_zone = zone
		zones.set_current_zone(zones.get_zone_data(zone))
		seed(123)
		var u = units[path].instance()
		current_scene.add_child(u)
		u.init(Vector2.ZERO, zones.current_zone_max_position, [player], spawner)
		var neutral = "number_of_hits_before_dying" in u
		var value = main.get_gold_value(2 if neutral else 1, utils.default_die_args, u.get_stats_value(), u)
		run.players_data[0].current_xp = 0
		run.add_xp(int(value), 0)
		var attacks = []
		if not neutral:
			_variants(attacks, u._attack_behavior)
			if "_states" in u:
				for state in u._states:
					_variants(attacks, state[3])
		var category = 3 if neutral else 0
		if "is_elite" in u:
			category = 1 if u.is_elite else 2
		var stats = {"category": category, "max_health": u.max_stats.health, "damage": u.current_stats.damage,
			"speed": u.current_stats.speed, "speed_randomization": u.stats.speed_randomization,
			"armor": u.current_stats.armor, "knockback_resistance": u.stats.knockback_resistance,
			"value": value, "xp": run.players_data[0].current_xp, "attack_cd": u.stats.attack_cd,
			"endless_factor": run.get_endless_factor(), "health_factor": entity.factor_cache[keys.enemy_health_hash],
			"damage_factor": entity.factor_cache[keys.enemy_damage_hash], "attacks": attacks}
		out.store_line(JSON.print({"case": [path, zone, run.current_difficulty, int(endless), wave, item], "stats": stats}))
		u.free()

func _variants(attacks, node):
	if not node.has_method("force_evolution"):
		attacks.append(_attack(node))
		return
	for suffix in ["Normal", "Meca", "Mutant"]:
		var child = node.get_node_or_null("AttackBehavior" + suffix)
		if child:
			attacks.append(_attack(child))

func _attack(a):
	var values := {}
	for field in ["projectile_speed", "projectile_speed_randomization", "min_range", "max_range", "cooldown", "max_cd_randomization"]:
		values[field] = a.get(field) if field in a else 0
	return values
