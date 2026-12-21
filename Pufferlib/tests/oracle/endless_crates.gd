extends SceneTree

func _initialize() -> void:
	Input.set_mouse_mode(Input.MOUSE_MODE_HIDDEN)
	call_deferred("_run")

func _run() -> void:
	var out := File.new()
	if out.open(OS.get_environment("BROTATO_ORACLE_OUT"), File.WRITE) != OK:
		quit(2)
		return
	var root := get_root()
	var run = root.get_node("RunData")
	var utils = root.get_node("Utils")
	var items = root.get_node("ItemService")
	var keys = root.get_node("Keys")
	var debug = root.get_node("DebugService")
	debug.disable_saving = true
	debug.invulnerable = true
	var progress = root.get_node("ProgressData")
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	items.invalidate_characters_cache()
	items.invalidate_weapons_cache()
	run.current_zone = 0
	run.reset(false)
	run.is_endless_run = true
	run.add_character(items.get_element_safe(items.characters, "character_demon"), 0)
	run.add_weapon(items.get_element_safe(items.weapons, "weapon_ghost_scepter_1"), 0, true)
	run.add_starting_items_and_weapons()
	run.current_difficulty = 6
	items.init_unlocked_pool()
	for effect in items.get_element_safe(items.difficulties, "", 6).effects:
		if effect != null:
			effect.apply(0)
	var tree = load("res://entities/units/neutral/tree.tscn").instance()
	var luck = utils.get_stat(keys.stat_luck_hash, 0) / 100.0
	var bonus = run.sum_all_player_effects(keys.crate_chance_hash) / 100.0
	for w in [20, 21, 25, 30]:
		run.current_wave = w
		for prior in [0, 1]:
			# main.gd:704–715，以同波已生成宝箱数为条件。
			var chance = tree.stats.item_drop_chance * (1.0 + luck) / (1.0 + prior)
			chance += chance * bonus
			var crates := 0
			var fruit := 0
			for i in range(16384):
				var trial = w * 100000 + prior * 20000 + i
				seed(trial)
				utils.set_rng_seed(trial)
				var item = items.get_consumable_to_drop(tree, chance)
				if item == null:
					continue
				if item.my_id_hash == keys.consumable_item_box_hash:
					crates += 1
				else:
					fruit += 1
			out.store_line(JSON.print([w, prior, 16384, crates, fruit, luck, bonus, run.invulnerable]))
	tree.free()
	out.close()
	quit(0)
