extends SceneTree

var run
var k
var utils
var ws
var data
var fx
var main
var target
var receiver
var sickle
var explosion
var player
var wand
var stick
var pistol
var healing
var args
var earned
var stolen
var chars = {}
var baseline
var items = {}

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
	for c in service.characters:
		chars[c.my_id] = c
	for it in service.items:
		items[it.my_id] = it
	for w in service.weapons:
		if w.my_id == "weapon_sickle_1":
			sickle = w
		if w.my_id == "weapon_stick_1":
			stick = w
		if w.my_id == "weapon_pistol_1":
			pistol = w
	run.reset(false)
	progress.apply_run_dlc_stats(progress.get_dlc_stats_for_update_data(progress.dlc_ids, false))
	run.add_character(chars.character_demon, 0)
	data = run.players_data[0]
	baseline = data.effects.duplicate()
	main = Node.new()
	get_root().add_child(main)
	current_scene = main
	main.set_script(load("res://main.gd"))
	main._entity_spawner = load("res://global/entity_spawner.gd").new()
	main._harvesting_timer = Timer.new()
	main.add_child(main._harvesting_timer)
	main._floating_text_manager = load("res://visual_effects/floating_text/floating_text_manager.gd").new()
	player = _instance("entities/units/player/player")
	main._floating_text_manager.players = [player]
	target = _instance("entities/units/enemies/crash_zone/basic/baby_alien/baby_alien")
	target.init(Vector2.ZERO, Vector2(2000, 2000), [player], main._entity_spawner)
	receiver = _instance("entities/units/enemies/crash_zone/basic/baby_alien/baby_alien")
	receiver.init(Vector2.ZERO, Vector2(2000, 2000), [player], main._entity_spawner)
	explosion = _instance("projectiles/explosion")
	explosion.player_index = 0
	args = load("res://entities/units/unit/take_damage_args.gd")
	wand = load("res://weapons/ranged/wand/1/wand_burning_data.tres")
	healing = load("res://effects/consumables/consumable_healing_effect.gd").new()
	run.connect("healing_effect", self, "_heal")
	run.connect("lifesteal_effect", self, "_steal")
	out.store_line(JSON.print({"engine": Engine.get_version_info(), "dlcs": progress.available_dlc_ids}))
	while not input.eof_reached():
		var line = input.get_line()
		if line.empty():
			continue
		var a = line.split(" ")
		var params = []
		for i in range(1, a.size()):
			params.append(int(a[i]))
		data.effects = baseline.duplicate(true)
		fx = data.effects
		utils.reset_stat_cache(0)
		run.current_wave = 1
		out.store_line(JSON.print(callv("_" + a[0], params)))
	main._entity_spawner.free()
	main._floating_text_manager.free()
	out.close()
	quit()

func _instance(path):
	var node = load("res://" + path + ".tscn").instance()
	main.add_child(node)
	return node

func _player(raw, armor, dodge, cap, charges, avoid, hp, gold, mode, wave, roll, flags):
	run.current_wave = wave
	fx[k.stat_armor_hash] = armor
	fx[k.stat_dodge_hash] = dodge
	fx[k.dodge_cap_hash] = cap
	fx[k.stat_max_hp_hash] = hp
	fx[k.hit_protection_hash] = charges
	fx[k.materials_as_health_hash] = int(mode == 1)
	fx[k.damage_taken_on_materials_hash] = int(mode == 2)
	fx[k.die_in_one_hit_hash] = int(mode == 3)
	data.gold = gold
	var p = _instance("entities/units/player/player")
	p.update_player_stats(true)
	var a = args.new(-1)
	a.dodgeable = bool(avoid)
	a.armor_applied = flags < 4 or raw <= 0
	a.bypass_invincibility = flags == 6
	if flags == 5 or flags == 6:
		p._invincibility_timer.start(1.0)
	seed(roll)
	var bypass = p.get_damage_value(raw, -1, false, false)
	p._hit_protection = charges
	var result = p.get_damage_value(raw, -1, a.armor_applied, bool(avoid))
	p._hit_protection = charges
	seed(roll)
	var hit = p.take_damage(raw, a)
	var row = [bypass.value, p.current_stats.dodge, result.value, int(result.dodged), int(result.protected),
		hit[1], p.current_stats.health, data.gold, int(p.dead), p._hit_protection,
		p.get_iframes(hit[1]), p._invincibility_timer.time_left]
	p.free()
	return row

