extends SceneTree

const CAPPED_STATS := ["stat_max_hp", "stat_speed", "stat_dodge", "stat_curse", "stat_crit_chance"]

var out := File.new()
var probe


func _initialize() -> void:
	call_deferred("_run")


func _run() -> void:
	var path := OS.get_environment("BROTATO_ORACLE_OUT")
	if path == "" or out.open(path, File.WRITE) != OK:
		printerr("character_start: BROTATO_ORACLE_OUT must name a writable file")
		quit(2)
		return
	var difficulty := int(OS.get_environment("BROTATO_ORACLE_DIFFICULTY")) if OS.get_environment("BROTATO_ORACLE_DIFFICULTY") != "" else 6
	var root := get_root()
	var progress = root.get_node("ProgressData")
	var items = root.get_node("ItemService")
	var run_data = root.get_node("RunData")
	var utils = root.get_node("Utils")
	var keys = root.get_node("Keys")

	# Headless runs have no Steam ownership check (progress_data.gd:546), so every DLC
	# the build ships is made available, as it is for an owner of both DLCs.
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	progress.refresh_active_update_data()
	items.invalidate_items_cache()
	items.invalidate_characters_cache()
	items.invalidate_weapons_cache()

	for it in items.items:
		progress.items_unlocked.append(it.my_id_hash)
	for w in items.weapons:
		progress.weapons_unlocked.append(w.weapon_id_hash)
	for u in items.upgrades:
		progress.upgrades_unlocked.append(u.upgrade_id_hash)
	probe = load(path.get_base_dir() + "/service.gd").new()
	probe.base_game_item_set = items.base_game_item_set
	probe.update_data_list = items.update_data_list
	var stat_names := []
	for stat in items.stats:
		stat_names.push_back(stat.stat_name)

	emit({"metadata": {"engine": Engine.get_version_info(), "difficulty": difficulty,
		"dlcs": progress.available_dlc_ids, "characters": items.characters.size()}})
	for character in items.characters:
		_start(character, run_data, utils, difficulty, 1, 0)
		var row := _dump(character, run_data, utils, keys, stat_names)
		# brick_effect_0.tres:16，砖块在战斗中随机损坏会改变商店同类武器权重。
		if row.weapons and row.weapons[0].id == "weapon_brick_1":
			_start(character, run_data, utils, difficulty, 1, 1)
		row.shop_weapon = run_data.get_player_weapons(0)[0].my_id if row.weapons else "-"
		run_data.reset_elites_spawn()
		run_data.init_elites_spawn()
		run_data.init_events_nightmare()
		run_data.enabled_dlcs = progress.available_dlc_ids.duplicate()
		run_data.active_update_data_ids = progress.active_update_data.duplicate()
		run_data.active_dlc_stats = progress.active_dlc_stats.duplicate()
		items.init_unlocked_pool()
		probe._tiers_data = items._tiers_data
		row.upgrades = []
		for tier in 4:
			var choices = []
			for u in items._tiers_data[tier][4]:
				if not items.is_upgrade_in_banned_items(character.banned_upgrades, u):
					choices.append(u.effects[0].key)
			choices.sort()
			row.upgrades.append(choices)
		for effect in items.get_element(items.difficulties, keys.empty_hash, difficulty).effects:
			effect.apply(0)
		run_data.players_data[0].uses_ban = true
		run_data.players_data[0].remaining_ban_token = run_data.BAN_MAX_TOKEN
		run_data.init_bosses_spawn()
		run_data.invulnerable = true
		change_scene("res://main.tscn")
		for frame in 3000:
			yield(self, "idle_frame")
			if not current_scene:
				continue
			if current_scene.filename == run_data.get_shop_scene_path():
				break
			if frame == 0:
				# main.gd:1767–1780，首波材料在玩家进入场景后才结算。
				row.gold = run_data.get_player_gold(0)
				var player = current_scene._players[0]
				var live = player.current_stats
				row.live = [live.health, player.max_stats.health, live.armor, live.dodge, live.speed, player._hit_protection, player._health_regen_timer.wait_time]
				var size = root.get_node("ZoneService").get_current_zone_rect().size
				var zones = 0
				for behavior in current_scene._effect_behaviors.get_children():
					if "poacher_zones" in behavior:
						zones += behavior.poacher_zones.size()
				row.terrain = [size.x, size.y, current_scene._dig_sites_container.get_child_count(), zones]
				row.weapon_runtime = []
				for w in player.current_weapons:
					var basis = min(w.current_stats.cooldown, 180)
					var jitter = w.get_max_rand_cooldown(basis)
					row.weapon_runtime.append([w.next_attack_type if "next_attack_type" in w else -1,
						max(1, basis - jitter), basis + jitter, w._current_cooldown])
				row.mapping = run_data.time_shifter_wave_mapping.values()
				row.fog = [current_scene._is_fog_wave, run_data.get_player_effect(keys.stat_fog_visibility_hash, 0)]
			var ui = current_scene._upgrades_ui
			if ui._player_is_choosing[0]:
				var panel = ui._get_player_container(0)
				if panel.is_showing_item():
					ui._on_discard_button_pressed(panel._item_data, 0)
				else:
					ui._on_choose_button_pressed(panel._old_upgrades[0], 0)
		if not current_scene or current_scene.filename != run_data.get_shop_scene_path():
			printerr("Missing shop ", character.my_id)
			quit(3)
			return
		row.shop = _shop(run_data, items, keys, utils, current_scene)
		current_scene.queue_free()
		yield(self, "idle_frame")
		_start(character, run_data, utils, difficulty, 1, 0)
		row.slot_trace = _slot_trace(character.my_id, run_data, items, keys, utils)
		row.curse_rolls = []
		if row.cursed_items:
			for i in 64:
				_start(character, run_data, utils, difficulty, i + 101, 0)
				row.curse_rolls.append(run_data.get_player_effect(keys.curse_locked_items_hash, 0))
		emit(row)
	probe.free()
	out.close()
	quit(0)


