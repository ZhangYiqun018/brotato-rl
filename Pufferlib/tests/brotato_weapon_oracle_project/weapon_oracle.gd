extends SceneTree

var out := File.new()
var fields
var keys
var items
var utils
var run_data
var classes := {}
var weapons := {}

func _initialize():
	call_deferred("_run")

func _run():
	if out.open(OS.get_environment("BROTATO_WEAPON_ORACLE_TRACE"), File.WRITE) != OK:
		quit(2)
		return
	fields = load(get_script().resource_path.get_base_dir().get_base_dir() + "/oracle/weapon_fields.gd")
	keys = get_root().get_node("Keys")
	items = get_root().get_node("ItemService")
	utils = get_root().get_node("Utils")
	run_data = get_root().get_node("RunData")
	var progress = get_root().get_node("ProgressData")
	progress.available_dlc_ids = progress.dlc_ids.duplicate()
	items.invalidate_items_cache()
	items.invalidate_characters_cache()
	items.invalidate_weapons_cache()
	for info in ProjectSettings.get_setting("_global_script_classes"):
		classes[info.path] = info["class"]
	for w in items.weapons:
		weapons[w.my_id] = w
	_emit({"metadata": {"engine": Engine.get_version_info(), "fixed_fps": Engine.iterations_per_second}})
	if OS.get_environment("BROTATO_WEAPON_ORACLE_MODE") == "catalogue":
		_catalogue()
	else:
		_behavior()
		return
	out.close()
	quit()

func _emit(data):
	out.store_line(JSON.print(data))

func _vec(v):
	return [v.x, v.y]

func _geometry(node):
	var sprite = node.get_node("Sprite")
	var hit = sprite.get_node("Hitbox")
	var collision = hit.get_node("Collision")
	var muzzle = sprite.position + sprite.get_node("Muzzle").position
	var attach = sprite.get_node("Attach").position
	var geom = {"kind": "none", "center": _vec(sprite.position + hit.position + collision.position),
		"sprite_x": sprite.position.x, "sprite_y": sprite.position.y,
		"sprite_off_x": sprite.offset.x, "sprite_off_y": sprite.offset.y,
		"muzzle_x": muzzle.x, "muzzle_y": muzzle.y, "attach_x": attach.x, "attach_y": attach.y,
		"range_radius": node.get_node("Range/CollisionShape2D").shape.radius}
	if collision.shape is RectangleShape2D:
		geom.kind = "rect"
		geom.half = _vec(collision.shape.extents)
	elif collision.shape is CircleShape2D:
		geom.kind = "circle"
		geom.radius = collision.shape.radius
	return geom

func _projectile(stats):
	var scene = stats.projectile_scene
	if scene == null:
		scene = get_root().get_node("WeaponService").DEFAULT_PROJECTILE_SCENE
	var node = scene.instance()
	var hit = node.get_node("%Hitbox")
	var collision = hit.get_node("Collision")
	var result = {"hit_center": _vec(hit.position + collision.position), "hit_radius": collision.shape.radius if collision.shape is CircleShape2D else 0,
		"stop_delay": node.stop_delay, "rotation_speed": node.rotation_speed,
		"delay": node.delay if "delay" in node else 0}
	if collision.shape is RectangleShape2D:
		result.hit_half = _vec(collision.shape.extents)
		result.beam_width = node.get_node("%Sprite").texture.get_width() if "contents" in node else 0
	node.free()
	return result

func _effects(data):
	var effects := []
	for e in data.effects:
		var row = {"class": classes.get(e.get_script().resource_path, e.get_script().resource_path), "key": e.key, "value": e.value}
		for k in ["stat", "stat_nb", "chance", "scale", "stat_scaled", "nb_stat_scaled", "increased_stat_name",
				"stat_name", "is_pet", "is_structure", "can_be_grouped", "spawn_cooldown", "perm_stats_only"]:
			if k in e:
				row[k] = e.get(k)
		for k in ["weapon_stats", "stats"]:
			if k in e and e.get(k) != null:
				row[k] = fields.dump(e.get(k), keys, true)
		if "explosion_scene" in e and e.explosion_scene != null:
			row.explosion_scene = e.explosion_scene.resource_path
		effects.append(row)
	return effects