func _enemy(raw, armor, hp, boss, bonus, crit, mult, burning, elemental, debuff, fish, weapon, belt, greek, wave):
	run.current_wave = wave
	fx[k.damage_against_bosses_hash] = bonus
	fx[k.bonus_non_elemental_damage_against_burning_targets_hash] = 25
	for i in range(fish):
		items.item_small_fish.effects[0].apply(0)
	if belt:
		items.item_giant_belt.effects[0].apply(0)
	if greek:
		items.item_greek_fire.effects[0].apply(0)
	var u = _instance("entities/units/enemies/crash_zone/" + ("bosses/predator/predator" if boss else "basic/baby_alien/baby_alien"))
	u.init(Vector2.ZERO, Vector2(2000, 2000), [player], main._entity_spawner)
	u.current_stats.health = hp * 1000 + (0 if hp == 30 or hp == 75 else 7)
	u.max_stats.health = 100000
	u.current_stats.armor = armor
	u._is_burning = bool(burning)
	u._burning_player_index = 0
	var behavior = load("res://effect_behaviors/enemies/percent_damage_taken_enemy_effect_behavior.gd").new()
	u.effect_behaviors.add_child(behavior)
	behavior._percent_damage_taken = debuff
	var box = load("res://overlap/hitbox.gd").new()
	box.crit_chance = float(crit)
	box.crit_damage = mult / 100.0
	box.scaling_stats = [[k.stat_elemental_damage_hash, 1.0]] if elemental else []
	box.effects = [items.item_small_fish.effects[0], sickle.effects[0]] if weapon else []
	var direct = u.get_damage_value(raw, 0, true, true, false, box)
	var row = [direct.value, int(direct.armor_did_something)]
	var a = args.new(0, box)
	a.hide_feedback = true
	var hit = u.take_damage(raw, a)
	row.append(hit[0])
	row.append(hit[1])
	box.free()
	u.free()
	return row

func _weapon(raw, melee, ranged, pct, mb, rb, primitive, gun, m, r):
	fx[k.stat_percent_damage_hash] = pct
	fx[k.stat_melee_damage_hash] = melee
	fx[k.stat_ranged_damage_hash] = ranged
	var damage = k.generate_hash("damage")
	fx[k.weapon_type_bonus_hash] = [[0, damage, mb], [1, damage, rb]]
	fx[k.weapon_class_bonus_hash] = [[stick.sets[0].my_id_hash, k.stat_percent_damage_hash, primitive],
		[pistol.sets[0].my_id_hash, k.stat_percent_damage_hash, gun]]
	var scaled = ws.apply_scaling_stats_to_damage(raw, [[k.stat_melee_damage_hash, m / 4.0], [k.stat_ranged_damage_hash, r / 4.0]], 0)
	return [scaled, ws.apply_damage_bonus(scaled, 0), stick.get_current_stats(0).damage, pistol.get_current_stats(0).damage]

func _burn(elemental, pct, extra, duration, spread, has_base, other, length, stacks, same, greek):
	fx[k.stat_elemental_damage_hash] = elemental
	fx[k.stat_percent_damage_hash] = pct
	fx[k.burning_spread_hash] = spread
	fx[k.burning_stacks_hash] = stacks
	var global = load("res://effects/burning_data.gd").new()
	global.damage = extra
	global.duration = duration
	global.chance = float(duration > 0)
	fx[k.burn_chance_hash] = global
	if greek:
		items.item_greek_fire.effects[0].apply(0)
	var base = wand if has_base else load("res://effects/burning_data.gd").new()
	var burn = ws.init_burning_data(base, 0)
	var row = [burn.damage, burn.duration, burn.spread]
	target.current_stats.health = 1000000
	target.max_stats.health = 1000000
	if burn.duration > 0:
		target.apply_burning(burn, player)
	var next = wand.duplicate()
	next.damage = other
	next.duration = length
	next.spread = spread
	target.apply_burning(next, player if same else explosion)
	row.append(target._burning.damage)
	row.append(target._burning.duration)
	var particles = target._burning_particles
	particles._collision.disabled = not particles._spread_active
	particles._on_SpreadArea_body_entered(receiver)
	particles._physics_process(1.0 / 60.0)
	particles._on_SpreadArea_body_exited(receiver)
	row.append(receiver._burning.damage if receiver._burning else 0)
	row.append(receiver._burning.spread if receiver._burning else 0)
	if receiver._burning:
		receiver.stop_burning()
	var ticks = []
	while target._burning != null and ticks.size() < 12:
		var old = target.current_stats.health
		target._on_BurningTimer_timeout()
		ticks.append(old - target.current_stats.health)
	row.append(ticks)
	return row

