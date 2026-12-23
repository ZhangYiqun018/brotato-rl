extends SceneTree

var run
var keys
var service
var progress
var utils
var probe
var main
var shop
var fees
var player
var data
var fx
var chars = {}
var items = {}
var weapons = {}
var enemies = {}
var buffer = StreamPeerBuffer.new()

func _initialize():
	call_deferred("_run")

func _run():
	var input = File.new()
	var out = File.new()
	var path = OS.get_environment("BROTATO_ORACLE_IN")
	if input.open(path, File.READ) != OK or out.open(OS.get_environment("BROTATO_ORACLE_OUT"), File.WRITE) != OK:
		quit(2)
		return
	run = get_root().get_node("RunData")
	keys = get_root().get_node("Keys")
	service = get_root().get_node("ItemService")
	progress = get_root().get_node("ProgressData")
	utils = get_root().get_node("Utils")
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	progress.refresh_active_update_data()
	service.invalidate_characters_cache()
	service.invalidate_items_cache()
	service.invalidate_weapons_cache()
	for c in service.characters:
		chars[c.my_id] = c
	for it in service.items:
		items[it.my_id] = it
		progress.items_unlocked.append(it.my_id_hash)
	for w in service.weapons:
		weapons[w.my_id] = w
		progress.weapons_unlocked.append(w.weapon_id_hash)
	for u in service.upgrades:
		progress.upgrades_unlocked.append(u.upgrade_id_hash)
	var dir = path.get_base_dir() + "/"
	probe = load(dir + "service.gd").new()
	probe.base_game_item_set = service.base_game_item_set
	probe.update_data_list = service.update_data_list
	shop = load(dir + "shop.gd").new()
	fees = load(dir + "fees.gd").new()
	main = Node.new()
	get_root().add_child(main)
	current_scene = main
	main.set_script(load(dir + "loot.gd"))
	main._entity_spawner = load("res://global/entity_spawner.gd").new()
	main._harvesting_timer = Timer.new()
	main.add_child(main._harvesting_timer)
	main._floating_text_manager = load("res://visual_effects/floating_text/floating_text_manager.gd").new()
	out.store_line(JSON.print({"hash":Engine.get_version_info().hash,"dlcs":progress.available_dlc_ids}))
	while not input.eof_reached():
		var line = input.get_line()
		if line.empty():
			continue
		var parts = line.split(" ")
		var a = []
		for i in range(2, parts.size()):
			a.append(int(parts[i]))
		var disabled = a[2] if parts[0] == "pools" else 0
		progress.deactivated_update_data.clear()
		if disabled & 1:
			progress.deactivated_update_data.append("abyssal_terrors")
		if disabled & 2:
			progress.deactivated_update_data.append("primal_dread")
		run.reset(false)
		run.current_wave = a[0]
		run.current_difficulty = a[1]
		run.add_character(chars["character_" + parts[1]], 0)
		data = run.players_data[0]
		fx = data.effects
		utils.reset_stat_cache(0)
		var result
		match parts[0]:
			"reroll": result = _reroll(a, load(dir + "rl_progress.gd").new())
			"tiers": result = _tiers(a)
			"prices": result = _prices(a)
			"pools": result = _pools(a)
			"loot": result = _loot(a)
			"tokens": result = _tokens(a)
		out.store_line(JSON.print(result))
	out.close()
	shop.free()
	fees.free()
	probe.free()
	quit()

func _reroll(a, bridge):
	var ui = load("res://ui/menus/ingame/upgrades_ui.tscn").instance()
	main.add_child(ui)
	var container = ui._get_player_container(0)
	data.gold = a[3]
	seed(a[2])
	container.show_upgrades_for_level(a[4])
	var result = {}
	for step in range(3):
		if step > 0:
			container._on_ButtonDelayTimer_timeout()
			var before = bridge.level_up_snapshot(ui)
			var action = bridge.level_up_action(ui, 4)
			if action.ok:
				if not bridge.verify_level_up(ui, before, action.kind).applied:
					return {}
				if bridge.level_up_action(ui, 4).get("error") != "level_up_button_delay_active":
					return {}
			elif action.error != "level_up_reroll_insufficient_gold":
				return {}
		result[str(step)] = [data.gold, container._reroll_count, container._reroll_price]
		var row = []
		for upgrade in bridge.level_up_offers(ui):
			row.append(upgrade.effects[0].key)
			row.append(str(upgrade.tier))
		result[str(step) + "offers"] = row
	ui.free()
	return result

func _bits(value):
	buffer.seek(0)
	buffer.put_double(value)
	buffer.seek(0)
	return buffer.get_64()

func _table(values):
	var result = []
	for x in values:
		result.append(_bits(x))
	return result