func _catalogue():
	var rows := {}
	for w in weapons.values():
		var node = w.scene.instance()
		var row = {"case": "weapon", "my_id": w.my_id, "tier": w.tier, "kind": w.type, "value": w.value,
			"base": fields.dump(w.stats, keys, true), "geom": _geometry(node), "effects": _effects(w)}
		node.free()
		if w.type == 1:
			row.proj = _projectile(w.stats)
		rows[w.my_id] = row
	for profile in ["zero", "mid", "demon", "ranger", "brawler", "doctor", "romantic"]:
		run_data.reset(false)
		var name = "well_rounded" if profile in ["zero", "mid"] else profile
		for c in items.characters:
			if c.my_id == "character_" + name:
				run_data.add_character(c, 0)
				break
		run_data.add_starting_items_and_weapons()
		if name == "well_rounded":
			run_data.add_stat(keys.stat_max_hp_hash, -5, 0)
			run_data.add_stat(keys.stat_speed_hash, -5, 0)
			run_data.add_stat(keys.stat_harvesting_hash, -8, 0)
		if profile == "mid":
			var bonus = {"max_hp":40,"hp_regeneration":4,"armor":8,"speed":10,"dodge":12,
				"percent_damage":30,"melee_damage":10,"ranged_damage":12,"elemental_damage":14,
				"crit_chance":25,"luck":20,"attack_speed":35,"engineering":10,"lifesteal":10,"range":60}
			for k in bonus:
				run_data.add_stat(keys.generate_hash("stat_" + k), bonus[k], 0)
		utils.reset_stat_cache(0)
		for w in weapons.values():
			rows[w.my_id]["eff_" + profile] = fields.dump(w.get_current_stats(0), keys, false)
	for row in rows.values():
		_emit(row)
	for it in items.items:
		if it.my_id in ["item_alien_eyes", "item_spicy_sauce"]:
			_emit({"case":"item", "my_id":it.my_id.trim_prefix("item_"), "value":it.value, "tier":it.tier, "effects":_effects(it)})

var mount
var player
var hits := []
var enters := 0
var exits := 0
var seen := []

func _behavior():
	run_data.reset(false)
	for c in items.characters:
		if c.my_id == "character_well_rounded":
			run_data.add_character(c, 0)
			break
	utils.reset_stat_cache(0)
	player = load("res://entities/units/player/player.tscn").instance()
	get_root().add_child(player)
	player.set_physics_process(false)
	player.set_process(false)
	mount = Node2D.new()
	player.add_child(mount)
	if OS.get_environment("BROTATO_WEAPON_ORACLE_MODE") == "recoil":
		yield(_recoil(), "completed")
	else:
		yield(_melee("melee_thrust_hit_window", "weapon_claw_1", 1, false, false), "completed")
		yield(_melee("melee_sweep_hit_window", "weapon_chopper_1", 1, false, false), "completed")
		yield(_melee("melee_alternate_attack_type", "weapon_sword_2", 2, false, false), "completed")
		yield(_melee("melee_return_off", "weapon_claw_1", 1, true, false), "completed")
		yield(_melee("melee_return_on", "weapon_claw_1", 1, true, true), "completed")
		_shots("projectile_pierce", 2, 0, 3)
		_shots("projectile_bounce", 0, 1, 10)
	player.free()
	out.close()
	quit()

func _equip(id):
	var data = weapons[id]
	var node = data.scene.instance()
	node.stats = data.stats.duplicate()
	node.weapon_sets = data.sets
	node.weapon_pos = 0
	node.weapon_id = data.weapon_id
	mount.add_child(node)
	node.set_process(false)
	node.set_physics_process(false)
	return node

func _recoil():
	var w = _equip("weapon_pistol_1")
	w.current_stats.nb_projectiles = 0
	var idx := 0
	for duration in [0.01, 0.02, 0.05, 0.1, 0.142, 0.15, 0.2]:
		w.current_stats.recoil_duration = duration
		yield(self, "idle_frame")
		w.shoot()
		var frames := 0
		yield(self, "idle_frame")
		while w._is_shooting and frames < 120:
			frames += 1
			yield(self, "idle_frame")
		_emit({"case":"recoil_freeze", "index":idx, "recoil_duration":duration, "freeze_frames":frames})
		idx += 1
	w.free()

func _enter(area, hitbox):
	if area == hitbox:
		enters += 1

func _exit(area, hitbox):
	if area == hitbox:
		exits += 1

func _damage(_target, value):
	hits.append(value)

func _enemy():
	return load("res://entities/units/enemies/crash_zone/basic/baby_alien/baby_alien.tscn").instance()

