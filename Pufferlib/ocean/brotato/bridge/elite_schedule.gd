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
	var progress = root.get_node("ProgressData")
	var items = root.get_node("ItemService")
	var run = root.get_node("RunData")
	var utils = root.get_node("Utils")
	var keys = root.get_node("Keys")
	root.get_node("DebugService").disable_saving = true
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	items.invalidate_items_cache()
	items.invalidate_characters_cache()
	items.invalidate_weapons_cache()
	var scepter = items.get_element_safe(items.weapons, "weapon_ghost_scepter_1")
	var first := int(OS.get_environment("BROTATO_ORACLE_FIRST"))
	var count := int(OS.get_environment("BROTATO_ORACLE_COUNT"))
	if count <= 0:
		quit(2)
		return
	var bull := OS.get_environment("BROTATO_ORACLE_BULL") == "1"
	var character = items.get_element_safe(items.characters, "character_bull" if bull else "character_demon")
	for s in range(first, first + count):
		seed(s)
		utils.set_rng_seed(s)
		run.current_zone = 0
		run.reset(false)
		run.is_endless_run = not bull
		run.add_character(character, 0)
		if not bull:
			run.add_weapon(scepter, 0, true)
		run.add_starting_items_and_weapons()
		run.current_difficulty = 5 if bull else 6
		run.reset_elites_spawn()
		run.init_elites_spawn()
		var events := []
		for event in run.elites_spawn:
			events.append([event[0], event[1], keys.hash_to_string.get(event[2], "")])
		var bosses = run.get_bosses_to_spawn(true) if bull else []
		out.store_line(JSON.print({"seed": s, "events": events, "bosses": bosses,
				"global_next": randi(), "utils_next": utils.randi()}))
	out.close()
	quit(0)
