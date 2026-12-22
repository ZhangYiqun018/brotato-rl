extends SceneTree

func _initialize():
	Input.set_mouse_mode(Input.MOUSE_MODE_HIDDEN)
	call_deferred("_run")

func _run():
	var progress = get_root().get_node("ProgressData")
	var service = get_root().get_node("ItemService")
	var zones = get_root().get_node("ZoneService")
	var run = get_root().get_node("RunData")
	var utils = get_root().get_node("Utils")
	var keys = get_root().get_node("Keys")
	get_root().get_node("DebugService").disable_saving = true
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	service.invalidate_characters_cache()
	var characters = {}
	for character in service.characters:
		characters[character.my_id] = character
	var source = File.new()
	var out = File.new()
	if source.open(OS.get_environment("BROTATO_ORACLE_IN"), File.READ) != OK or out.open(OS.get_environment("BROTATO_ORACLE_OUT"), File.WRITE) != OK:
		quit(2)
		return
	out.store_line(JSON.print([Engine.get_version_info().hash, progress.available_dlc_ids]))
	while not source.eof_reached():
		var line = source.get_line()
		if line.empty():
			continue
		var args = line.split(" ")
		var zone = int(args[1])
		run.current_zone = zone
		seed(int(args[4]))
		utils.set_rng_seed(int(args[4]))
		run.reset(false)
		run.add_character(characters["character_" + args[0]], 0)
		run.current_difficulty = int(args[2])
		run.constant_projectile = int(args[3])
		run.reset_elites_spawn()
		run.reset_events_nightmare()
		run.init_elites_spawn()
		run.init_events_nightmare()
		var difficulty = service.get_element(service.difficulties, keys.empty_hash, run.current_difficulty)
		for effect in difficulty.effects:
			effect.apply(0)
		run.init_bosses_spawn()
		var bosses = []
		for id in run.bosses_spawn:
			for boss in zones.get_bosses_from_zone(zone):
				if boss.my_id == id:
					bosses.append(boss.scene.resource_path)
		for base in [20, 20, 30]:
			run.init_elites_spawn(base, 0.0)
			run.init_events_nightmare(base)
		var elites = []
		for event in run.elites_spawn:
			var path = ""
			for elite in zones.get_elites_from_zone(zone):
				if elite.my_id_hash == event[2]:
					path = elite.scene.resource_path
			elites.append([event[0], event[1], path])
		var events = []
		for wave in range(1, 40):
			events.append(int(wave in run.events_fog_of_war) + 2 * int(wave in run.events_bullet_hell))
		out.store_line(JSON.print({"elites": elites, "nightmare": events, "bosses": bosses, "rng": [randi(), utils.randi()]}))
	out.close()
	quit()
