extends SceneTree

const CAPPED_STATS = ["stat_max_hp", "stat_speed", "stat_dodge", "stat_curse", "stat_crit_chance"]
var out := File.new()
var classes := {}
var fields
var run_data
var utils
var keys
var service

func _initialize():
	call_deferred("_run")

func _run():
	if out.open(OS.get_environment("BROTATO_ORACLE_OUT"), File.WRITE) != OK:
		quit(2)
		return
	for info in ProjectSettings.get_setting("_global_script_classes"):
		classes[info.path] = info["class"]
	fields = load(get_script().resource_path.get_base_dir() + "/weapon_fields.gd")
	var progress = get_root().get_node("ProgressData")
	service = get_root().get_node("ItemService")
	run_data = get_root().get_node("RunData")
	utils = get_root().get_node("Utils")
	keys = get_root().get_node("Keys")
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	service.invalidate_items_cache()
	service.invalidate_characters_cache()
	service.invalidate_weapons_cache()
	var items := {}
	for item in service.items:
		items[item.my_id] = item
	var ids = items.keys()
	ids.sort()
	out.store_line(JSON.print({"engine": Engine.get_version_info(), "items": ids, "dlcs": progress.available_dlc_ids}))
	var rng := RandomNumberGenerator.new()
	rng.seed = 1107
	var combos := []
	for i in range(200):
		var combo := []
		for j in range(rng.randi_range(3, 6)):
			combo.append(ids[rng.randi_range(0, ids.size() - 1)])
		combos.append(combo)
	combos.append(["item_ghost_outfit", "item_ghost_outfit", "item_handcuffs", "item_acid"])
	combos.append(["item_crystal", "item_crystal", "item_bait", "item_bait", "item_anvil", "item_anvil"])
	combos.append(["item_giant_belt", "item_giant_belt", "item_baby_squid", "item_baby_squid", "item_goldfish", "item_goldfish"])
	for character in service.characters:
		if not character.my_id in ["character_bull", "character_well_rounded"]:
			continue
		_case(character, items, [])
		for id in ids:
			_case(character, items, [id])
		for combo in combos:
			_case(character, items, combo)
	out.close()
	quit()

func _case(character, items, ids):
	seed(1)
	run_data.reset(false)
	run_data.add_character(character, 0)
	var start = "-"
	if run_data.some_player_has_weapon_slots() and character.starting_weapons.size() > 0:
		start = character.starting_weapons[0].my_id
		run_data.add_weapon(character.starting_weapons[0], 0, true)
	run_data.add_starting_items_and_weapons()
	run_data.current_difficulty = 6
	for id in ids:
		run_data.add_item(items[id], 0)
	utils.reset_stat_cache(0)
	var effects := {}
	var stats := {}
	var capped := {}
	var names := []
	for stat in service.stats:
		names.append(stat.stat_name)
	var raw = run_data.get_player_effects(0)
	for k in raw:
		var name = keys.hash_to_string.get(k, str(k))
		if typeof(raw[k]) in [TYPE_INT, TYPE_REAL, TYPE_ARRAY]:
			effects[name] = _plain(raw[k])
		if (name in names or name.begins_with("stat_")) and typeof(raw[k]) in [TYPE_INT, TYPE_REAL]:
			stats[name] = utils.get_stat(k, 0)
	for name in CAPPED_STATS:
		capped[name] = utils.get_capped_stat(keys.generate_hash(name), 0)
	var weapons := {}
	for w in run_data.get_player_weapons(0):
		weapons[w.my_id] = fields.dump(w.get_current_stats(0), keys, false)
	out.store_line(JSON.print({"character": character.my_id, "start": start, "items": ids,
		"effects": effects, "stats": stats, "capped": capped, "weapons": weapons}))

func _plain(v):
	if typeof(v) == TYPE_ARRAY:
		var a := []
		for x in v:
			a.append(_plain(x))
		return a
	if typeof(v) == TYPE_INT:
		return keys.hash_to_string.get(v, v)
	if typeof(v) == TYPE_OBJECT:
		var data = {"class": classes[v.get_script().resource_path]}
		if "value" in v:
			data.value = v.value
		if "scene" in v and v.scene != null:
			data.scene = v.scene.resource_path
		if "sub_effects" in v:
			data.sub_effects = _plain(v.sub_effects)
		return data
	return v