func _target(w):
	hits.clear()
	enters = 0
	exits = 0
	var unit = _enemy()
	unit.position = Vector2(50, 0)
	unit.mode = RigidBody2D.MODE_STATIC
	unit.players_ref = [player]
	get_root().add_child(unit)
	unit.set_physics_process(false)
	unit.set_process(false)
	unit.current_stats.health = 1000
	unit._hurtbox._collision.shape = CircleShape2D.new()
	unit._hurtbox._collision.shape.radius = 4
	unit._hurtbox.connect("area_entered", self, "_enter", [w._hitbox])
	unit._hurtbox.connect("area_exited", self, "_exit", [w._hitbox])
	w._hitbox.connect("hit_something", self, "_damage")
	return unit

func _melee(label, id, count, target, on_return):
	var w = _equip(id)
	w.stats.deal_dmg_on_return = on_return
	var unit = _target(w) if target else null
	yield(self, "idle_frame")
	yield(self, "idle_frame")
	_emit({"case":label,"event":"ready","max_range":w.current_stats.max_range,
		"hitbox_disabled":w._hitbox.is_disabled(),"hit_geom":_geometry(w)})
	for attack in range(count):
		var before = w.next_attack_type
		var disabled = w._hitbox.is_disabled()
		var frame := 0
		var enabled := []
		var x := []
		var y := []
		var angles := []
		w.shoot()
		while w._is_shooting and frame < 120:
			yield(self, "idle_frame")
			frame += 1
			x.append(w.sprite.position.x)
			y.append(w.sprite.position.y)
			angles.append(w.sprite.rotation)
			if disabled != w._hitbox.is_disabled():
				disabled = not disabled
				_emit({"case":label,"event":"hit_window","attack":attack,"frame":frame,"disabled":disabled})
			if not disabled:
				enabled.append(frame)
		_emit({"case":label,"event":"attack" if count > 1 else "summary",
			"attack_frames":frame,"hitbox_disabled":disabled,"next_attack_type_before":before,
			"next_attack_type_after":w.next_attack_type,"sprite_x":[x.min(),x.max()],
			"sprite_y":[y.min(),y.max()],"rot":[angles.min(),angles.max()]})
		if target:
			yield(self, "physics_frame")
			yield(self, "physics_frame")
			_emit({"case":label,"event":"target_hits","deal_dmg_on_return":w.stats.deal_dmg_on_return,
				"attack_frames":frame,"overlap_enters":enters,"overlap_exits":exits,
				"damage_events":hits.size(),"hitbox_enabled_frames":[enabled.min(),enabled.max()]})
			unit.free()
	w.free()

func _state(p):
	return {"damage":p._hitbox.damage,"active":p._hitbox.active,"ignored":p._hitbox.ignored_objects.size(),
		"piercing":p._piercing,"bounce":p._bounce,"velocity":_vec(p.velocity),"max_range":p._max_range}

func _hit(_target, damage, p):
	var state = _state(p)
	state.damage_dealt = damage
	seen.append(state)

func _shots(label, piercing, bounce, damage):
	var stats = weapons.weapon_pistol_1.get_current_stats(0)
	stats.piercing = piercing
	stats.bounce = bounce
	stats.damage = damage
	stats.piercing_dmg_reduction = 0.3
	stats.bounce_dmg_reduction = 0.0
	var p = get_root().get_node("WeaponService").DEFAULT_PROJECTILE_SCENE.instance()
	get_root().add_child(p)
	p.stop_delay = 1.0
	p.shoot_ex(player, Vector2.ZERO, Vector2(2000, 0), 0.0, stats, keys.empty_hash, [], p._hitbox_args.set_from_weapon_stats(stats), Vector2.ZERO)
	p.connect("hit_something", self, "_hit", [p])
	var setup = _state(p)
	setup["case"] = label
	setup.event = "setup"
	setup.piercing_dmg_reduction = stats.piercing_dmg_reduction
	setup.bounce_dmg_reduction = stats.bounce_dmg_reduction
	_emit(setup)
	var spawner = load("res://global/entity_spawner.gd").new()
	var targets = [_enemy(), _enemy(), _enemy()]
	targets[1].position = Vector2(0, -100)
	spawner.enemies = [targets[0], targets[1]]
	for target in targets:
		if not p._hitbox.active:
			break
		target._entity_spawner_ref = spawner
		seen.clear()
		var before = _state(p)
		p._hitbox.hit_something(target, p._hitbox.damage)
		_emit({"case":label,"event":"hit","before":before,"after":_state(p),"signal_seen":seen})
	for target in targets:
		target.free()
	spawner.free()
	p.free()