func _tiers(a):
	var level = a[0]
	fx[keys.stat_luck_hash] = a[2]
	utils.reset_stat_cache(0)
	probe._tiers_data = service._tiers_data
	probe.tier_only = true
	probe.draw = 2.0
	probe.probe_tier(level, 0)
	var limits = probe.cuts.duplicate()
	var args = service.GetRandItemForWaveArgs.new()
	var result = {}
	var slots = load("res://singletons/item_service_get_shop_items_args.gd").new([[]], 0)
	slots.count = 4
	probe.roll = false
	var low = probe.probe_shop(level, 0, slots)
	probe.roll = true
	var high = probe.probe_shop(level, 0, slots)
	var tables = {}
	for key in ["item", "weapon", "box", "legendary", "upgrade"]:
		tables[key] = [0.0,0.0,0.0,0.0]
	var prev = 0.0
	for i in [3,2,1,0]:
		var mass = limits[i] - prev
		probe.draw = (prev + limits[i]) / 2.0
		prev = limits[i]
		if mass == 0:
			continue
		args.increase_tier = a[3]
		tables.item[probe.probe_pool(level, 0, 1, args)[0]] += mass
		tables.weapon[probe.probe_pool(level, 0, 2, args)[0]] += mass
		args.increase_tier = 0
		tables.box[probe.probe_pool(level, 0, 1, args)[0]] += mass
		args.fixed_tier = 3
		tables.legendary[probe.probe_pool(level, 0, 1, args)[0]] += mass
		args.fixed_tier = -1
		tables.upgrade[probe.probe_upgrade(level, 0)] += mass
	for key in tables:
		result[key] = _table(tables[key])
	for i in 4:
		var p = float(low[i] == 2) if low[i] == high[i] else service.CHANCE_WEAPON
		var row = [p]
		for tier in 4:
			row.append(p * tables.weapon[tier] + (1.0 - p) * tables.item[tier])
		result["slot" + str(i)] = _table(row)
	return result

func _prices(a):
	var difficulty = service.get_element(service.difficulties, keys.empty_hash, a[1])
	for effect in difficulty.effects:
		effect.apply(0)
	for _i in a[2]:
		run.add_item(items.item_coupon, 0)
	fx[keys.weapons_price_hash] += a[3]
	fx[keys.recycling_gains_hash] += a[4]
	fx[keys.reroll_price_hash] += a[5]
	fx[keys.free_rerolls_hash] += a[6]
	fx[keys.item_box_recycling_gains_hash] = 50
	var result = {}
	for it in items.values() + weapons.values():
		var weapon = weapons.has(it.my_id)
		var price = service.get_value(a[0], it.value, 0, true, weapon, it.my_id_hash)
		var value = service.get_recycling_value(a[0], it.value, 0, weapon)
		result[it.my_id] = [shop._to_shop_currency(price), shop.recycle(it) if weapon else value, service.get_item_box_recycling_value(a[0], it.value, 0, weapon)]
	fees._free_rerolls[0] = fx[keys.free_rerolls_hash]
	fees._initial_free_rerolls[0] = fees._free_rerolls[0]
	fees._has_bonus_free_reroll[0] = bool(a[7])
	fees._paid_reroll_count[0] = 0
	fees._reroll_count[0] = 0
	fees._reroll_price[0] = service.get_reroll_price(a[0], 0, 0)[0]
	var prices = []
	for i in 12:
		prices.append(fees.current(0))
		prices.append(service.get_reroll_price(a[0], i, 0)[0])
		fees.advance(0)
		prices.append(fees._free_rerolls[0])
		prices.append(fees._paid_reroll_count[0])
	result.rerolls = prices
	data.gold = 500
	data.remaining_ban_token = 1
	run.lock_player_shop_item(items.item_acid, a[0], 0)
	var locked = run.get_player_locked_shop_items(0)[0]
	result.locked = [data.gold, data.remaining_ban_token, locked[1]]
	shop.item_data = items.item_acid
	shop.probe_ban()
	run.unlock_player_shop_item(items.item_acid, 0)
	result.banned = [data.gold, data.remaining_ban_token, run.get_player_locked_shop_items(0).size(), int(data.banned_items.has(items.item_acid.my_id_hash))]
	return result

func _tokens(a):
	data.uses_ban = bool(a[2])
	var counts = [data.remaining_ban_token]
	for wave in [3,4,4,8,12,16,19,20,20,24]:
		run.current_wave = wave
		run.on_wave_end()
		counts.append(data.remaining_ban_token)
	return {"counts":counts, "lock":[int(not run.get_player_effect_bool(keys.disable_item_locking_hash, 0))]}

func _ids(pool):
	var ids = []
	for it in pool:
		ids.append(it.my_id)
	ids.sort()
	return ids