func _start(character, run_data, utils, difficulty, start_seed, choice):
	seed(start_seed)
	utils.set_rng_seed(start_seed)
	run_data.reset(false)
	run_data.add_character(character, 0)
	if run_data.some_player_has_weapon_slots() and character.starting_weapons.size() > 0:
		run_data.add_weapon(character.starting_weapons[choice], 0, true)
	run_data.add_starting_items_and_weapons()
	run_data.current_difficulty = difficulty
	utils.reset_stat_cache(0)


func _shop(run, items, keys, utils, shop):
	var fx = run.get_player_effects(0)
	var result = {"wave": run.current_wave, "pools": {}, "slots": shop._shop_items[0].size(),
		"reroll": shop._reroll_price[0], "free": shop._free_rerolls[0], "steals": shop._item_steals[0],
		"tokens": run.players_data[0].remaining_ban_token, "locked": run.get_player_locked_shop_items(0).size(),
		"rules": {}, "prices": {}, "offers": [], "lockable": [], "initial_kinds": []}
	for entry in shop._shop_items[0]:
		result.initial_kinds.append(entry[0].my_id.split("_")[0])
	for key in ["items_price", "weapons_price", "reroll_price", "inflation_modifier", "hp_shop",
		"minimum_weapons_in_shop", "effect_no_weapon_in_shop", "no_melee_weapons", "no_ranged_weapons",
		"min_weapon_tier", "max_weapon_tier", "no_duplicate_weapons", "disable_item_locking",
		"lock_current_weapons", "destroy_weapons", "boosted_wanted_item_tag"]:
		result.rules[key] = fx[keys.generate_hash(key)]
	var container = shop._get_shop_items_container(0)
	for i in result.slots:
		result.lockable.append(container.get_shop_item_node(i)._lock_button.visible)
	var node = container.get_shop_item_node(0)
	for it in items.items + items.weapons:
		var price = items.get_value(run.current_wave, it.value, 0, true, it in items.weapons, it.my_id_hash)
		result.prices[it.my_id] = node._to_shop_currency(price)
	var args = items.GetRandItemForWaveArgs.new()
	args.owned_and_shop_items = run.get_player_items(0)
	for tier in 4:
		args.fixed_tier = tier
		# item_service.gd:427–447，随机拾取可能使双侧在波末进入不同阵营。
		result.evolution = fx[keys.stat_evolution_hash]
		for context in ["actual", "-3", "-2", "2", "3"]:
			fx[keys.stat_evolution_hash] = result.evolution if context == "actual" else int(context)
			for wanted in 2:
				probe.wanted = wanted == 1
				var pool = probe.probe_pool(run.current_wave, 0, 1, args)
				result.pools[context + ":item" + str(wanted) + str(tier)] = _ids(pool[0])
		fx[keys.stat_evolution_hash] = result.evolution
		probe.preference = 1.0
		var weapons = probe.probe_pool(run.current_wave, 0, 2, args)
		result.pools["weapon" + str(tier)] = _ids(weapons[1])
	for sample in 96:
		seed(1009 + sample * 7919)
		utils.set_rng_seed(1009 + sample * 7919)
		shop.fill_shop_items([], 0, true)
		var offers = []
		for entry in shop._shop_items[0]:
			var it = entry[0]
			offers.append([it.my_id, it.tier, it.is_cursed, it.is_meca, it.is_mutant])
		result.offers.append(offers)
	return result


