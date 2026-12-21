extends SceneTree

var run
var k
var utils
var ws
var fx
var smg
var pistol
var builder = load("res://entities/structures/turret/builder/builder_turret.gd")

func _initialize():
	call_deferred("_run")

func _run():
	var input = File.new()
	var out = File.new()
	if input.open(OS.get_environment("BROTATO_ORACLE_IN"), File.READ) != OK or out.open(OS.get_environment("BROTATO_ORACLE_OUT"), File.WRITE) != OK:
		quit(2)
		return
	run = get_root().get_node("RunData")
	k = get_root().get_node("Keys")
	utils = get_root().get_node("Utils")
	ws = get_root().get_node("WeaponService")
	var service = get_root().get_node("ItemService")
	var progress = get_root().get_node("ProgressData")
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	service.invalidate_characters_cache()
	service.invalidate_items_cache()
	service.invalidate_weapons_cache()
	for weapon in service.weapons:
		if weapon.my_id == "weapon_smg_1":
			smg = weapon
		if weapon.my_id == "weapon_pistol_1":
			pistol = weapon
	run.reset(false)
	progress.apply_run_dlc_stats(progress.get_dlc_stats_for_update_data(progress.dlc_ids, false))
	for c in service.characters:
		if c.my_id == "character_demon":
			run.add_character(c, 0)
			break
	current_scene = service
	fx = run.players_data[0].effects
	out.store_line(JSON.print({"engine": Engine.get_version_info(), "dlcs": progress.available_dlc_ids}))
	while not input.eof_reached():
		var line = input.get_line()
		if line.empty():
			continue
		var parts = line.split(" ")
		var a = []
		for i in range(1, parts.size()):
			a.append(int(parts[i]))
		if parts[0] == "horde":
			out.store_line(JSON.print(_horde(a)))
		else:
			_profile(a)
			out.store_line(JSON.print(_summon(load(parts[0]))))
	out.close()
	quit()

func _horde(a):
	run.elites_spawn.clear()
	for i in range(1, a.size()):
		run.elites_spawn.append([a[i], 0, k.empty_hash])
	seed(a[0])
	run._add_more_horde_waves(9, 10, 1)
	run._add_more_horde_waves(11, 19, 2)
	var waves = []
	for i in range(a.size() - 1, run.elites_spawn.size()):
		waves.append(run.elites_spawn[i][0])
	return [waves, randi()]

func _profile(a):
	var keys = [k.stat_engineering_hash, k.structure_attack_speed_hash, k.structure_percent_damage_hash,
		k.structure_range_hash, k.stat_speed_hash, k.stat_range_hash, k.stat_percent_damage_hash,
		k.stat_melee_damage_hash, k.stat_ranged_damage_hash, k.stat_elemental_damage_hash,
		k.stat_beast_master_effect_hash, k.projectiles_hash, k.explosion_damage_hash]
	for i in keys.size():
		fx[keys[i]] = a[i]
	fx[k.weapon_scaling_stats_hash] = [[k.stat_ranged_damage_hash, a[13]]] if a[13] else []
	var weapons = run.get_player_weapons_ref(0)
	weapons.clear()
	if a.size() > 14:
		weapons.append(smg)
		if a[14] == 2:
			weapons.append(pistol)
	utils.reset_stat_cache(0)
	seed(4711)

func _stats(w):
	if w == null:
		return null
	var scaling = []
	for pair in w.scaling_stats:
		scaling.append([k.hash_to_string[pair[0]], pair[1]])
	return {"damage": w.damage, "cooldown": w.cooldown, "min_range": w.min_range,
		"range": w.max_range, "projectiles": w.get("nb_projectiles") if "nb_projectiles" in w else 0,
		"projectile_speed": w.get("projectile_speed") if "projectile_speed" in w else 0,
		"spread": w.get("projectile_spread") if "projectile_spread" in w else 0, "scaling_stats": scaling}