func _pools(a):
	run.add_starting_items_and_weapons()
	service.init_unlocked_pool()
	probe._tiers_data = service._tiers_data
	probe.tier_only = false
	probe.draw = 0.5
	fx[keys.stat_evolution_hash] = a[3]
	var args = service.GetRandItemForWaveArgs.new()
	args.owned_and_shop_items = run.get_player_items(0)
	var old = []
	data.weapons.clear()
	run.update_sets(0)
	var current = []
	if a[4]:
		args.owned_and_shop_items.append(items.item_anvil)
		args.owned_and_shop_items.append(items.item_broken_hourglass)
		for _i in 5:
			args.owned_and_shop_items.append(items.item_coupon)
		data.banned_items.append(items.item_acid.my_id_hash)
		args.excluded_items = [[items.item_bag, 1], [weapons.weapon_fist_1, 1]]
		run.add_weapon(weapons.weapon_pistol_2, 0)
		run.add_weapon(weapons.weapon_stick_4, 0)
		if a[4] == 2:
			for name in ["weapon_smg_1", "weapon_rock_1", "weapon_knife_1", "weapon_torch_1"]:
				run.add_weapon(weapons[name], 0)
		for u in service._tiers_data[0][4]:
			if u.effects[0].key == "stat_attack_speed":
				old.append(u)
		for u in service._tiers_data[1][4]:
			if u.effects[0].key == "stat_hp_regeneration":
				current.append(u)
	var result = {}
	var ban = run.get_player_character(0).banned_upgrades
	var slot = fx[keys.weapon_slot_upgrades_hash] > 0 and fx[keys.weapon_slot_hash] < fx[keys.weapon_slot_upgrades_hash]
	for tier in 4:
		var suffix = str(tier)
		args.fixed_tier = tier
		for wanted in 2:
			probe.wanted = wanted == 1
			var pools = probe.probe_pool(a[0], 0, 1, args)
			result["item" + str(wanted) + suffix] = _ids(pools[0])
			result["backup" + suffix] = _ids(pools[1])
		for mode in 3:
			probe.preference = [0.0,0.36,1.0][mode]
			var pools = probe.probe_pool(a[0], 0, 2, args)
			result["weapon" + str(mode) + suffix] = _ids(pools[0])
			result["reserve" + suffix] = _ids(pools[1])
		var upgrades = []
		if slot:
			upgrades = _ids(service.get_upgrades(2, 4, old, 0))
		else:
			for u in service._tiers_data[tier][4]:
				if a[0] < run.nb_of_waves and service.is_upgrade_in_banned_items(ban, u):
					continue
				if not service.is_upgrade_already_added(old, u) and not service.is_upgrade_already_added(current, u):
					upgrades.append(u.effects[0].key)
			upgrades.sort()
		result["upgrade" + suffix] = upgrades
	result.rates = _table(probe.rates + [probe.wanted_rate])
	return result

func _loot(a):
	if not player:
		player = load("res://entities/units/player/player.tscn").instance()
		main.add_child(player)
		main._floating_text_manager.players = [player]
		for path in ["basic/baby_alien", "basic/looter", "elites/butcher", "bosses/invoker"]:
			var name = path.get_file()
			var unit = load("res://entities/units/enemies/crash_zone/" + path + "/" + name + ".tscn").instance()
			main.add_child(unit)
			enemies[name] = unit
	fx[keys.stat_luck_hash] = a[2]
	fx[keys.crate_chance_hash] = a[3]
	main._items_spawned_this_wave = a[4]
	main._is_horde_wave = bool(a[5])
	fx[keys.enemy_gold_drops_hash] = a[6]
	fx[keys.increase_material_value_hash] = a[7]
	fx[keys.chance_double_gold_hash] = a[8]
	fx[keys.stat_harvesting_hash] = a[9]
	utils.reset_stat_cache(0)
	var result = {}
	for name in enemies:
		var unit = enemies[name]
		var gold = main.probe_gold(unit)
		var amount = main.get_gold_value(1, utils.default_die_args, unit.stats.value)
		var crate = clamp(main.probe_crate(unit), 0.0, 1.0)
		var drop = clamp(probe.probe_drop(unit, crate), 0.0, 1.0)
		if unit.stats.always_drop_consumables:
			drop = 1.0
		if not unit.stats.can_drop_consumables:
			drop = 0.0
		result[name] = _table([gold, amount, gold * min(amount, 1.0), drop, drop * crate, drop * crate if probe.crate_tier(unit) == 3 else 0.0])
	result.credit = [main.probe_credit({"value":3}, 0, 1), main.probe_credit({"value":3}, 0, 2), _bits(main.probe_double(0))]
	data.gold = 500
	data.current_level = 1000
	player.dead = true
	main.manage_harvesting()
	main._on_HarvestingTimer_timeout()
	utils.reset_stat_cache(0)
	result.harvest = [data.gold, utils.get_stat(keys.stat_harvesting_hash, 0)]
	return result