func _ids(pool):
	var ids = []
	for it in pool:
		ids.append(it.my_id)
	ids.sort()
	return ids


func _slot_trace(id, run, items, keys, utils) -> Array:
	var trace := []
	if not id in ["character_baby", "character_multitasker", "character_survivor"]:
		return trace
	items.init_unlocked_pool()
	if id == "character_baby":
		for level in range(2, 26):
			var offers = items.get_upgrades(level, 4, [], 0)
			if offers.size() == 1:
				run.add_upgrade(offers[0], 0)
			trace.append([offers.size(), run.get_player_effect(keys.weapon_slot_hash, 0)])
		return trace
	var weapon = run.get_player_weapons(0)[0]
	var box = load("res://items/consumables/item_box/item_box_data.tres")
	for i in 24:
		if not run.has_weapon_slot_available(weapon, 0):
			break
		if id == "character_survivor":
			weapon = items.process_item_box(box, 1, 0)
			if not items.is_weapon_id(weapon.weapon_id_hash):
				return [["invalid crate"]]
		run.add_weapon(weapon, 0)
		utils.reset_stat_cache(0)
		var dmg = utils.get_stat(keys.stat_percent_damage_hash, 0) if id == "character_multitasker" else 0
		trace.append([run.get_player_weapons(0).size(), run.get_free_weapon_slots(0), dmg])
	return trace