func _explosion(raw, ranged, pct, damage, size, area):
	fx[k.stat_ranged_damage_hash] = ranged
	fx[k.stat_percent_damage_hash] = pct
	fx[k.explosion_damage_hash] = damage
	fx[k.explosion_size_hash] = size
	var stats = pistol.stats.duplicate()
	stats.damage = raw
	stats.scaling_stats = [[k.stat_ranged_damage_hash, 0.75]]
	explosion.set_area(area / 100.0)
	return [ws.get_explosion_damage(stats, 0), explosion.scale.x, explosion.scale.x * explosion.get_node("Hitbox/Collision").shape.radius]

func _heal(value, _index, _key):
	earned += value

func _steal(value, _index):
	stolen += value

func _healing(regen, chance, roll, doubled, base, flat, percent):
	stolen = 0
	earned = 0
	data.consumable_heal_remainder = 0.0
	fx[k.stat_double_lifesteal_bonus_hash] = doubled
	fx[k.consumable_heal_hash] = flat
	fx[k.consumable_heal_percent_hash] = percent
	var stats = pistol.stats.duplicate()
	stats.lifesteal = chance / 100.0
	seed(roll)
	run.manage_life_steal(stats, 0)
	var first = stolen
	player._lifesteal_timer.stop()
	player.current_stats.health = 1
	player.max_stats.health = 100
	player.dead = false
	if first:
		player.on_lifesteal_effect(first)
		player.on_lifesteal_effect(first)
	healing.value = base
	var values = []
	for i in range(4):
		healing.apply(0)
		values.append(earned)
	return [run.get_hp_regeneration_timer(regen), first, player.current_stats.health - 1, values]

func _knockback(amount, pierce, resist, distance, speed, speed2, move, move2):
	var box = load("res://overlap/hitbox.gd").new()
	box.knockback_piercing = pierce / 100.0
	target.stats.knockback_resistance = resist / 100.0
	target.global_position = Vector2.ZERO
	player.global_position = Vector2(distance, 0)
	target.current_stats.speed = speed
	player.current_stats.speed = speed2
	target._current_movement = Vector2(move, 0)
	player._current_movement = Vector2(move2, 0)
	var adjusted = target.get_increased_piercing_knockback_amount(amount, box.knockback_piercing, target.stats.knockback_resistance)
	var pull = target.get_knockback_amount_based_on_distance_to_attacker(-abs(amount), box, player)
	box.free()
	target.knockback_vector = Vector2(adjusted, 0)
	var velocity = target.get_knockback_value().x
	var travel = 0.0
	for i in range(60):
		travel += target.get_next_knockback_value().x / 60.0
	return [adjusted, pull, velocity, travel]

func _economy(base, drops, specific, xp, level, profile, harvest, growth, wave):
	run.current_wave = wave
	fx[k.gold_drops_hash] = drops
	fx[k.enemy_gold_drops_hash] = specific
	fx[k.xp_gain_hash] = xp
	fx[k.stat_harvesting_hash] = harvest
	fx[k.harvesting_growth_hash] += growth
	for effect in chars[["character_demon", "character_mutant", "character_baby"][profile]].effects:
		if effect.key_hash == k.next_level_xp_needed_hash:
			effect.apply(0)
	data.current_level = level
	var threshold = run.get_next_level_xp_needed(0)
	data.current_level = 1000
	data.current_xp = 0.0
	var gold = main.get_gold_value(1, utils.default_die_args, base)
	run.add_xp(int(gold), 0)
	var gained = data.current_xp
	data.current_xp = 0.0
	data.gold = 500
	player.dead = true
	main.manage_harvesting()
	player.dead = false
	main._on_HarvestingTimer_timeout()
	utils.reset_stat_cache(0)
	return [gold, gained, threshold, data.gold, data.current_xp, utils.get_stat(k.stat_harvesting_hash, 0)]
