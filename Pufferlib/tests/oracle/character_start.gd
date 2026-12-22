extends SceneTree
# Godot oracle: the run-start state of every selectable character, produced by the
# game's own selection path on the recovered project, one JSON line per character.
#   character_selection.gd:258-268  RunData.add_character, add_starting_items_and_weapons
#   weapon_selection.gd:172         the picked starting weapon (starting_weapons[0] here)
#   difficulty_selection.gd:91-96   current_difficulty, elites and nightmare init
# Run: godot --path <recovered> --no-window --disable-audio --script tests/oracle/character_start.gd
# Output: BROTATO_ORACLE_OUT (JSONL). BROTATO_ORACLE_DIFFICULTY (default 6).

# utils.gd:523-533: the stats get_capped_stat maps to a cap key.
const CAPPED_STATS := ["stat_max_hp", "stat_speed", "stat_dodge", "stat_curse", "stat_crit_chance"]

var out := File.new()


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
	items.invalidate_items_cache()
	items.invalidate_characters_cache()
	items.invalidate_weapons_cache()

	var stat_names := []
	for stat in items.stats:
		stat_names.push_back(stat.stat_name)

	emit({"metadata": {"engine": Engine.get_version_info(), "difficulty": difficulty,
		"dlcs": progress.available_dlc_ids, "characters": items.characters.size()}})
	for character in items.characters:
		run_data.reset(false)
		run_data.add_character(character, 0)
		if run_data.some_player_has_weapon_slots() and character.starting_weapons.size() > 0:
			run_data.add_weapon(character.starting_weapons[0], 0, true)
		run_data.add_starting_items_and_weapons()
		run_data.current_difficulty = difficulty
		utils.reset_stat_cache(0)
		var row := _dump(character, run_data, utils, keys, stat_names)
		row.slot_trace = _slot_trace(character.my_id, run_data, items, keys, utils)
		emit(row)
	out.close()
	quit(0)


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
	var weapons := []
	for w in run_data.get_player_weapons(0):
		weapons.push_back({"id": w.my_id, "tier": w.tier})
	var owned := []
	for it in run_data.get_player_items(0):
		owned.push_back(it.my_id)
	var starting := []
	for w in character.starting_weapons:
		starting.push_back(w.my_id)
	var limit = run_data.get_player_effect(keys.weapon_slot_hash, 0)
	return {"weapon_slots": player_effects[keys.weapon_slot_hash], "weapon_slot_limit": limit,
		"character": character.my_id, "starting_weapons": starting, "weapons": weapons,
		"items": owned, "stats": stats, "capped": capped, "effects": effects,
		"banned_items": character.banned_items, "banned_item_groups": character.banned_item_groups,
		"banned_upgrades": character.banned_upgrades, "banned_meca_stats": character.banned_meca_stats,
		"banned_consumables": character.banned_consumables, "wanted_tags": character.wanted_tags}


# Effect values are hashes, numbers and nested arrays of both; hashes are written as
# their key names so the comparison reads them the way the extractors do.
func _plain(v, keys):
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