func _summon(e):
	if "auto_target_enemy" in e:
		return {"weapon": _stats(ws.init_ranged_stats(e.weapon_stats, 0, true)),
			"count": e.value, "auto_target": e.auto_target_enemy, "interval": e.cooldown}
	if e.scene == null:
		return null
	var node = e.scene.instance()
	node.player_index = 0
	var result = {"scene": e.scene.resource_path, "lifetime": node.get("lifetime")}
	if "spawn_cooldown" in e:
		var base = e.stats
		if node.get_script() == builder:
			var copied = builder.get_best_ranged_weapon(0)
			if copied:
				base = copied.stats
			base._late_init()
			base = builder.apply_scaling(base, builder.get_level(fx[k.structure_range_hash]))
		node._animation_player = node.get_node("AnimationPlayer")
		node.base_stats = base
		node.effects = e.effects
		node.is_pet = e.is_pet
		node.reload_data()
		result.weapon = _stats(node.stats)
		result.deferred_death = node.PENDING_DIE_DURATION
		result.spawn_interval = e.spawn_cooldown if e.is_pet else ws.apply_structure_attack_speed_effects(e.spawn_cooldown, 0)
		if node.has_method("_get_max_cooldown"):
			result.interval = node._get_max_cooldown()
			result.requires_target = not e.is_spawning
		if "nb_darts" in e:
			node.set_data(e)
			result.darts = node.nb_projectiles
		if "rotation_speed" in node:
			result.orbit = [node.distance, node.rotation_speed]
		if e.get("is_burning"):
			result.burn = node.stats.burning_data.damage
	else:
		result = _pet(node, e, result)
	node.free()
	return result

func _pet(node, e, result):
	var w = null
	if "default_weapon_data" in node:
		w = ws.init_ranged_stats(node._get_weapon_to_copy().stats, 0)
		node._is_ranged = true
	elif "weapon_stats" in node:
		w = ws.init_melee_pet_stats(node.weapon_stats, 0)
	elif "weapon_stats" in e:
		if e.is_structure:
			w = ws.init_structure_pet_stats(e.weapon_stats, 0)
		elif "nb_projectiles" in e.weapon_stats:
			w = ws.init_ranged_pet_stats(e.weapon_stats, 0)
		else:
			w = ws.init_melee_pet_stats(e.weapon_stats, 0)
	if "ranged_weapon_stats" in e or "explosion_effect" in e:
		# unit.gd:105, entity_spawner.gd:474. Unit.init draws even for zero speed variance.
		var variance = node.stats.speed_randomization * run.current_run_accessibility_settings.speed
		var _speed_roll = rand_range(-variance, variance)
		node._hitbox = node.get_node("Hitbox")
		node.update_data(e)
		w = node._current_weapon_stats
		if "ranged_weapon_stats" in e:
			result.secondary = _stats(node._current_ranged_weapon_stats)
			result.burn = node._current_burning_data.damage
			result.initial = node._current_ranged_cooldown
			result.trigger_radius = node.get_node("Enemy_detection/Collision").shape.radius
		else:
			result.secondary = _stats(node._current_explosion_weapon_stats)
			result.initial = node._current_ultime_cooldown
			result.jump_distance_squared = node.min_squared_distance_for_jump_attack
			result.charge_duration = node.charge_duration
	if "boosted_attack_speed_ratio" in node:
		result.boosted_interval = (w.cooldown / 2) * node.boosted_attack_speed_ratio
	result.weapon = _stats(w)
	node.reset_speed_stat()
	result.speed = node.get_move_speed()
	var target = node.get_node("TargetBehavior")
	var move = node.get_node("MovementBehavior")
	var script = target.get_script().resource_path.get_file()
	result.target = script
	result.exclude_elite = true if target.get("exclude_elite_and_boss_target") else false
	result.player_fallback = true if target.get("target_player_if_no_target") else false
	result.stop_close = true if move.get("stop_close_to_target") else false
	result.distance = move.get("distance_to_target")
	var zone = node.get_node_or_null("TargetBehavior/Range/CollisionShape2D")
	if zone == null:
		zone = node.get_node_or_null("TargetTriggerZone/CollisionShape2D")
	result.target_radius = zone.shape.radius if zone else 0
	return result
