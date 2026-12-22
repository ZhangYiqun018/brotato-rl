extends Reference

const FIELDS = ["spawn_timing", "spawn_chance", "repeating", "repeating_interval",
	"reduce_repeating_interval", "min_repeating_interval", "area", "spawn_edge_of_map",
	"spawn_edge_of_map_together", "spawn_at_player_vertically", "spawn_dist_away_from_edges",
	"is_neutral", "is_boss", "is_horde", "is_loot", "prevent_if_elite", "prevent_if_horde",
	"min_difficulty", "max_difficulty", "min_wave", "max_wave"]
var danger
var modifier
var trees

func _unit(u, loot):
	var counts = []
	for n in [u.min_number, u.max_number]:
		var count = float(n)
		if u.type == 1 and not loot:
			count = max(1.0, count + count * modifier)
		elif u.type == 2:
			count += trees
		counts.append(count)
	return {"scene": u.unit_scene.resource_path if u.unit_scene else "", "type": u.type,
		"min_number": u.min_number, "max_number": u.max_number, "spawn_chance": u.spawn_chance,
		"distance": u.additional_min_distance_from_player, "counts": counts}

func _group(g):
	var data := {}
	for k in FIELDS:
		data[k] = g.get(k)
	data.units = []
	for u in g.wave_units_data:
		data.units.append(_unit(u, g.is_loot))
	var enabled = danger >= g.min_difficulty and danger <= g.max_difficulty
	data.enabled = [enabled, enabled and not g.prevent_if_elite, enabled and not g.prevent_if_horde]
	return data

func _groups(groups):
	var rows := []
	for g in groups:
		rows.append(_group(g))
	return rows

func _roster(entries):
	var rows := []
	for entry in entries:
		rows.append(entry.resource_path)
	return rows

func dump(ctx, zone):
	var run = ctx.run
	danger = run.current_difficulty
	modifier = run.sum_all_player_effects(ctx.keys.number_of_enemies_hash) / 100.0
	trees = run.sum_all_player_effects(ctx.keys.trees_hash)
	var data = {"waves": [], "elites": [], "bosses": [], "forced": "", "generated": [],
		"all": _groups(zone.groups_data_in_all_waves), "loot": _groups(zone.loot_alien_groups),
		"horde": _groups(zone.horde_groups), "elite": _group(load("res://zones/common/elite/group_elite.tres")),
		"dlc": [], "elite_count": run.get_nb_elites_per_batch(), "modifier": modifier,
		"endless": _roster(zone.endless_nightmare_enemy_scenes if danger > 5 else zone.endless_enemy_scenes),
		"group_template": _groups(ctx.zones.endless_groups), "unit_template": []}
	# run_data.gd:1126-1162
	data.events = [[11, 12, 0.4], [14, 15, 0.4], [17, 18, 0.0]]
	# zone_service.gd:182-188
	data.random = [0.5, 0.5, 200, 300, 6, 8]
	for u in ctx.zones.endless_unit_groups:
		data.unit_template.append(_unit(u, false))
	for id in ctx.progress.dlc_ids:
		for g in ctx.service.get_dlc_data_by_id(id).groups_in_all_zones:
			if g.required_dlc_stat == "" or ctx.progress.active_dlc_stats.has(g.required_dlc_stat):
				data.dlc.append(_group(g))
	var camps = [zone.elites, zone.meca_elites, zone.mutant_elites]
	for i in range(camps.size()):
		for elite in camps[i]:
			data.elites.append([elite.scene.resource_path, i])
	var double_boss = run.sum_all_player_effects(ctx.keys.double_boss_hash) > 0
	data.boss_count = run.get_bosses_to_spawn(double_boss).size()
	for boss in zone.bosses:
		data.bosses.append(boss.scene.resource_path)
		if not double_boss and boss.force_single_boss:
			data.forced = boss.scene.resource_path
	for wave in zone.waves_data:
		data.waves.append({"duration": wave.wave_duration, "max_enemies": wave.max_enemies,
			"holes": wave.spawn_holes, "groups": _groups(wave.groups_data),
			"conditional": wave.conditional_groups_data.size()})
	run.is_endless_run = true
	for n in range(21, 61):
		run.current_wave = n
		var wave = ctx.zones.get_wave_data(zone.my_id, n)
		var base = -1
		for i in range(zone.waves_data.size()):
			if zone.waves_data[i].groups_data[0] == wave.groups_data[0]:
				base = i
				break
		var extra = []
		for i in range(zone.waves_data[base].groups_data.size(), wave.groups_data.size()):
			var g = wave.groups_data[i]
			var low = g.wave_units_data[0].min_number
			# zone_service.gd:193-194
			extra.append([g.spawn_timing, low, 2 * low - 1, 2 * low])
		data.generated.append([base, wave.wave_duration, int(wave.max_enemies),
			run.get_additional_elites_endless().size(), extra])
	data.fired = _fired(ctx, zone)
	return data

func _fired(ctx, zone):
	ctx.run.current_wave = 101
	ctx.run.active_update_data_ids = ctx.progress.dlc_ids.duplicate()
	var wave = ctx.zones.get_wave_data(zone.my_id, ctx.run.current_wave)
	var manager = load("res://zones/wave_manager.gd").new()
	var timer := Timer.new()
	timer.wait_time = wave.wave_duration
	manager.init(timer, zone, wave)
	var groups = wave.groups_data.duplicate()
	manager._last_time_checked = 1
	manager._physics_process(0.0)
	var fired = []
	for g in groups:
		fired.append(not wave.groups_data.has(g))
	timer.free()
	manager.free()
	return fired