func _dump(character, run_data, utils, keys, stat_names: Array) -> Dictionary:
	var stats := {}
	var capped := {}
	var player_effects: Dictionary = run_data.get_player_effects(0)
	var names := stat_names.duplicate()
	# Stats with no StatData row (stat_curse, stat_evolution, ...) live only in the effects.
	for k in player_effects:
		var key: String = keys.hash_to_string.get(k, "")
		if key.begins_with("stat_") and not key in names and typeof(player_effects[k]) in [TYPE_INT, TYPE_REAL]:
			names.push_back(key)
	for name in names:
		var hsh: int = keys.generate_hash(name)
		# DLC-only stats are absent from the effects of a run without that stat active.
		if not player_effects.has(hsh):
			continue
		stats[name] = utils.get_stat(hsh, 0)
		if name in CAPPED_STATS:
			capped[name] = utils.get_capped_stat(hsh, 0)
	var effects := {}
	for k in player_effects:
		effects[keys.hash_to_string.get(k, str(k))] = _plain(player_effects[k], keys)
	for name in ["pets", "structures", "convert_bonus_gold", "fire_explosion", "explode_on_overkill",
			"explode_on_consumable", "explode_on_consumable_burning"]:
		var values = []
		for e in player_effects[keys.generate_hash(name)]:
			values.append(e.scene.resource_path if name in ["pets", "structures"] else e.value)
		effects[name] = values
	var weapons := []
	for w in run_data.get_player_weapons(0):
		weapons.push_back({"id": w.my_id, "tier": w.tier, "cursed": w.is_cursed, "meca": w.is_meca})
	var owned := []
	for it in run_data.get_player_items(0):
		owned.push_back(it.my_id)
	var starting := []
	for w in get_root().get_node("ItemService").get_ordered_starting_weapons(character.starting_weapons):
		starting.append([w.my_id, w.type])
	var links = {}
	var linked = get_root().get_node("LinkedStats")
	for link in effects.stat_links:
		links[link[0]] = linked.get_stat(keys.generate_hash(link[0]), 0)
	var curse_factor = 0.0
	var cursed = []
	var mutant = []
	for it in run_data.get_player_items(0):
		if it.is_cursed:
			cursed.append(it.my_id)
			curse_factor = max(curse_factor, it.curse_factor)
		if it.is_mutant: mutant.append(it.my_id)
	var sets = {}
	for pair in run_data.players_data[0].active_set_effects:
		var id = keys.hash_to_string[pair[0]]
		var data = get_root().get_node("ItemService").get_set(pair[0])
		for i in data.set_bonuses.size():
			if pair[1] in data.set_bonuses[i]: sets[id] = i
	var rows = []
	var mods = []
	for e in character.effects:
		if e.get_script().resource_path.ends_with("/stat_gains_modification_effect.gd"):
			var extra = false
			for stat in e.stats_modified:
				if stat.begins_with("stat_"):
					mods.append([stat, 1, e.value])
				else:
					extra = true
			if not extra: continue
		if e.get_script().resource_path in ["res://items/global/effect.gd", "res://items/global/null_effect.gd"] and e.key.begins_with("stat_") and e.storage_method == 0:
			mods.append([e.key, 0, e.value])
			continue
		rows.append([e.key, e.custom_key, e.value])
	var conversions = []
	for bucket in ["convert_stats_end_of_wave", "convert_stats_half_wave"]:
		for e in player_effects[keys.generate_hash(bucket)]:
			conversions.append([e.key, e.to_stat, e.pct_converted, e.value, e.to_value])
	var explode = []
	for e in player_effects[keys.generate_hash("explode_on_hit")]:
		var st = e.stats
		explode = [e.scale_with_missing_health, st.damage, st.max_range, e.chance, e.scale, st.crit_chance, st.crit_damage, st.scaling_stats[0][1]]
	var puddle = []
	for e in player_effects[keys.generate_hash("fire_puddle_on_burning_death")]:
		puddle = [e.chance, e.burning_data.damage]
	var burn = player_effects[keys.generate_hash("burn_chance")]
	var burn_damage = 0
	if burn.chance > 0:
		var base = load("res://effects/burning_data.gd").new()
		burn_damage = get_root().get_node("WeaponService").init_burning_data(base, 0).damage
	var limit = run_data.get_player_effect(keys.weapon_slot_hash, 0)
	var data = run_data.players_data[0]
	var applied = []
	for bucket in [data.unique_effects, data.additional_weapon_effects, data.tier_i_weapon_effects, data.tier_iv_weapon_effects]:
		applied.append_array(_plain(bucket, keys))
	var counts = [run_data.get_unique_weapon_ids(0).size(), weapons.size(), 0, 0]
	for w in weapons:
		if w.tier == 0: counts[2] += 1
		if w.tier == 3: counts[3] += 1
	var temporary = {}
	for k in get_root().get_node("TempStats").player_stats[0]:
		var amount = get_root().get_node("TempStats").player_stats[0][k]
		if amount != 0: temporary[keys.hash_to_string[k]] = amount
	var counters = [run_data.steps_taken_this_wave[0], run_data.total_bonus_gold, data.meca_parts,
		data.pending_mutations, run_data.mutation_fruit_misses, run_data.meca_parts_drop_misses, data.curse_locked_shop_items_pity]
	return {"curse_factor": curse_factor, "applied": applied, "counts": counts, "temporary": temporary, "counters": counters, "mods": mods, "rows": rows, "sets": sets, "links": links,
		"hp": run_data.get_player_max_health(0), "xp_need": run_data.get_next_level_xp_needed(0),
		"level": run_data.get_player_level(0),
		"free_slots": run_data.get_free_weapon_slots(0), "puddle": puddle,
		"cursed_items": cursed, "mutant_items": mutant, "conversions": conversions, "explode": explode,
		"burn": [burn.chance, burn.damage, burn.duration, burn_damage], "weapon_slots": player_effects[keys.weapon_slot_hash], "weapon_slot_limit": limit,
		"character": character.my_id, "starting_weapons": starting, "weapons": weapons,
		"items": owned, "stats": stats, "capped": capped, "effects": effects,
		"banned_items": character.banned_items, "banned_item_groups": character.banned_item_groups,
		"banned_upgrades": character.banned_upgrades, "banned_meca_stats": character.banned_meca_stats,
		"banned_consumables": character.banned_consumables, "wanted_tags": character.wanted_tags}


# Effect values are hashes, numbers and nested arrays of both; hashes are written as
# their key names so the comparison reads them the way the extractors do.
func _plain(v, keys):
	if typeof(v) == TYPE_DICTIONARY:
		var d = {}
		for k in v:
			d[str(k)] = _plain(v[k], keys)
		return d
	if typeof(v) == TYPE_ARRAY:
		var a := []
		for x in v:
			a.push_back(_plain(x, keys))
		return a
	if typeof(v) == TYPE_INT and keys.hash_to_string.has(v):
		return keys.hash_to_string[v]
	if typeof(v) in [TYPE_INT, TYPE_REAL, TYPE_BOOL, TYPE_STRING]:
		return v
	return str(v)


func emit(row: Dictionary) -> void:
	out.store_line(JSON.print(row))
