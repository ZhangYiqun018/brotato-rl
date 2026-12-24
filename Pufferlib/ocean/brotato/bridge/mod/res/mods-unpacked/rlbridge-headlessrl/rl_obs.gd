extends Reference
# The full observation, ported 1:1 from bt_core_observe
# (ocean/brotato/brotato_core.h) + bt_weapon_observe (brotato_weapon_observe.h)
# and the schema in brotato_state.h:
#
#   [ 0..10] player   hp/max_hp, max_hp/64, regen/30, armor/20, px/2048, py/1536,
#                     iframe>0, phase, materials/100, level/20, xp/xp_need
#   [11..26] shop     per slot: tier/4, materials>=price, dominant_stat/10,
#                              clamp(dominant_value*0.1, -1, 1)
#   [27..34] level-up per slot: stat/12, clamp(value*0.1, -1, 1)
#   [35..64] enemies  six nearest by squared distance:
#                     (ex-px)/2048, (ey-py)/1536, ehp/emax, edmg*0.1, elite
#   [65..67] wave     wave/20, time_left/wave_duration, enemy_count/100
#   [68..76] projectiles three nearest with squared distance < 70000:
#                     dx/2048, dy/1536, dmg*0.1
#   [77..78] consumable nearest: dx/2048, dy/1536
#   [79..126] weapons  six owned slots x 8 (FROZEN map, WeaponSchema):
#                     id (canon+1)/(N_WEAPONS+1), tier/4, kind, cooldown_left/cooldown,
#                     damage*0.1, max_range/2048, crit_chance, cursed; empty slot = 8 zeros
#   [127..138] offers four shop offers x 3: type (0 empty/1 item/2 weapon),
#                     (canonical id+1)/(N+1) on the matching table, cursed
#   [139..140] profile character id (id+1)/(N_CHARACTERS+1), weapon slot limit/6
#   [141..160] shop action: currency flag, four offers x (price, eligible,
#                     affordable, buyable), reroll (price, free, available)
#   [161..202] Demon/endless target block (brotato_state.h BT_OBS_TARGET):
#                     harvesting/luck/endless squashed/wave, per-slot offer lock
#                     flags, crate offer (kind/id/cursed/ready), level-up reroll
#                     price, 24 guide-item owned counts, then the v5 tail:
#   [198]             ban tokens / BAN_MAX_TOKEN (0.0 when the ban UI is off)
#   [199..202]        level-up offer presence flag per slot (1.0 = a real offer)
#
# Every value comes from the live game: player/RunData accessors, the `Enemy`
# nodes in the scene, the `EnemyProjectiles` and `Consumables` containers, and
# the item/upgrade tables exported from the core's own generated headers
# (gen_obs_tables.py).  Nothing is padded with invented numbers: slots for
# absent enemies/projectiles/consumables are written as the core writes them
# (zero), and an empty shop/level-up slot uses the core's own empty-slot
# encoding, which is BT_ITEMS[0] / BT_UPGRADES[0]; non-item shop slots
# project to item index 0 in bt_core_observe.
#
# The level-up block is transcribed from bt_core_observe, not approximated:
# slot i carries BT_UPGRADES[offer].stat / 12.0f (the core divides by 12
# whatever the stat id is, so ids 12..18 exceed 1.0) and
# clamp(BT_UPGRADES[offer].value * 0.1f, -1, 1).  A live offer is therefore
# mapped through the emitted stat contract (`stat_ids`: game effect key -> core
# stat id) onto the same (stat, tier) row, and every failure to do so is
# reported with the offer's id, effect keys and the reason instead of falling
# back silently to the empty-slot encoding.
#
# Known divergence from the core, reported in the run meta:
#   * enemy ordering follows the scene tree (spawn order) rather than the core's
#     SoA index order, so exact ties between equidistant enemies may pick a
#     different one.

const OBS_SIZE := 875
const OBS_ID_LO_MASK := 127
const OBS_ID_HI_SHIFT := 7
const OBS_TARGET_ID_HI := 11
const OBS_TARGET_STEAL := 5
const OBS_TARGET_V7 := 248
const OBS_TARGET_V8 := 138
const ACTION_COUNT := 56
const FAST_OBS_SIZE := 192
const FAST_V44_OBS_SIZE := 448
const V44_RAD_SIZE := 96
const V44_EN_N := 12
const V44_PR_N := 12
const V44_PK_N := 5
const FAST_GRID_N := 5
const FAST_GRID_CH := 4
const FAST_GRID_CELL := 112.0
const FAST_DEMON_PIVOT_WEAPONS := [
	"weapon_ghost_scepter",
	"weapon_potato_thrower",
	"weapon_pruner",
	"weapon_excalibur",
]
const V44_GUIDE_ITEM_IDS := [
	"item_bag", "item_crown", "item_hunting_trophy", "item_coupon",
	"item_dangerous_bunny", "item_recycling_machine", "item_lure", "item_anvil",
	"item_alien_eyes", "item_garden", "item_improved_tools",
	"item_explosive_shells", "item_plastic_explosive", "item_alien_tongue",
	"item_sad_tomato", "item_torture", "item_padding", "item_tardigrade",
	"item_silver_bullet", "item_grinds_magical_leaf", "item_vigilante_ring",
	"item_bloody_hand", "item_spicy_sauce", "item_alien_magic",
	"item_fish_hook", "item_mirror", "item_pearl", "item_starfish",
	"item_black_flag", "item_piggy_bank", "item_bandana", "item_ricochet",
]
var fast_ext := false
var fast_v44 := false
var fast_v45 := false
var _v44_item_idx_cache := {}
var _v44_wpn_my_cache := {}
var _v44_wpn_live_cache := {}
var _v44_shop_steps := 0
var _v44_last_phase := -1
var _v44_last_wave := -1

func set_fast_ext(enabled: bool) -> void:
	fast_ext = enabled
	if enabled:
		fast_v44 = false
		fast_v45 = false

func set_fast_v44(enabled: bool) -> void:
	fast_v44 = enabled
	fast_v45 = false
	if enabled:
		fast_ext = false

func set_fast_v45(enabled: bool) -> void:
	fast_v44 = enabled
	fast_v45 = enabled
	if enabled:
		fast_ext = false

func on_shop_step() -> void:
	_v44_shop_steps += 1

func active_obs_size() -> int:
	if fast_v44:
		return FAST_V44_OBS_SIZE
	return FAST_OBS_SIZE if fast_ext else OBS_SIZE
# Demon/endless block (obs[161..202]), mirroring bt_core_observe's
# BT_OBS_TARGET block in brotato_core.h: 4 stat/scale fields, 9 shop-owned
# fields (offer lock flags, crate offer, level-up reroll price), 24 curated
# guide-item owned counts, then the v5 tail -- the ban-token budget and the four
# level-up offer presence flags.
const OBS_TARGET_STATS := 4
const OBS_TARGET_RESERVED := 9
const OBS_TARGET_ITEMS := 24
const OBS_TARGET_BAN := 1
const OBS_TARGET_LEVEL_UP := 4
const OBS_TARGET_BASE := 161
const OBS_TARGET_RESERVED_BASE := OBS_TARGET_BASE + OBS_TARGET_STATS
const OBS_TARGET_ITEMS_BASE := OBS_TARGET_RESERVED_BASE + OBS_TARGET_RESERVED
const OBS_TARGET_BAN_BASE := OBS_TARGET_ITEMS_BASE + OBS_TARGET_ITEMS
const OBS_TARGET_LEVEL_UP_BASE := OBS_TARGET_BAN_BASE + OBS_TARGET_BAN
# Curated ArosRising High-Endless guide items, in BT_OBS_GUIDE_ITEMS order
# (brotato_core.h).  Counts come from RunData.get_nb_item(String.hash(), 0):
# Keys.generate_hash is String.hash() (keys.gd:434-441) and
# ItemParentData.my_id_hash is Keys.generate_hash(my_id) (item_parent_data.gd:35).
const GUIDE_ITEM_IDS := [
	"item_bag", "item_crown", "item_hunting_trophy", "item_coupon",
	"item_dangerous_bunny", "item_recycling_machine", "item_lure", "item_anvil",
	"item_alien_eyes", "item_garden", "item_improved_tools",
	"item_explosive_shells", "item_plastic_explosive", "item_alien_tongue",
	"item_sad_tomato", "item_torture", "item_padding", "item_tardigrade",
	"item_silver_bullet", "item_grinds_magical_leaf", "item_vigilante_ring",
	"item_bloody_hand", "item_spicy_sauce", "item_alien_magic"]
const WEAPON_SLOTS := 6
const WEAPON_FIELDS := 8
const SHOP_OFFERS := 4
const SHOP_OFFER_FIELDS := 3
const SHOP_ACTION_FIELDS := 1 + SHOP_OFFERS * 4 + 3
const WEAPON_NONE := 0xFFFF
const SHOP_OFFER_EMPTY := 0.0
const SHOP_OFFER_ITEM := 1.0
const SHOP_OFFER_WEAPON := 2.0
const WEAPON_SLOT_LIMIT_DIVISOR := 6.0
# Compiled defaults mirror the core revision this port was written against; the
# values actually used are refreshed from brotato_obs_tables.json's
# core_revision.obs_constants when that artifact is loaded, so the bridge scales
# exactly like the core headers the tables were generated from.
const DEFAULT_ARENA_W := 2048.0
const DEFAULT_ARENA_H := 1536.0
const DEFAULT_WAVES := 20
const DEFAULT_MAX_ENEMIES := 100
# Policy-visible scale is independent of implementation pool capacity BT_MAX.
const ENEMY_COUNT_DENOMINATOR := 100.0
const SLOTS := 6
const PROJ_SLOTS := 3
const PROJ_MAX_D2 := 70000.0
const INACTIVE_SHOP_SLOT := 0
const INACTIVE_OFFER_SLOT := 0
# The core's own empty-slot level-up encoding (BT_UPGRADES[0]): stat 0 (max_hp),
# value 3.0 -> (0.0, 0.3).  Asserted against the tables at load.
const INACTIVE_OFFER_STAT := 0
const INACTIVE_OFFER_VALUE := 3.0
# brotato_items.h:34 BT_STAT_NONE.  brotato_upgrades.h:140-144: a BT_UPGRADES row
# is stored with stat == BT_STAT_NONE when the effect key has no core stat, which
# is exactly the weapon-slot upgrade (items/upgrades/weapon_slot/
# weapon_slot_effect.tres, key "weapon_slot", value 1, tier 0) that
# ItemService.get_upgrades() returns as the ONLY level-up offer while a
# weapon-slot upgrade is pending (item_service.gd:550-556).
const BT_STAT_NONE := 255

var tables := {}
var table_error := ""
var notes := []
var unmapped: Array = []
# live offers that were present but could not be mapped onto the core tables;
# the caller must mark such a row obs_complete = 0 instead of claiming a
# complete observation that silently fell back to the empty-slot encoding.
var unmapped_live: Array = []
var sample_errors: Array = []

# Stat contract emitted from the core's own BT_STAT_KEYS / BT_STAT_NAMES
# (index == core stat id): game effect key -> core stat id, plus the display
# name used in diagnostics.
var stat_ids := {}
var stat_names: Array = []
# BT_UPGRADES rows indexed by (stat, tier) so a live offer is encoded from the
# same entry bt_core_observe would have read.
var pool_values := {}
var unpooled := {}

# Canonical weapon / character tables (BT_WEAPONS / BT_CHARACTERS order).  The
# canonical id is the table index and the id string is the live game my_id, so a
# live node/offer/character maps to the same index the core used.
var weapons: Array = []
var characters: Array = []
var enemies_table: Array = []
var enemy_by_scene := {}
var enemy_by_id := {}
var item_id_hashes: Array = []
var n_items := 0
var n_weapons := 0
var n_characters := 0
var n_enemies := 0

# Last live weapon block (WEAPON_SLOTS * WEAPON_FIELDS floats) captured while the
# arena Player existed.  (Removed: caching the arena block across the shop hid
# buy/recycle/combine effects; the shop block is now read from the live owned
# inventory instead - see weapon_block().)

# active scales, refreshed from the tables' core_revision.obs_constants
var arena_w := DEFAULT_ARENA_W
var arena_h := DEFAULT_ARENA_H
var max_enemies := DEFAULT_MAX_ENEMIES
var waves := DEFAULT_WAVES
var core_revision := {}


func load_tables(path: String) -> bool:
	var file := File.new()
	if file.open(path, File.READ) != OK:
		table_error = "cannot open observation tables: %s" % path
		return false
	var parsed = JSON.parse(file.get_as_text())
	file.close()
	if parsed.error != OK or typeof(parsed.result) != TYPE_DICTIONARY:
		table_error = "observation tables are not valid JSON: %s" % path
		return false
	tables = parsed.result
	for key in ["items", "upgrades", "stat_ids", "stat_names", "weapons", "characters"]:
		if not tables.has(key):
			table_error = "observation tables lack %s: %s (regenerate with gen_obs_tables.py)" % [key, path]
			tables = {}
			return false
	var contract_error := _index_contract()
	if contract_error != "":
		table_error = contract_error
		tables = {}
		return false
	if tables.has("core_revision"):
		core_revision = tables["core_revision"]
	_apply_constants(core_revision.get("obs_constants", {}))
	return true


# Builds the (stat, tier) -> BT_UPGRADES value map and indexes the unpooled
# resources.  A table that does not describe the core's rows is a boot error,
# never a silent mismatch: a stale brotato_obs_tables.json (from before tiers
# were emitted) must not turn every live offer into a wrong feature.
func _index_contract() -> String:
	stat_ids = tables["stat_ids"]
	stat_names = tables["stat_names"]
	pool_values = {}
	unpooled = {}
	var upgrades: Array = tables["upgrades"]
	for i in range(upgrades.size()):
		var row = upgrades[i]
		if typeof(row) != TYPE_DICTIONARY or not row.has("tier") or not row.has("stat") or not row.has("value"):
			return "observation tables upgrade[%d] lacks stat/tier/value (stale artifact)" % i
		var row_stat := int(row["stat"])
		var row_tier := int(row["tier"])
		if row_stat < 0 or row_stat >= stat_names.size():
			return "observation tables upgrade[%d] stat %d outside the emitted contract" % [i, row_stat]
		if row_tier < 1 or row_tier > 4:
			return "observation tables upgrade[%d] tier %d outside 1..4" % [i, row_tier]
		var row_key := row_stat * 8 + (row_tier - 1)
		if pool_values.has(row_key):
			return "observation tables upgrade[%d] duplicates stat %d tier %d" % [i, row_stat, row_tier]
		pool_values[row_key] = float(row["value"])
	var unpooled_rows: Array = tables.get("unpooled_upgrades", [])
	for unpooled_row in unpooled_rows:
		if typeof(unpooled_row) == TYPE_DICTIONARY and unpooled_row.has("id"):
			unpooled[str(unpooled_row["id"])] = unpooled_row
			# A row with no core stat is the core's BT_STAT_NONE row (the weapon-slot
			# upgrade): bt_core_observe still encodes it from BT_UPGRADES, so it must
			# be in the (stat, tier) table the offer encoder reads.
			if unpooled_row.get("stat") == null:
				var none_tier := int(unpooled_row.get("tier", 0))
				var none_value = unpooled_row.get("value")
				if none_tier >= 1 and none_tier <= 4 and typeof(none_value) != TYPE_NIL:
					pool_values[BT_STAT_NONE * 8 + (none_tier - 1)] = float(none_value)
	# The empty-slot encoding must stay BT_UPGRADES[0].
	if not pool_values.has(INACTIVE_OFFER_STAT * 8):
		return "observation tables have no BT_UPGRADES[0] row (stat 0 tier 1)"
	if abs(float(pool_values[INACTIVE_OFFER_STAT * 8]) - INACTIVE_OFFER_VALUE) > 0.0001:
		return "observation tables BT_UPGRADES[0] value %s != %s: the empty-slot encoding shifted" % [
			str(pool_values[0]), str(INACTIVE_OFFER_VALUE)]
	for stat_key in stat_ids:
		var sid := int(stat_ids[stat_key])
		if sid < 0 or sid >= stat_names.size():
			return "observation tables stat_ids[%s] = %d outside the emitted contract" % [str(stat_key), sid]
	weapons = tables["weapons"]
	characters = tables["characters"]
	enemies_table = tables.get("enemies", [])
	enemy_by_scene = {}
	enemy_by_id = {}
	n_items = tables["items"].size()
	n_weapons = weapons.size()
	n_characters = characters.size()
	n_enemies = enemies_table.size()
	for i in range(n_enemies):
		var erow = enemies_table[i]
		if typeof(erow) == TYPE_DICTIONARY:
			var esc := str(erow.get("scene", ""))
			if not esc.empty():
				enemy_by_scene[esc] = i
			var eid := str(erow.get("id", ""))
			if not eid.empty() and not enemy_by_id.has(eid):
				enemy_by_id[eid] = i
	item_id_hashes = []
	var item_prefix := str(tables.get("item_prefix", "item_"))
	for i in range(n_items):
		var item_key := str(tables["items"][i].get("id", ""))
		var full_id := item_key if item_key.begins_with(item_prefix) else (item_prefix + item_key)
		item_id_hashes.push_back(full_id.hash())
	for i in range(n_weapons):
		var weapon_row = weapons[i]
		if typeof(weapon_row) != TYPE_DICTIONARY or not weapon_row.has("id"):
			return "observation tables weapons[%d] lacks an id (canonical BT_WEAPONS row)" % i
		if not weapon_row.has("my_id"):
			return "observation tables weapons[%d] lacks my_id (the unique per-tier id a live node/offer maps on)" % i
		if not weapon_row.has("tier") or not weapon_row.has("kind"):
			return "observation tables weapons[%d] lacks tier/kind (the obs tier/kind fields read the table row)" % i
	for i in range(n_characters):
		var character_row = characters[i]
		if typeof(character_row) != TYPE_DICTIONARY or not character_row.has("id"):
			return "observation tables characters[%d] lacks an id (canonical BT_CHARACTERS row)" % i
	# The emitted counts (when present) must agree with the tables, so a truncated
	# artifact cannot silently rescale the id denominators.
	var counts = tables.get("counts")
	if typeof(counts) == TYPE_DICTIONARY:
		if counts.has("weapons") and int(counts["weapons"]) != n_weapons:
			return "observation tables counts.weapons %d != weapons rows %d" % [int(counts["weapons"]), n_weapons]
		if counts.has("characters") and int(counts["characters"]) != n_characters:
			return "observation tables counts.characters %d != characters rows %d" % [int(counts["characters"]), n_characters]
	_note("stat contract: %d ids, %d upgrade rows, %d unpooled resources" % [
		stat_names.size(), pool_values.size(), unpooled.size()])
	_note("weapon/character contract: %d weapons, %d characters, %d items" % [n_weapons, n_characters, n_items])
	return ""


# Applies the constants emitted by gen_obs_tables.py (parsed from the core
# headers this port was generated from).  There is no compatibility mode: the
# bridge emits the current core's schema only, and the revision it used is
# recorded in the run meta.
func _apply_constants(constants) -> void:
	if typeof(constants) == TYPE_DICTIONARY:
		arena_w = float(constants.get("BT_ARENA_W", arena_w))
		arena_h = float(constants.get("BT_ARENA_H", arena_h))
		max_enemies = int(constants.get("BT_MAX", max_enemies))
		waves = int(constants.get("BT_WAVES", waves))
	# Drift guards: these are compiled literals here, so a mismatch with the
	# tables the run loaded means this bridge would emit a different schema than
	# the core it is paired with - a boot failure, never a silent divergence.
	var pinned_size := int(constants.get("BT_OBS_SIZE_PINNED", OBS_SIZE))
	if pinned_size != OBS_SIZE:
		table_error = "OBS_SIZE %d disagrees with the core tables (%d)" % [OBS_SIZE, pinned_size]
	var pinned_proj := float(constants.get("BT_OBS_PROJ_MAX_D2", PROJ_MAX_D2))
	if pinned_proj != PROJ_MAX_D2:
		table_error = "PROJ_MAX_D2 %s disagrees with the core tables (%s)" % [str(PROJ_MAX_D2), str(pinned_proj)]
	var pinned_actions := int(constants.get("BT_ACTIONS", ACTION_COUNT))
	if pinned_actions != ACTION_COUNT:
		table_error = "BT_ACTIONS %d disagrees with this bridge's %d-action table" % [pinned_actions, ACTION_COUNT]
	_note("observation scale: arena %sx%s, max_enemies %d, waves %d, obs %d" % [
		str(arena_w), str(arena_h), max_enemies, waves, OBS_SIZE])


func _note(message: String) -> void:
	if not notes.has(message):
		notes.push_back(message)


func item_index_by_id(id: String) -> int:
	if not tables.has("items"):
		return -1
	var prefix := str(tables.get("item_prefix", "item_"))
	var candidates := [id]
	if id.begins_with(prefix):
		candidates.push_back(id.substr(prefix.length(), id.length() - prefix.length()))
	var items: Array = tables["items"]
	for candidate in candidates:
		for index in range(items.size()):
			if str(items[index].get("id", "")) == candidate:
				return index
	if not unmapped.has(id):
		unmapped.push_back(id)
	return -1


# Canonical id lookups for the weapon/profile blocks.
#
# BT_WEAPONS rows are PER TIER: `id` is the family stem ("weapon_circular_saw"),
# which REPEATS across the tier rows, and `my_id` ("weapon_circular_saw_2") is the
# unique per-tier source id.  The live Weapon NODE carries WeaponData.weapon_id
# (the stem) and its tier (player.gd:376/380), so a node maps on (stem, tier);
# a live WeaponData (shop offer) has the unique my_id, so it maps on my_id.
func _normalize_id(id: String, prefix: String) -> String:
	if not prefix.empty() and id.begins_with(prefix):
		return id.substr(prefix.length(), id.length() - prefix.length())
	return id


func weapon_prefix() -> String:
	return str(tables.get("weapon_prefix", tables.get("item_prefix", "weapon_")))


func weapon_index_by_my_id(my_id: String) -> int:
	if weapons.empty():
		return -1
	var prefix := weapon_prefix()
	var key := _normalize_id(my_id, prefix)
	var hit := -1
	for i in range(weapons.size()):
		if _normalize_id(str(weapons[i].get("my_id", "")), prefix) == key:
			if hit >= 0:
				unmapped_note("weapon my_id %s matches more than one BT_WEAPONS row" % my_id)
				return -1
			hit = i
	if hit < 0 and not unmapped.has(my_id):
		unmapped.push_back(my_id)
	return hit


func weapon_index_by_live(stem: String, tier: int) -> int:
	# A live node exposes the family stem and its own tier; the row's tier must
	# agree.  Never matched on the stem alone (it is not unique).
	if weapons.empty():
		return -1
	var prefix := weapon_prefix()
	var key := _normalize_id(stem, prefix)
	var hit := -1
	for i in range(weapons.size()):
		var row = weapons[i]
		if _normalize_id(str(row.get("id", "")), prefix) != key:
			continue
		if int(row.get("tier", -1)) != tier:
			continue
		if hit >= 0:
			unmapped_note("weapon stem %s tier %d matches more than one BT_WEAPONS row" % [stem, tier])
			return -1
		hit = i
	if hit < 0 and not unmapped.has("%s@%d" % [stem, tier]):
		unmapped.push_back("%s@%d" % [stem, tier])
	return hit


func character_index_by_id(id: String) -> int:
	if characters.empty():
		return -1
	var prefix := str(tables.get("character_prefix", "character_"))
	var key := _normalize_id(id, prefix)
	for i in range(characters.size()):
		if _normalize_id(str(characters[i].get("id", "")), prefix) == key:
			return i
	if not unmapped.has(id):
		unmapped.push_back(id)
	return -1


# A resolution note that is not an id (kept out of `unmapped` so the report's
# unmapped_ids stays a list of ids).
func unmapped_note(message: String) -> void:
	if not notes.has(message):
		notes.push_back(message)


func upgrade_stat_id(stat_key: String) -> int:
	# The emitted contract keys are the game's effect keys ("stat_max_hp", ...).
	var key := stat_key
	if not key.begins_with("stat_") and stat_ids.has("stat_" + key):
		key = "stat_" + key
	if stat_ids.has(key):
		return int(stat_ids[key])
	# A key with no core stat is not an error: the core stores that BT_UPGRADES row
	# with stat == BT_STAT_NONE (brotato_upgrades.h:140-144), which is how the
	# weapon-slot upgrade is encoded.  The (stat, tier) lookup and the value
	# comparison below still have to accept it, so a bogus key still fails loudly
	# there instead of being claimed here.
	return BT_STAT_NONE


func stat_display_name(stat_id: int) -> String:
	if stat_id == BT_STAT_NONE:
		return "BT_STAT_NONE"
	if stat_id < 0 or stat_id >= stat_names.size():
		return "stat_%d?" % stat_id
	return str(stat_names[stat_id])


# Duck-typed property read that never errors on a freed resource.
func _stat(source, key: String, what: String) -> float:
	if source == null or not is_instance_valid(source):
		_missing("%s unavailable (source invalid)" % what)
		return 0.0
	return _numeric(source.get(key), 0.0, what)


func _missing(message: String) -> void:
	if not sample_errors.has(message):
		sample_errors.push_back(message)
	_note(message)


# A live offer (or shop item) the bridge could not map onto the core's own
# tables.  Recorded with the offer id / effect keys and the reason so the row's
# obs_unmapped field names the cause instead of just the slot.
func _unmapped(message: String) -> void:
	unmapped_live.push_back(message)
	_note(message)


func _numeric(value, fallback: float, what: String) -> float:
	var t := typeof(value)
	if t == TYPE_REAL or t == TYPE_INT:
		var number := float(value)
		if not is_nan(number) and not is_inf(number):
			return number
	_missing("%s unavailable or non-finite (%s)" % [what, str(t)])
	return fallback


# ---------------------------------------------------------------------------
# Live scene inspection
# ---------------------------------------------------------------------------

func _collect(node: Node, kind: String, out: Array, depth: int = 0) -> void:
	if depth > 32 or out.size() > max_enemies * 8:
		return
	if kind == "enemy" and node is Enemy and is_instance_valid(node):
		out.push_back(node)
	if kind == "player" and node is Player and is_instance_valid(node):
		out.push_back(node)
	for child in node.get_children():
		_collect(child, kind, out, depth + 1)


func _observation_enemies(scene: Node, spawner: Node) -> Array:
	var enemies := []
	if scene == null:
		return enemies
	var regular = spawner.get("enemies") if is_instance_valid(spawner) else null
	if typeof(regular) != TYPE_ARRAY:
		# mod_main.gd diagnostics still need every node from _collect.
		regular = []
		_collect(scene, "enemy", regular)
	else:
		var bosses = spawner.get("bosses")
		if typeof(bosses) == TYPE_ARRAY:
			for boss in bosses:
				if is_instance_valid(boss) and boss is Enemy and not _bool_field(boss, "dead"):
					enemies.push_back(boss)
	for enemy in regular:
		if is_instance_valid(enemy) and enemy is Enemy and not _bool_field(enemy, "dead"):
			enemies.push_back(enemy)
	return enemies


func _container(scene: Node, name: String) -> Node:
	if scene == null:
		return null
	var container := scene.get_node_or_null(name)
	if container == null:
		_note("scene container '%s' not found; its observation slots read as empty" % name)
	return container


func _enemy_is_cursed(enemy) -> bool:
	var eb = enemy.get("effect_behaviors")
	if eb == null or not is_instance_valid(eb):
		return false
	for ch in eb.get_children():
		if ch == null or not is_instance_valid(ch):
			continue
		var sc = ch.get_script()
		if sc != null and str(sc.resource_path).ends_with("curse_enemy_effect_behavior.gd"):
			return true
	return false


func _enemy_ext_row(enemy) -> Array:
	var is_el := _bool_field(enemy, "is_elite")
	var is_boss := 1.0 if ((enemy is Boss) and not is_el) else 0.0
	var is_cursed := 1.0 if _enemy_is_cursed(enemy) else 0.0
	var is_burning := 1.0 if _bool_field(enemy, "_is_burning") else 0.0
	var evo := 0.0
	if _bool_field(enemy, "_is_meca"):
		evo = 1.0
	elif _bool_field(enemy, "_is_mutant"):
		evo = -1.0
	var decay_spd := _numeric(enemy.get("decaying_bonus_speed"), 0.0, "enemy.decaying_bonus_speed")
	var is_slowed := 1.0 if decay_spd < 0.0 else 0.0
	var vx := 0.0
	var vy := 0.0
	var vel = enemy.get("_integrate_forces_velocity")
	if typeof(vel) == TYPE_VECTOR2 and _finite(vel.x) and _finite(vel.y):
		vx = vel.x / 500.0
		vy = vel.y / 500.0
	return [is_boss, is_cursed, is_burning, evo, is_slowed, vx, vy]


func _enemy_kind_code(enemy) -> float:
	if enemy == null or not is_instance_valid(enemy):
		return 0.0
	var fn := str(enemy.filename)
	if not fn.empty() and enemy_by_scene.has(fn):
		return float(int(enemy_by_scene[fn]) + 1)
	var eid := str(enemy.get("enemy_id"))
	if not eid.empty() and enemy_by_id.has(eid):
		return float(int(enemy_by_id[eid]) + 1)
	return 0.0


func enemy_features_with_ext(enemies: Array, px: float, py: float) -> Dictionary:
	var distances := []
	var feats := []
	var exts := []
	var kinds := []
	var v8s := []
	for i in range(min(enemies.size(), max_enemies)):
		var enemy = enemies[i]
		if not is_instance_valid(enemy):
			sample_errors.push_back("enemy[%d]: invalid instance; skipped" % i)
			continue
		if _bool_field(enemy, "charmed"):
			continue
		var position: Vector2 = enemy.global_position
		var hp := _stat(enemy.current_stats, "health", "enemy.health")
		var max_hp := _stat(enemy.max_stats, "health", "enemy.max_health")
		var damage := _stat(enemy.current_stats, "damage", "enemy.damage")
		var ratio := hp / max_hp if max_hp > 0.0 else 0.0
		if not (_finite(position.x) and _finite(position.y) and _finite(hp) and
				_finite(max_hp) and _finite(damage) and _finite(ratio)):
			sample_errors.push_back(
				"enemy[%d]: non-finite position/health/damage %s %s %s/%s %s; skipped" % [
					i, str(position), str(hp), str(hp), str(max_hp), str(damage)])
			continue
		var elite := 0.0
		var flag = enemy.get("is_elite")
		if typeof(flag) == TYPE_BOOL:
			elite = 1.0 if flag else 0.0
		var dx := position.x - px
		var dy := position.y - py
		var vuln := 0.0
		if enemy.has_method("get_bonus_damage"):
			vuln = _numeric(enemy.call("get_bonus_damage"), 0.0, "enemy.vuln") / 300.0
		var hp_pos := hp if hp > 0.0 else 0.0
		var hp_sq := 1.0 if hp_pos >= 1e30 else (hp_pos / (hp_pos + 100.0))
		distances.push_back(dx * dx + dy * dy)
		feats.push_back([(position.x - px) / arena_w, (position.y - py) / arena_h,
			ratio, damage * 0.1, elite])
		exts.push_back(_enemy_ext_row(enemy))
		kinds.push_back(_enemy_kind_code(enemy))
		v8s.push_back([vuln, hp_sq])

	var count := distances.size()
	var used := min(count, SLOTS)
	var features := []
	var ext_features := []
	var kind_features := []
	var v8_features := []
	for slot in range(used):
		var best := slot
		for j in range(slot + 1, count):
			if distances[j] < distances[best]:
				best = j
		if best != slot:
			var td = distances[slot]
			distances[slot] = distances[best]
			distances[best] = td
			var tf = feats[slot]
			feats[slot] = feats[best]
			feats[best] = tf
			var te = exts[slot]
			exts[slot] = exts[best]
			exts[best] = te
			var tk = kinds[slot]
			kinds[slot] = kinds[best]
			kinds[best] = tk
			var tv8 = v8s[slot]
			v8s[slot] = v8s[best]
			v8s[best] = tv8
		for value in feats[slot]:
			features.push_back(value)
		for value in exts[slot]:
			ext_features.push_back(value)
		kind_features.push_back(float(kinds[slot]))
		for value in v8s[slot]:
			v8_features.push_back(float(value))
	for _pad in range((SLOTS - used) * 7):
		ext_features.push_back(0.0)
	for _padk in range(SLOTS - used):
		kind_features.push_back(0.0)
	for _pad8 in range((SLOTS - used) * 2):
		v8_features.push_back(0.0)
	return {"base": features, "ext": ext_features, "kinds": kind_features, "v8": v8_features, "used": used}


func enemy_features(enemies: Array, px: float, py: float) -> Array:
	return enemy_features_with_ext(enemies, px, py)["base"]


func boss_features_v7(enemies: Array, px: float, py: float) -> Array:
	var cands := []
	for i in range(enemies.size()):
		var enemy = enemies[i]
		if not is_instance_valid(enemy) or _bool_field(enemy, "dead"):
			continue
		var is_el := _bool_field(enemy, "is_elite")
		var is_boss := (enemy is Boss) and not is_el
		if not is_boss and not is_el:
			continue
		var position: Vector2 = enemy.global_position
		var hp := _stat(enemy.current_stats, "health", "boss.health")
		var max_hp := _stat(enemy.max_stats, "health", "boss.max_health")
		var ratio := hp / max_hp if max_hp > 0.0 else 0.0
		if not (_finite(position.x) and _finite(position.y) and _finite(ratio)):
			continue
		var dx := position.x - px
		var dy := position.y - py
		cands.push_back([0 if is_boss else 1, dx * dx + dy * dy, i,
			1.0 if is_boss else 0.0, dx / arena_w, dy / arena_h, ratio])
	var out := []
	var chosen := []
	for _slot in range(2):
		var best := -1
		for j in range(cands.size()):
			if chosen.has(j):
				continue
			if best < 0:
				best = j
			else:
				var a = cands[j]
				var b = cands[best]
				if int(a[0]) < int(b[0]) or (int(a[0]) == int(b[0]) and float(a[1]) < float(b[1])):
					best = j
		if best >= 0:
			chosen.push_back(best)
			var c = cands[best]
			out.push_back(1.0)
			out.push_back(float(c[3]))
			out.push_back(float(c[4]))
			out.push_back(float(c[5]))
			out.push_back(float(c[6]))
		else:
			for _z in range(5):
				out.push_back(0.0)
	return out


func _finite(value: float) -> bool:
	return not (is_nan(value) or is_inf(value))


func projectile_features_with_vel(projectiles: Array, px: float, py: float) -> Dictionary:
	var cands := []
	var bh_cnt := 0
	for i in range(projectiles.size()):
		var node = projectiles[i]
		var position: Vector2 = node.global_position
		var dx := position.x - px
		var dy := position.y - py
		var d := dx * dx + dy * dy
		if node is BulletHellProjectile:
			bh_cnt += 1
		cands.push_back([d, i, node])
	var top_c := []
	var consumed := []
	var take_n := int(min(12, cands.size()))
	for _slot in range(take_n):
		var best := -1
		var best_d := 1e18
		for j in range(cands.size()):
			if consumed.has(j):
				continue
			var d: float = float(cands[j][0])
			if best < 0 or d < best_d:
				best_d = d
				best = j
		if best < 0:
			break
		consumed.push_back(best)
		top_c.push_back(cands[best])

	var features := []
	var vels := []
	var k_near := 0
	for slot in range(PROJ_SLOTS):
		if slot < top_c.size() and float(top_c[slot][0]) < PROJ_MAX_D2 and k_near == slot:
			var node = top_c[slot][2]
			var position: Vector2 = node.global_position
			var damage := _numeric(node.get_damage() if node.has_method("get_damage") else 0.0, 0.0, "projectile damage")
			features.push_back((position.x - px) / arena_w)
			features.push_back((position.y - py) / arena_h)
			features.push_back(damage * 0.1)
			var pv = node.get("velocity")
			if typeof(pv) == TYPE_VECTOR2 and _finite(pv.x) and _finite(pv.y):
				vels.push_back(pv.x / 500.0)
				vels.push_back(pv.y / 500.0)
			else:
				vels.push_back(0.0)
				vels.push_back(0.0)
			k_near += 1
		else:
			features.push_back(0.0)
			features.push_back(0.0)
			features.push_back(0.0)
			vels.push_back(0.0)
			vels.push_back(0.0)

	var v8_extra := []
	for slot in range(9):
		var ci := k_near + slot
		if ci < top_c.size():
			var node = top_c[ci][2]
			var position: Vector2 = node.global_position
			var damage := _numeric(node.get_damage() if node.has_method("get_damage") else 0.0, 0.0, "projectile damage")
			var vx := 0.0
			var vy := 0.0
			var pv = node.get("velocity")
			if typeof(pv) == TYPE_VECTOR2 and _finite(pv.x) and _finite(pv.y):
				vx = pv.x / 500.0
				vy = pv.y / 500.0
			v8_extra.push_back((position.x - px) / arena_w)
			v8_extra.push_back((position.y - py) / arena_h)
			v8_extra.push_back(vx)
			v8_extra.push_back(vy)
			v8_extra.push_back(damage * 0.1)
		else:
			for _z in range(5):
				v8_extra.push_back(0.0)
	return {
		"base": features,
		"vel": vels,
		"v8_extra": v8_extra,
		"enemy_proj_cnt": projectiles.size(),
		"bh_proj_cnt": bh_cnt,
	}


func projectile_features(projectiles: Array, px: float, py: float) -> Array:
	return projectile_features_with_vel(projectiles, px, py)["base"]


func _consumable_kind_code(node) -> float:
	var cdata = node.get("consumable_data")
	var mid := str(cdata.get("my_id")) if cdata != null else ""
	if mid == "consumable_fruit":
		return 1.0
	if mid == "consumable_item_box":
		return 2.0
	if mid == "consumable_legendary_item_box":
		return 3.0
	if mid == "consumable_poisoned_fruit":
		return -1.0
	return 0.5


func consumable_features_with_ext(consumables: Array, px: float, py: float) -> Dictionary:
	var best := -1
	var best_d := 1e18
	var cbest := -1
	var cbest_d := 1e18
	for i in range(consumables.size()):
		var node = consumables[i]
		var position: Vector2 = node.global_position
		var dx := position.x - px
		var dy := position.y - py
		var d := dx * dx + dy * dy
		if d < best_d:
			best_d = d
			best = i
		var code := _consumable_kind_code(node)
		if (code == 2.0 or code == 3.0) and d < cbest_d:
			cbest_d = d
			cbest = i
	var base := [0.0, 0.0]
	var ext := [0.0, 0.0, 0.0, 0.0, 0.0]
	if best >= 0:
		var node = consumables[best]
		var position: Vector2 = node.global_position
		base = [(position.x - px) / arena_w, (position.y - py) / arena_h]
		ext[0] = _consumable_kind_code(node)
	if cbest >= 0:
		var cnode = consumables[cbest]
		var cpos: Vector2 = cnode.global_position
		ext[1] = 1.0
		ext[2] = (cpos.x - px) / arena_w
		ext[3] = (cpos.y - py) / arena_h
		ext[4] = 1.0 if _consumable_kind_code(cnode) == 3.0 else 0.0
	return {"base": base, "ext": ext}


func nearest_consumable_features(consumables: Array, px: float, py: float) -> Array:
	return consumable_features_with_ext(consumables, px, py)["base"]


func material_features_v7(scene: Node, px: float, py: float) -> Array:
	var golds = scene.get("_active_golds") if scene != null else null
	if typeof(golds) != TYPE_ARRAY:
		return [0.0, 0.0, 0.0, 0.0]
	var best := -1
	var best_d := 1e18
	var cnt := 0
	var val_sum := 0
	for i in range(golds.size()):
		var gold = golds[i]
		if gold == null or not is_instance_valid(gold):
			continue
		var pos: Vector2 = gold.global_position
		if not (_finite(pos.x) and _finite(pos.y)):
			continue
		cnt += 1
		val_sum += int(_numeric(gold.get("value"), 1.0, "gold.value"))
		var dx := pos.x - px
		var dy := pos.y - py
		var d := dx * dx + dy * dy
		if d < best_d:
			best_d = d
			best = i
	var dx_out := 0.0
	var dy_out := 0.0
	if best >= 0:
		var bpos: Vector2 = golds[best].global_position
		dx_out = (bpos.x - px) / arena_w
		dy_out = (bpos.y - py) / arena_h
	return [dx_out, dy_out, float(cnt) / 50.0, float(val_sum) / 100.0]


func birth_features_v7(phase: int, scene: Node, px: float, py: float) -> Array:
	var out := []
	if phase == 1 or scene == null or not is_instance_valid(scene):
		for _z in range(16):
			out.push_back(0.0)
		return out
	var container = scene.get("_births_container")
	if container == null or not is_instance_valid(container):
		for _z2 in range(16):
			out.push_back(0.0)
		return out
	var cands := []
	for child in container.get_children():
		if child == null or not is_instance_valid(child) or not child.visible:
			continue
		var btype := int(child.get("type"))
		if btype != EntityType.ENEMY and btype != EntityType.BOSS:
			continue
		var req = child.get("request")
		if req != null and int(req.get("charmed_by")) >= 0:
			continue
		var pos: Vector2 = child.global_position
		if not (_finite(pos.x) and _finite(pos.y)):
			continue
		var dx := pos.x - px
		var dy := pos.y - py
		var rem := _numeric(child.get("_current_time_before_spawn"), 0.0, "birth.rem")
		if rem < 0.0:
			rem = 0.0
		cands.push_back([dx * dx + dy * dy, dx / arena_w, dy / arena_h, rem / 60.0])
	var chosen := []
	for _slot in range(4):
		var best := -1
		var best_d := 0.0
		for j in range(cands.size()):
			if chosen.has(j):
				continue
			var d := float(cands[j][0])
			if best < 0 or d < best_d:
				best = j
				best_d = d
		if best >= 0:
			chosen.push_back(best)
			var c = cands[best]
			out.push_back(1.0)
			out.push_back(float(c[1]))
			out.push_back(float(c[2]))
			out.push_back(float(c[3]))
		else:
			for _k in range(4):
				out.push_back(0.0)
	return out


func hazard_features_v7(phase: int, scene: Node, px: float, py: float) -> Array:
	var out := []
	if phase == 1 or scene == null or not is_instance_valid(scene):
		for _z in range(16):
			out.push_back(0.0)
		return out
	var cands := []
	var circles = ZoneService.forbidden_circles
	if typeof(circles) == TYPE_ARRAY:
		for entry in circles:
			if typeof(entry) == TYPE_DICTIONARY and entry.has("center"):
				var cpos = entry["center"]
				if typeof(cpos) == TYPE_VECTOR2 and _finite(cpos.x) and _finite(cpos.y):
					var dx := float(cpos.x) - px
					var dy := float(cpos.y) - py
					cands.push_back([dx * dx + dy * dy, 1.0, dx / arena_w, dy / arena_h, 70.0 / 200.0])
	var gpe = scene.get("_gpe_container")
	if gpe != null and is_instance_valid(gpe):
		for child in gpe.get_children():
			if child == null or not is_instance_valid(child):
				continue
			var htype := 0.0
			var base_r := 0.0
			if child is AcidPuddle:
				if not child.is_active():
					continue
				htype = 2.0
				base_r = 40.0
			elif child is PetrolPuddle:
				if not child.is_active():
					continue
				htype = 3.0
				base_r = 30.0
			else:
				continue
			var pos: Vector2 = child.global_position
			if not (_finite(pos.x) and _finite(pos.y)):
				continue
			var tscale = child.get("_target_scale")
			var sx := float(tscale.x) if typeof(tscale) == TYPE_VECTOR2 else 1.0
			var dx := pos.x - px
			var dy := pos.y - py
			cands.push_back([dx * dx + dy * dy, htype, dx / arena_w, dy / arena_h, (base_r * sx) / 200.0])
	var chosen := []
	for _slot in range(4):
		var best := -1
		var best_d := 0.0
		for j in range(cands.size()):
			if chosen.has(j):
				continue
			var d := float(cands[j][0])
			if best < 0 or d < best_d:
				best = j
				best_d = d
		if best >= 0:
			chosen.push_back(best)
			var c = cands[best]
			out.push_back(float(c[1]))
			out.push_back(float(c[2]))
			out.push_back(float(c[3]))
			out.push_back(float(c[4]))
		else:
			for _k in range(4):
				out.push_back(0.0)
	return out


func weapon_can_combine_v7() -> Array:
	var out := []
	var owned = RunData.get_player_weapons(0)
	for slot in range(WEAPON_SLOTS):
		if typeof(owned) == TYPE_ARRAY and slot < owned.size() and owned[slot] != null:
			out.push_back(1.0 if bool(RunData.can_combine(owned[slot], 0)) else 0.0)
		else:
			out.push_back(0.0)
	return out


func enemy_sector_density_v7(enemies: Array, px: float, py: float) -> Array:
	var sec := [0, 0, 0, 0, 0, 0, 0, 0]
	for i in range(enemies.size()):
		var enemy = enemies[i]
		if enemy == null or not is_instance_valid(enemy) or _bool_field(enemy, "dead"):
			continue
		var pos: Vector2 = enemy.global_position
		if not (_finite(pos.x) and _finite(pos.y)):
			continue
		var dx := pos.x - px
		var dy := pos.y - py
		var adx := -dx if dx < 0.0 else dx
		var ady := -dy if dy < 0.0 else dy
		var idx := (4 if dy < 0.0 else 0) | (2 if dx < 0.0 else 0) | (1 if ady > adx else 0)
		sec[idx] = int(sec[idx]) + 1
	var out := []
	for k in range(8):
		out.push_back(float(sec[k]) / 20.0)
	return out


func tree_features_v7(phase: int, scene: Node, px: float, py: float) -> Array:
	if phase == 1 or scene == null or not is_instance_valid(scene):
		return [0.0, 0.0, 0.0]
	var sp = scene.get_node_or_null("EntitySpawner")
	var neutrals = sp.get("neutrals") if sp != null and is_instance_valid(sp) else null
	if typeof(neutrals) != TYPE_ARRAY:
		return [0.0, 0.0, 0.0]
	var best_dx := 0.0
	var best_dy := 0.0
	var best_d := 0.0
	var has_best := false
	var cnt := 0
	for tr in neutrals:
		if tr == null or not is_instance_valid(tr) or _bool_field(tr, "dead"):
			continue
		var pos: Vector2 = tr.global_position
		if not (_finite(pos.x) and _finite(pos.y)):
			continue
		cnt += 1
		var dx := pos.x - px
		var dy := pos.y - py
		var d := dx * dx + dy * dy
		if not has_best or d < best_d:
			has_best = true
			best_d = d
			best_dx = dx
			best_dy = dy
	return [
		(best_dx / arena_w) if has_best else 0.0,
		(best_dy / arena_h) if has_best else 0.0,
		float(cnt) / 20.0,
	]


func pending_counts_v7(phase: int, scene: Node, crate_open: bool) -> Array:
	if phase == 1 or scene == null or not is_instance_valid(scene):
		return [0.0, 0.0]
	var up_n := 0
	var cr_n := 0
	var ups = scene.get("_upgrades_to_process")
	if typeof(ups) == TYPE_ARRAY and ups.size() > 0 and typeof(ups[0]) == TYPE_ARRAY:
		up_n = ups[0].size()
	if phase == 2 and not crate_open:
		up_n += 1
	var cons = scene.get("_consumables_to_process")
	if typeof(cons) == TYPE_ARRAY and cons.size() > 0 and typeof(cons[0]) == TYPE_ARRAY:
		cr_n = cons[0].size()
	return [float(up_n) / 5.0, float(cr_n) / 5.0]


func _extract_effect_options_v7(data) -> Array:
	if data == null or not _bool_field(data, "is_meca"):
		return [0.0, 0.0, 0.0, 0.0]
	var opts := []
	var effects = data.get("effects")
	if typeof(effects) == TYPE_ARRAY:
		for eff in effects:
			if eff != null and (eff is EffectOption):
				opts.push_back(eff)
				if opts.size() >= 2:
					break
	var out := [0.0, 0.0, 0.0, 0.0]
	for k in range(min(2, opts.size())):
		var key := str(opts[k].get("key"))
		var sid := upgrade_stat_id(key)
		if sid >= 0 and sid != BT_STAT_NONE:
			out[2 * k] = float(sid + 1) / 20.0
		out[2 * k + 1] = _numeric(opts[k].get("value"), 0.0, "meca_opt.value") / 20.0
	return out


func shop_meca_features_v7(phase: int, offers: Array, shop_container) -> Array:
	var out := []
	if phase != 1:
		for _z in range(28):
			out.push_back(0.0)
		return out
	var currency := _numeric(RunData.get_player_currency(0), 0.0, "shop_meca.currency")
	var purchase_ready := false
	if shop_container != null and is_instance_valid(shop_container):
		var delay = shop_container.get("_is_delay_active")
		if typeof(delay) == TYPE_BOOL:
			purchase_ready = not delay
	for i in range(SHOP_OFFERS):
		if i < offers.size() and offers[i] != null:
			var offer = offers[i]
			var data = offer.item_data
			if data is WeaponData and _bool_field(data, "is_meca"):
				var dprice := _numeric(offer.get_dismantle_price() if offer.has_method("get_dismantle_price") else 0.0, 0.0, "shop_meca.dismantle_price")
				var can_dis := 1.0 if (purchase_ready and currency >= dprice) else 0.0
				var opts := _extract_effect_options_v7(data)
				out.push_back(1.0)
				out.push_back(dprice / 100.0)
				out.push_back(can_dis)
				for ov in opts:
					out.push_back(float(ov))
				continue
		for _k in range(7):
			out.push_back(0.0)
	return out


func weapon_meca_features_v7(phase: int, scene: Node) -> Array:
	var out := []
	var owned = RunData.get_player_weapons(0)
	var evo_on := bool(ProgressData.is_evolution_active())
	var parts := int(_numeric(RunData.get_player_meca_parts(0), 0.0, "meca_parts"))
	var popup_cache = null
	if phase == 1 and scene != null and is_instance_valid(scene) and scene.has_method("_get_item_popup"):
		var pop = scene.call("_get_item_popup", 0)
		if pop != null and is_instance_valid(pop):
			popup_cache = pop.get("_upgrade_preview_cache")
	for slot in range(WEAPON_SLOTS):
		if typeof(owned) == TYPE_ARRAY and slot < owned.size() and owned[slot] != null:
			var w = owned[slot]
			var is_m := 1.0 if _bool_field(w, "is_meca") else 0.0
			var rank := int(_numeric(w.get("meca_rank"), 0.0, "wpn.meca_rank"))
			var power := int(_numeric(w.get("meca_power"), 0.0, "wpn.meca_power"))
			var can_mech := 1.0 if (phase == 1 and evo_on and bool(ItemService.can_weapon_be_mechanized(w)) and parts >= rank + 1) else 0.0
			var opts := [0.0, 0.0, 0.0, 0.0]
			if phase == 1 and typeof(popup_cache) == TYPE_DICTIONARY and popup_cache.has(w.get_instance_id()):
				opts = _extract_effect_options_v7(popup_cache[w.get_instance_id()])
			out.push_back(is_m)
			out.push_back(float(rank) / 8.0)
			out.push_back(float(power) / 20.0)
			out.push_back(can_mech)
			for ov in opts:
				out.push_back(float(ov))
		else:
			for _k in range(8):
				out.push_back(0.0)
	return out


func wave_forecast_v7(phase: int, scene: Node) -> Array:
	var is_horde := 1.0 if (phase != 1 and scene != null and _bool_field(scene, "_is_horde_wave")) else 0.0
	var is_fog := 1.0 if (phase != 1 and scene != null and _bool_field(scene, "_is_fog_wave")) else 0.0
	var next_w := int(RunData.current_wave) + 1
	var endless := bool(RunData.is_endless_run)
	var in_range := endless or next_w <= int(waves)
	var next_elite := 0.0
	var next_horde := 0.0
	if in_range:
		var elites_spawn = RunData.elites_spawn
		if typeof(elites_spawn) == TYPE_ARRAY:
			for ev in elites_spawn:
				if typeof(ev) == TYPE_ARRAY and ev.size() >= 2 and int(ev[0]) == next_w:
					if int(ev[1]) == EliteType.ELITE:
						next_elite = 1.0
					elif int(ev[1]) == EliteType.HORDE:
						next_horde = 1.0
	var extra_next = RunData.get_player_effect(Keys.extra_enemies_next_wave_hash, 0)
	if typeof(extra_next) == TYPE_ARRAY:
		for entry in extra_next:
			if typeof(entry) == TYPE_ARRAY and entry.size() >= 1 and str(entry[0]).find("group_elite") >= 0:
				next_elite = 1.0
				break
	var next_boss := 1.0 if (next_w == int(waves) or (endless and next_w > int(waves) and (next_w % 10) == 0)) else 0.0
	return [is_horde, is_fog, next_elite, next_horde, next_boss]


func _upgrade_offer_v7_pair(data) -> Array:
	if data == null or not (data is UpgradeData):
		return [0.0, 0.0]
	var best_key := ""
	var best_value := 0.0
	for effect in data.effects:
		if effect == null:
			continue
		var raw_key = effect.get("key")
		var key := "?" if raw_key == null else str(raw_key)
		var raw = effect.get("value")
		if typeof(raw) != TYPE_REAL and typeof(raw) != TYPE_INT:
			continue
		if abs(float(raw)) > abs(best_value):
			best_key = key
			best_value = float(raw)
	if best_key == "":
		return [0.0, 0.0]
	var stat_id := upgrade_stat_id(best_key)
	if stat_id == BT_STAT_NONE:
		return [0.0, best_value / 60.0]
	var tier := float(int(data.get("tier")) + 1)
	return [tier / 4.0, best_value / 60.0]


# ---------------------------------------------------------------------------
# Shop / level-up offers
#
# During combat the core's own shop[]/lvl_offers[] entries are 0, so the
# inactive encoding below is exactly what bt_core_observe would emit.  In the
# shop/level-up phases the bridge reads the live offers; an offer it cannot map
# onto the core tables keeps the inactive encoding and is reported in
# `unmapped_live` with the offer id, its effect keys and the reason.
# ---------------------------------------------------------------------------

func shop_slot_features(item_index: int, materials: float, live_price: float = -1.0) -> Array:
	if not tables.has("items") or item_index < 0:
		return [0.0, 0.0, 0.0, 0.0]
	var items: Array = tables["items"]
	var item: Dictionary = items[item_index]
	var price := _numeric(item.get("price", 0), 0.0, "item price")
	if live_price >= 0.0:
		price = live_price
	var mag := _numeric(item.get("mag", 0.0), 0.0, "item dominant magnitude")
	return [
		_numeric(item.get("tier", 0), 0.0, "item tier") / 4.0,
		1.0 if materials >= price else 0.0,
		_numeric(item.get("dom", 0), 0.0, "item dominant stat") / 10.0,
		clamp(mag * 0.1, -1.0, 1.0)
	]


func upgrade_slot_features(upgrade_index: int) -> Array:
	if not tables.has("upgrades") or upgrade_index < 0:
		return [0.0, 0.0]
	var upgrades: Array = tables["upgrades"]
	var upgrade: Dictionary = upgrades[upgrade_index]
	return [
		_numeric(upgrade.get("stat", 0), 0.0, "upgrade stat") / 12.0,
		clamp(_numeric(upgrade.get("value", 0.0), 0.0, "upgrade value") * 0.1, -1.0, 1.0)
	]


# ---------------------------------------------------------------------------
# Owned weapons, typed shop offers, profile  (FROZEN map, WeaponSchema)
#
# weapon block [79..126]: six slots x 8, slot i base 79+8i:
#   id (canon+1)/(N_WEAPONS+1), tier/4 (table row), kind (table row),
#   clamp(cooldown_left/cooldown, 0, 1) in ticks, damage*0.1, max_range/2048,
#   crit_chance, cursed.  Empty slot = eight zeros; id 0.0 is the only empty
#   sentinel (weapon id 0 is real, so it emits 1/(N+1) != 0).
# Source of each field, by phase (shared rule with WeaponSchema):
#   * arena (phase 0) and level-up (phase 2): the live Player's Weapon nodes
#     give cooldown/damage/range/crit; tier/kind come from the BT_WEAPONS row.
#   * shop (phase 1): the arena scene (and its Weapon nodes) is gone, so the
#     owned inventory is read live from RunData.get_player_weapons(0) (real
#     WeaponData in slot order), damage/range/crit resolved through the game's
#     own WeaponService.init_melee_stats/init_ranged_stats, and cooldown = 0.0
#     (no live scene: the source emits 0 there too).  Never a cached arena
#     snapshot - that would hide buy/recycle/combine effects from the next row.
# ---------------------------------------------------------------------------

func _bool_field(source, key: String) -> bool:
	if source == null or not is_instance_valid(source):
		return false
	var value = source.get(key)
	if typeof(value) == TYPE_BOOL:
		return value
	return false


func _empty_weapon_features() -> Array:
	var out := []
	for _i in range(WEAPON_FIELDS):
		out.push_back(0.0)
	return out


# Encodes one owned weapon slot from its live Weapon node.  tier and kind come
# from the BT_WEAPONS row (canonical id = row index); cooldown/damage/range/crit
# come from the live node's current_stats (the per-run effective values, not the
# table's base).  Records the reason and returns [] when the id is unknown.
func weapon_live_features(node, slot: int) -> Array:
	# The live Weapon node carries the family stem (WeaponData.weapon_id) and its
	# own tier; the unique per-tier row is (stem, tier).
	var stem := str(node.get("weapon_id"))
	var tier_raw = node.get("tier")
	if typeof(tier_raw) != TYPE_INT:
		_unmapped("weapon[%d]: %s live tier unavailable (%s)" % [slot, stem, str(tier_raw)])
		return []
	var live_tier := int(tier_raw)
	var index := weapon_index_by_live(stem, live_tier)
	if index < 0:
		_unmapped("weapon[%d]: %s tier %d is not a BT_WEAPONS row" % [slot, stem, live_tier])
		return []
	var row: Dictionary = weapons[index]
	var stats = node.get("current_stats")
	var cd_value = stats.get("cooldown") if stats != null and is_instance_valid(stats) else 0.0
	var cd := _numeric(cd_value, 0.0, "weapon[%d] cooldown" % slot)
	var cd_left := _numeric(node.get("_current_cooldown"), 0.0, "weapon[%d] cooldown_left" % slot)
	var damage := _numeric(stats.get("damage") if stats != null and is_instance_valid(stats) else 0.0,
		0.0, "weapon[%d] damage" % slot)
	var max_range := _numeric(stats.get("max_range") if stats != null and is_instance_valid(stats) else 0.0,
		0.0, "weapon[%d] max_range" % slot)
	var crit := _numeric(stats.get("crit_chance") if stats != null and is_instance_valid(stats) else 0.0,
		0.0, "weapon[%d] crit_chance" % slot)
	var cooldown_frac := 0.0
	if cd > 0.0:
		cooldown_frac = clamp(cd_left / cd, 0.0, 1.0)
	return [
		float((index & OBS_ID_LO_MASK) + 1),
		_numeric(row.get("tier", 0), 0.0, "weapon[%d] tier" % slot) / 4.0,
		_numeric(row.get("kind", 0), 0.0, "weapon[%d] kind" % slot),
		cooldown_frac,
		damage * 0.1,
		max_range / arena_w,
		crit,
		1.0 if _bool_field(node, "is_cursed") else 0.0
	]


func _weapon_live_id_hi(node) -> float:
	if node == null or not is_instance_valid(node):
		return 0.0
	var stem := str(node.get("weapon_id"))
	var tier_raw = node.get("tier")
	if typeof(tier_raw) != TYPE_INT:
		return 0.0
	var index := weapon_index_by_live(stem, int(tier_raw))
	if index < 0:
		return 0.0
	return float(index >> OBS_ID_HI_SHIFT)


func _weapon_rundata_id_hi(data) -> float:
	if data == null:
		return 0.0
	var index := weapon_index_by_my_id(str(data.get("my_id")))
	if index < 0:
		return 0.0
	return float(index >> OBS_ID_HI_SHIFT)


# Builds the 48 weapon floats from the live owned inventory.  Returns
# {"values": Array, "live": bool, "ok": bool, "source": String}.  `ok` is false
# (and a reason is recorded) when a live id was unknown or no live source exists,
# so the caller marks the row incomplete rather than claiming an invented weapon.
#   * `player` present (arena combat, level-up): the live Weapon nodes.
#   * else in the shop phase: RunData.get_player_weapons(0), the persistent
#     inventory the shop handlers mutate (so the pre-action row reflects the
#     effect of the previous action, and nothing is cached or stale).
func weapon_block(player, phase: int) -> Dictionary:
	var values: Array = []
	var nodes: Array = []
	var live := false
	if player != null and is_instance_valid(player):
		var current = player.get("current_weapons")
		if typeof(current) == TYPE_ARRAY:
			nodes = current
			live = true
	if live:
		var ok := true
		var id_hi := []
		for slot in range(WEAPON_SLOTS):
			var slot_features := []
			if slot < nodes.size() and nodes[slot] != null and is_instance_valid(nodes[slot]):
				slot_features = weapon_live_features(nodes[slot], slot)
				if slot_features.empty():
					ok = false
					slot_features = _empty_weapon_features()
					id_hi.push_back(0.0)
				else:
					id_hi.push_back(_weapon_live_id_hi(nodes[slot]))
			else:
				slot_features = _empty_weapon_features()
				id_hi.push_back(0.0)
			for value in slot_features:
				values.push_back(value)
		return {"values": values, "id_hi": id_hi, "live": true, "ok": ok, "source": "arena_weapon_nodes"}
	if phase == 1:
		var owned: Array = RunData.get_player_weapons(0)
		var ok := true
		var id_hi := []
		for slot in range(WEAPON_SLOTS):
			var slot_features := []
			if slot < owned.size() and owned[slot] != null:
				slot_features = weapon_rundata_features(owned[slot], slot)
				if slot_features.empty():
					ok = false
					slot_features = _empty_weapon_features()
					id_hi.push_back(0.0)
				else:
					id_hi.push_back(_weapon_rundata_id_hi(owned[slot]))
			else:
				slot_features = _empty_weapon_features()
				id_hi.push_back(0.0)
			for value in slot_features:
				values.push_back(value)
		return {"values": values, "id_hi": id_hi, "live": false, "ok": ok, "source": "run_data_inventory"}
	_missing("weapon slots unavailable: no live Player node and phase %d has no owned-inventory source" % phase)
	var zeros := []
	for _i in range(WEAPON_SLOTS * WEAPON_FIELDS):
		zeros.push_back(0.0)
	var zero_hi := []
	for _i in range(WEAPON_SLOTS):
		zero_hi.push_back(0.0)
	return {"values": zeros, "id_hi": zero_hi, "live": false, "ok": false, "source": "none"}


# Resolves a durable WeaponData's effective stats through the game's own
# WeaponService (weapon.gd:init_stats calls exactly these), so the shop row's
# damage/range/crit are the source-resolved values, not a copied formula.
func _resolve_weapon_stats(data):
	var base = data.get("stats")
	if base == null or not is_instance_valid(base):
		_missing("weapon %s has no base stats resource" % str(data.get("my_id")))
		return null
	var args = WeaponServiceInitStatsArgs.new()
	args.sets = data.get("sets")
	args.effects = data.get("effects")
	# Mirrors weapon.gd init_stats(): ranged stats go through init_ranged_stats,
	# everything else through init_melee_stats.
	if base is RangedWeaponStats:
		return WeaponService.init_ranged_stats(base, 0, false, args)
	if base is MeleeWeaponStats:
		return WeaponService.init_melee_stats(base, 0, args)
	_missing("weapon %s base stats are neither MeleeWeaponStats nor RangedWeaponStats (%s)"
		% [str(data.get("my_id")), str(base.get_class())])
	return null


# Encodes one owned weapon slot from its durable WeaponData (shop phase): id is
# the unique per-tier my_id -> BT_WEAPONS row, tier/kind from the row, cooldown
# 0.0 (no live arena scene), damage/range/crit from the WeaponService-resolved
# stats, cursed from the resource.
func weapon_rundata_features(data, slot: int) -> Array:
	var my_id := str(data.get("my_id"))
	var index := weapon_index_by_my_id(my_id)
	if index < 0:
		_unmapped("weapon[%d]: %s is not in BT_WEAPONS" % [slot, my_id])
		return []
	var row: Dictionary = weapons[index]
	var stats = _resolve_weapon_stats(data)
	var damage := _numeric(stats.get("damage") if stats != null and is_instance_valid(stats) else 0.0,
		0.0, "weapon[%d] damage" % slot)
	var max_range := _numeric(stats.get("max_range") if stats != null and is_instance_valid(stats) else 0.0,
		0.0, "weapon[%d] max_range" % slot)
	var crit := _numeric(stats.get("crit_chance") if stats != null and is_instance_valid(stats) else 0.0,
		0.0, "weapon[%d] crit_chance" % slot)
	return [
		float((index & OBS_ID_LO_MASK) + 1),
		_numeric(row.get("tier", 0), 0.0, "weapon[%d] tier" % slot) / 4.0,
		_numeric(row.get("kind", 0), 0.0, "weapon[%d] kind" % slot),
		0.0,   # shop phase: no live arena Weapon node -> the source emits 0
		damage * 0.1,
		max_range / arena_w,
		crit,
		1.0 if _bool_field(data, "is_cursed") else 0.0
	]


func offer_block_with_hi(phase: int, offers: Array) -> Dictionary:
	var values: Array = []
	var id_hi: Array = []
	for i in range(SHOP_OFFERS):
		var offer_type := SHOP_OFFER_EMPTY
		var id_value := 0.0
		var hi_value := 0.0
		var cursed := 0.0
		if phase == 1 and i < offers.size() and offers[i] != null:
			var data = offers[i].item_data
			if data is WeaponData:
				var widx := weapon_index_by_my_id(str(data.my_id))
				if widx >= 0:
					offer_type = SHOP_OFFER_WEAPON
					id_value = float((widx & OBS_ID_LO_MASK) + 1)
					hi_value = float(widx >> OBS_ID_HI_SHIFT)
				else:
					_unmapped("shop_offer[%d]: %s is not in BT_WEAPONS" % [i, str(data.my_id)])
			elif data is ItemData:
				var iidx := item_index_by_id(str(data.my_id))
				if iidx >= 0:
					offer_type = SHOP_OFFER_ITEM
					id_value = float((iidx & OBS_ID_LO_MASK) + 1)
					hi_value = float(iidx >> OBS_ID_HI_SHIFT)
				else:
					_unmapped("shop_offer[%d]: %s is not in BT_ITEMS" % [i, str(data.my_id)])
			else:
				_unmapped("shop_offer[%d]: offer data is not ItemData/WeaponData (%s)"
					% [i, str(data) if data != null else "<null>"])
			cursed = 1.0 if _bool_field(data, "is_cursed") else 0.0
		values.push_back(offer_type)
		values.push_back(id_value)
		values.push_back(cursed)
		id_hi.push_back(hi_value)
	return {"values": values, "id_hi": id_hi}


func offer_block(phase: int, offers: Array) -> Array:
	return offer_block_with_hi(phase, offers)["values"]


func profile_block() -> Array:
	var values := []
	var character = RunData.get_player_character(0)
	var character_id := -1
	if character != null:
		character_id = character_index_by_id(str(character.get("my_id")))
	if character_id < 0:
		_missing("profile character id unavailable (%s)" % (str(character) if character != null else "<null>"))
		values.push_back(0.0)
	else:
		values.push_back(float(character_id + 1))
	var slot_limit := _numeric(RunData.get_player_effect(Keys.weapon_slot_hash, 0), 0.0,
		"profile weapon slot limit")
	values.push_back(slot_limit / WEAPON_SLOT_LIMIT_DIVISOR)
	return values


# Actionable shop block [141..160], mirroring bt_weapon_observe_append:
#   [141] currency flag: 1.0 when the run's shop currency is stat_max_hp
#         (Demon hp_shop, run_data.gd:1429-1437 get_player_currency), else 0.0
#         for gold.  It describes the four offer prices below.
#   offer i base 142 + 4*i: exact price in the run's shop currency units (the
#         live ShopItem.value, already ceil(/20) under hp_shop via
#         shop_item.gd:138), the game's own weapon buy gate eligibility
#         (container._can_weapon_be_bought, shop_items_container.gd:97-135; an
#         item gates on currency only, :56-65), affordability against
#         get_player_currency, and buyability including the purchase delay.
#   [158..160] reroll price / free / available, always GOLD even for Demon
#         (base_shop.gd:400-410 tests and removes get_player_gold, never
#         get_player_currency).
# Outside the shop phase (or with no live offer) every field is 0.0 - the
# core-empty encoding - and a value that could not be read is reported, never
# guessed.
func shop_action_block(phase: int, offers: Array, container, scene) -> Array:
	var values := []
	values.push_back(1.0 if phase == 1 and RunData.get_player_effect_bool(Keys.hp_shop_hash, 0) else 0.0)
	var currency := _numeric(RunData.get_player_currency(0), 0.0, "player shop currency") if phase == 1 else 0.0
	var purchase_ready := false
	if phase == 1:
		if container == null or not is_instance_valid(container):
			_missing("shop purchase delay unavailable")
		else:
			var delay = container.get("_is_delay_active")
			if typeof(delay) != TYPE_BOOL:
				_missing("shop purchase delay is not a boolean")
			else:
				purchase_ready = not delay
	for i in range(SHOP_OFFERS):
		var price := 0.0
		var eligible := 0.0
		var affordable := 0.0
		var buyable := 0.0
		if phase == 1 and i < offers.size() and offers[i] != null:
			var offer = offers[i]
			var data = offer.item_data
			if data is WeaponData:
				price = _numeric(offer.value, 0.0, "shop_offer[%d] price" % i)
				eligible = 1.0 if weapon_offer_eligible(container, offer) else 0.0
				affordable = 1.0 if currency >= price else 0.0
				buyable = 1.0 if eligible > 0.0 and affordable > 0.0 and purchase_ready else 0.0
			elif data is ItemData:
				price = _numeric(offer.value, 0.0, "shop_offer[%d] price" % i)
				eligible = 1.0   # items gate on currency only (container:56-65)
				affordable = 1.0 if currency >= price else 0.0
				buyable = affordable if purchase_ready else 0.0
			else:
				_unmapped("shop_action[%d]: offer data is not ItemData/WeaponData (%s)"
					% [i, str(data) if data != null else "<null>"])
		values.push_back(price)
		values.push_back(eligible)
		values.push_back(affordable)
		values.push_back(buyable)
	for value in reroll_features(phase, scene):
		values.push_back(value)
	return values


# The shop scene's own live weapon buy gate.  `_can_weapon_be_bought`
# (shop_items_container.gd:97-135) is pure and is the exact rule the core's
# bt_wshop_can_buy models; the only difference is lock_current_weapons, which no
# Bull/Knight/Demon effect produces, so the two agree on every reachable profile.
func weapon_offer_eligible(container, offer) -> bool:
	if container == null or not is_instance_valid(container) or not container.has_method("_can_weapon_be_bought"):
		_missing("weapon offer eligibility unavailable (no shop items container)")
		return false
	var result = container.call("_can_weapon_be_bought", offer)
	if typeof(result) == TYPE_BOOL:
		return result
	_missing("weapon offer eligibility returned %s" % str(result))
	return false


# Reroll button state [158..160], read from the live BaseShop (the shop scene):
# _reroll_price[0] is already 0 while a free reroll is pending
# (base_shop.gd:479-483), _free_rerolls / _has_bonus_free_reroll say why, and
# availability is the exact :406-410 gate (gold, not get_player_currency).
func reroll_features(phase: int, scene) -> Array:
	if phase != 1:
		return [0.0, 0.0, 0.0]
	var prices = scene.get("_reroll_price") if scene != null and is_instance_valid(scene) else null
	if typeof(prices) != TYPE_ARRAY or prices.size() < 1:
		_missing("shop reroll price unavailable (scene exposes no _reroll_price)")
		return [0.0, 0.0, 0.0]
	var price := _numeric(prices[0], 0.0, "reroll price")
	var free := false
	var frees = scene.get("_free_rerolls")
	if typeof(frees) != TYPE_ARRAY or frees.size() < 1:
		_missing("shop free-reroll count unavailable")
		return [0.0, 0.0, 0.0]
	if int(frees[0]) > 0:
		free = true
	var bonus = scene.get("_has_bonus_free_reroll")
	if typeof(bonus) != TYPE_ARRAY or bonus.size() < 1:
		_missing("shop bonus-reroll state unavailable")
		return [0.0, 0.0, 0.0]
	if bonus[0]:
		free = true
	var gold := _numeric(RunData.get_player_gold(0), 0.0, "player gold")
	return [price, 1.0 if free else 0.0, 1.0 if (free or gold >= price) else 0.0]


# Encodes one live level-up offer exactly like bt_core_observe would have from
# BT_UPGRADES: (stat / 12.0f, clamp(value * 0.1f, -1, 1)).  The offer's dominant
# effect (the same largest-|value| rule the core uses for an item's dom) gives
# the game effect key; the emitted contract maps that to the core stat id and
# the core's own (stat, tier) row must exist and agree on the value, because the
# live value is what the game actually applied (it already includes any
# level_upgrades_modifications the run has).
# Returns [] when the slot has no offer resource (the caller then writes the
# core's empty-slot encoding) or when the offer cannot be mapped; only the
# latter is recorded as unmapped, which is what marks a row incomplete.
func upgrade_offer_features(data, slot: int) -> Array:
	if data == null:
		# No offer resource: the game legitimately shows fewer than four choices,
		# and a held item box leaves nodes without data.  That is the core's own
		# empty-slot case (bt_core_observe writes BT_UPGRADES[0]'s encoding when
		# lvl_offers[i] is unset), NOT a live offer that failed to map, so it is a
		# note and the caller keeps the empty encoding with a complete row.  Only a
		# non-null resource that cannot be mapped marks the row incomplete.
		_note("level_up[%d]: no offer resource (empty-slot encoding)" % slot)
		return []
	if not (data is UpgradeData):
		var what := str(data)
		if data is Object:
			what = "%s id=%s" % [data.get_class(), str(data.get("my_id"))]
		_unmapped("level_up[%d]: not UpgradeData (%s)" % [slot, what])
		return []
	var id := str(data.get("my_id"))
	var best_key := ""
	var best_value := 0.0
	var numeric_seen := false
	var keys := []
	for effect in data.effects:
		if effect == null:
			continue
		var raw_key = effect.get("key")
		var key := "?" if raw_key == null else str(raw_key)
		keys.push_back(key)
		var raw = effect.get("value")
		if typeof(raw) != TYPE_REAL and typeof(raw) != TYPE_INT:
			continue
		if abs(float(raw)) > abs(best_value):
			numeric_seen = true
			best_key = key
			best_value = float(raw)
	if best_key == "":
		if numeric_seen:
			_unmapped("level_up[%d]: %s dominant effect carries no key (keys %s)" % [slot, id, str(keys)])
		else:
			_unmapped("level_up[%d]: %s has no numeric effect (keys %s)" % [slot, id, str(keys)])
		return []
	var stat_id := upgrade_stat_id(best_key)
	if stat_id < 0:
		var pool_note := ""
		if unpooled.has(id):
			pool_note = ", resource %s is real but outside the level-up pool" % id
		_unmapped("level_up[%d]: %s key=%s has no core stat id (keys %s%s)"
			% [slot, id, best_key, str(keys), pool_note])
		return []
	var tier := int(data.get("tier")) + 1
	var pool_key := stat_id * 8 + (tier - 1)
	if not pool_values.has(pool_key):
		var why := ""
		if unpooled.has(id):
			why = ", resource %s is outside the level-up pool" % id
		_unmapped("level_up[%d]: %s maps to stat %d (%s) tier %d, which is not a BT_UPGRADES row%s"
			% [slot, id, stat_id, stat_display_name(stat_id), tier, why])
		return []
	var table_value := float(pool_values[pool_key])
	var expected_value := table_value
	if stat_id != BT_STAT_NONE:
		# item_service.gd:590-599: a pooled offer's effect values are the table
		# value scaled by level_upgrades_modifications and truncated with int(),
		# so that is what the live offer carries.  A BT_STAT_NONE row is never
		# scaled (brotato_core.h:1854) and the weapon-slot path bypasses
		# get_upgrade_data entirely (item_service.gd:550-556).
		var level_mod := float(RunData.get_player_effect(Keys.level_upgrades_modifications_hash, 0))
		if level_mod != 0.0:
			expected_value = float(int(table_value * (1.0 + level_mod / 100.0)))
	if abs(best_value - expected_value) > 0.0001:
		_unmapped("level_up[%d]: %s stat %d tier %d live value %s != core BT_UPGRADES value %s (modified expectation %s)"
			% [slot, id, stat_id, tier, str(best_value), str(table_value), str(expected_value)])
		return []
	return [float(stat_id) / 12.0, clamp(best_value * 0.1, -1.0, 1.0)]


# ---------------------------------------------------------------------------
# Observation
# ---------------------------------------------------------------------------

func observe(tree: SceneTree, player, phase: int, wave_timer, fallback_position := Vector2.ZERO) -> Dictionary:
	unmapped_live.clear()
	sample_errors.clear()
	if fast_v44:
		return observe_v44(tree, player, phase, wave_timer, fallback_position, fast_v45)
	if fast_ext:
		return observe_clean_192(tree, player, phase, wave_timer, fallback_position)
	var total_obs_size := active_obs_size()
	var obs := PoolRealArray()
	obs.resize(total_obs_size)
	# PoolRealArray.resize() does not initialise the elements it grows: a fresh
	# float32 array can carry a previous allocation's memory (observed on Linux:
	# obs[36] = 2.89e10, obs[48] = 5.87e17, and NaN patterns in the skipped enemy
	# slots).  The core's contract is 0 for an absent enemy/projectile/consumable,
	# so the buffer is zeroed explicitly before any block writes into it.
	for i in range(total_obs_size):
		obs[i] = 0.0

	var scene = tree.current_scene if tree != null else null
	# Shop/level-up states have no Player node; the caller then supplies the last
	# real arena position (recorded per row as position_carried).
	var position: Vector2 = fallback_position
	if player != null and is_instance_valid(player):
		position = player.global_position
	var px := position.x
	var py := position.y

	# --- player -----------------------------------------------------------
	var hp := _numeric(RunData.get_player_current_health(0), 0.0, "player health")
	var max_hp := _numeric(RunData.get_player_max_health(0), 0.0, "player max health")
	var regen := _numeric(Utils.get_stat(Keys.stat_hp_regeneration_hash, 0), 0.0, "player regen")
	var armor := _numeric(Utils.get_stat(Keys.stat_armor_hash, 0), 0.0, "player armor")
	var materials := _numeric(RunData.get_player_gold(0), 0.0, "player materials")
	var level := _numeric(RunData.get_player_level(0), 0.0, "player level")
	var xp := _numeric(RunData.get_player_xp(0), 0.0, "player xp")
	var xp_need := _numeric(RunData.get_next_level_xp_needed(0), 0.0, "player xp_need")

	var iframe := 0.0
	var timer = player.get("_invincibility_timer") if player != null and is_instance_valid(player) else null
	if timer != null and is_instance_valid(timer):
		iframe = 1.0 if (not timer.is_stopped() and timer.time_left > 0.0) else 0.0
	elif phase != 1:
		_missing("player InvincibilityTimer unavailable")

	obs[0] = hp / max_hp if max_hp > 0.0 else 0.0
	obs[1] = max_hp * 0.015625
	obs[2] = regen * 0.0333333
	obs[3] = armor * 0.05
	obs[4] = px / arena_w
	obs[5] = py / arena_h
	obs[6] = iframe
	obs[7] = float(phase)
	obs[8] = materials * 0.01
	obs[9] = level * 0.05
	obs[10] = xp / (xp_need if xp_need > 0.0 else 1.0)

	# --- shop slots -------------------------------------------------------
	var shop_indices := [INACTIVE_SHOP_SLOT, INACTIVE_SHOP_SLOT, INACTIVE_SHOP_SLOT, INACTIVE_SHOP_SLOT]
	var shop_prices := [-1.0, -1.0, -1.0, -1.0]
	var live_offers: Array = []
	var shop_container = null
	if phase == 1:
		shop_container = live_shop_container(scene)
		live_offers = _live_shop_offers(shop_container)
		for i in range(min(4, live_offers.size())):
			if live_offers[i] != null:
				var offer_data = live_offers[i].item_data
				shop_prices[i] = float(live_offers[i].value)
				if offer_data is ItemData:
					var index := item_index_by_id(str(offer_data.my_id))
					if index >= 0:
						shop_indices[i] = index
					else:
						_unmapped("shop[%d]: %s is not in BT_ITEMS" % [i, str(offer_data.my_id)])
				elif offer_data is WeaponData:
					# A weapon offer is not in BT_ITEMS; the core's item block emits
					# shop[i]=0 (the documented empty encoding) and the typed offer
					# block [127..138] carries the real weapon.  Not a divergence.
					pass
				else:
					_unmapped("shop[%d]: offer data is not ItemData/WeaponData (%s)"
						% [i, str(offer_data) if offer_data != null else "<null>"])
	var b := 11
	for i in range(4):
		var slot := shop_slot_features(shop_indices[i], materials, shop_prices[i])
		for value in slot:
			obs[b] = value
			b += 1

	# --- level-up slots ---------------------------------------------------
	var offer_indices := [INACTIVE_OFFER_SLOT, INACTIVE_OFFER_SLOT, INACTIVE_OFFER_SLOT, INACTIVE_OFFER_SLOT]
	var live_offer_slots := []
	# v5 presence flag per slot: 1.0 when the game shows a live offer at that
	# index (the sim's lvl_offers[i] != 0), 0.0 otherwise.  Emitted at
	# obs[199..202] below, mirroring bt_core_observe's bt_lvl_offer_present.
	var level_up_presence := [0.0, 0.0, 0.0, 0.0]
	var level_up_v7 := [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0]
	var crate_offer_open := false
	if phase == 2:
		# A held item box hides the four choice nodes but does not clear their
		# queued upgrade_data.  The core emits BOTH: the four queued level-up
		# offers from lvl_offers[] (brotato_core.h bt_core_observe, written
		# regardless of crate_kind) and the box itself (crate.offer_kind and the
		# take/recycle action mask).  So while a box is open the hidden nodes' own
		# data is the offer set to encode, not an unmapped slot; the value/tier
		# validation in upgrade_offer_features still has to accept it.
		crate_offer_open = _crate_offer_open(scene)
		live_offer_slots = _live_level_up_offers(scene)
		if live_offer_slots.size() != 4:
			_missing("level-up UI exposes %d choice nodes, the core always has 4 offers"
				% live_offer_slots.size())
	for i in range(4):
		var slot := []
		if phase == 2 and i < live_offer_slots.size():
			var live_offer = live_offer_slots[i]
			if live_offer["visible"] or (crate_offer_open and live_offer["data"] != null):
				slot = upgrade_offer_features(live_offer["data"], i)
				level_up_presence[i] = 1.0
				if not slot.empty():
					var v7_pair := _upgrade_offer_v7_pair(live_offer["data"])
					level_up_v7[2 * i] = float(v7_pair[0])
					level_up_v7[2 * i + 1] = float(v7_pair[1])
			else:
				# Hidden node with no retained data: the game showed fewer than four
				# offers (or the box flow).  The core's empty-slot encoding is the
				# documented value for such a slot, so this never makes a row
				# incomplete - only a live resource that fails to map does.
				_note("level_up[%d]: no live offer; empty-slot encoding" % i)
		if slot.empty():
			slot = upgrade_slot_features(offer_indices[i])
		for value in slot:
			obs[b] = value
			b += 1

	# --- enemies (both regular enemies AND bosses/elites on EntitySpawner!) ---
	var enemy_spawner = scene.get_node_or_null("EntitySpawner") if scene != null else null
	var enemies := _observation_enemies(scene, enemy_spawner)
	var enemy_res := enemy_features_with_ext(enemies, px, py)
	var enemy_features: Array = enemy_res["base"]
	var enemy_ext_v7: Array = enemy_res["ext"]
	var enemy_kinds_v7: Array = enemy_res["kinds"]
	var enemy_v8: Array = enemy_res["v8"]
	for value in enemy_features:
		obs[b] = value
		b += 1
	var used_slots := int(enemy_res["used"])
	# Absent enemy slots are the core's zeros, written explicitly (never left as
	# whatever the buffer held).
	for _pad in range((SLOTS - used_slots) * 5):
		obs[b] = 0.0
		b += 1

	# --- wave -------------------------------------------------------------
	var wave := _numeric(RunData.current_wave, 0.0, "wave")
	var time_left := 0.0
	var wave_duration := 0.0
	if wave_timer != null and is_instance_valid(wave_timer):
		time_left = _numeric(wave_timer.time_left, 0.0, "wave time_left")
		wave_duration = _numeric(wave_timer.wait_time, 0.0, "wave duration")
	obs[b] = wave / float(waves)
	b += 1
	obs[b] = (time_left / wave_duration) if wave_duration > 0.0 else 0.0
	b += 1
	obs[b] = float(min(enemies.size(), max_enemies)) * (1.0 / ENEMY_COUNT_DENOMINATOR)
	b += 1

	# --- enemy projectiles ------------------------------------------------
	var projectiles: Array = []
	var container := _container(scene, "EnemyProjectiles")
	if container != null:
		for child in container.get_children():
			if child is Projectile and is_instance_valid(child):
				projectiles.push_back(child)
	var proj_res := projectile_features_with_vel(projectiles, px, py)
	var projectile_features: Array = proj_res["base"]
	var proj_vel_v7: Array = proj_res["vel"]
	for value in projectile_features:
		obs[b] = value
		b += 1

	# --- consumables ------------------------------------------------------
	var consumables: Array = []
	var consumable_container := _container(scene, "Consumables")
	if consumable_container != null:
		for child in consumable_container.get_children():
			if child is Consumable and is_instance_valid(child):
				consumables.push_back(child)
	var cons_res := consumable_features_with_ext(consumables, px, py)
	var consumable_features: Array = cons_res["base"]
	var cons_ext_v7: Array = cons_res["ext"]
	for value in consumable_features:
		obs[b] = value
		b += 1

	# --- owned weapons [79..126] ------------------------------------------
	var weapon_block_result := weapon_block(player, phase)
	for value in weapon_block_result["values"]:
		obs[b] = value
		b += 1

	# --- typed shop offers [127..138] -------------------------------------
	var typed_offers_res := offer_block_with_hi(phase, live_offers)
	for value in typed_offers_res["values"]:
		obs[b] = value
		b += 1

	# --- profile [139..140] -----------------------------------------------
	var profile := profile_block()
	for value in profile:
		obs[b] = value
		b += 1

	# --- actionable shop state [141..160] ---------------------------------
	var shop_action := shop_action_block(phase, live_offers, shop_container, scene)
	for value in shop_action:
		obs[b] = value
		b += 1

	# --- Demon / endless block [161..202] ---------------------------------
	obs[b] = _numeric(Utils.get_stat(Keys.stat_harvesting_hash, 0), 0.0, "harvesting") * 0.01
	b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_luck_hash, 0), 0.0, "luck") * 0.01
	b += 1
	var endless := _numeric(RunData.get_endless_factor(), 0.0, "endless factor")
	if endless < 0.0:
		endless = 0.0
	obs[b] = endless / (1.0 + endless)
	b += 1
	obs[b] = float(RunData.current_wave) / 50.0
	b += 1
	# --- shop-owned state [165..173] --------------------------------------
	# Lock flags are durable RunData state (run_data.gd:456-468), emitted in
	# every phase like the core's shop_locked[]; an offer is locked when its
	# own ItemParentData is the array element the lock action stored.
	# RunData stores each lock as a [item_data, wave_value] PAIR
	# (run_data.gd:461-463 lock_player_shop_item push_back([item_data, wave_value])),
	# so the locked entry is entry[0], and the game's own visual-lock match is by
	# my_id (base_shop.gd:277-289), which is what makes a lock survive a reroll
	# that re-instantiates the offer.  Matching the raw item_data alone (as this
	# did) can never hit and reported every slot unlocked.
	# A slot with a LIVE offer is locked when that offer's item is one of the
	# durable lock entries (matched by my_id, base_shop.gd:277-289).  A slot with
	# NO live offer keeps the durable entry's own flag instead of falling to
	# unlocked: the lock list survives the shop scene (run_data.gd:456-468 state,
	# cleared only on the NEXT shop entry at base_shop.gd:110-120), and the
	# records occupy the leading slots in push_back order -- base_shop.gd:360-380
	# fill_shop_items starts from `player_locked_items.duplicate()` and appends the
	# rolled offers after them, which is exactly the core's shop_locked[] rank
	# order.  Without this the GO frame (the wave already advanced, the shop scene
	# gone, the wave-7 shop's lock still in RunData) reported every slot unlocked
	# while the core's durable shop_locked[] read 1: v5_demon_s3 row 1854.
	# NOTE: captures recorded before this fix carry the old 0 there, so a
	# recapture is required to confirm the transition-row lock flag.
	var locked_items: Array = RunData.get_player_locked_shop_items(0)
	var n_locked_durable := 0
	for entry in locked_items:
		if typeof(entry) == TYPE_ARRAY and entry.size() >= 1 and entry[0] != null:
			n_locked_durable += 1
	for li in range(SHOP_OFFERS):
		var locked := 0.0
		if li < live_offers.size() and live_offers[li] != null:
			var locked_data = live_offers[li].item_data
			if locked_data != null:
				for entry in locked_items:
					if typeof(entry) != TYPE_ARRAY or entry.size() < 1 or entry[0] == null:
						continue
					if entry[0] == locked_data or str(entry[0].my_id) == str(locked_data.my_id):
						locked = 1.0
						break
		elif li < n_locked_durable:
			locked = 1.0
		obs[b] = locked
		b += 1
	var crate := _live_crate_offer(scene)
	obs[b] = crate["kind"]
	b += 1
	obs[b] = crate["id"]
	b += 1
	obs[b] = crate["cursed"]
	b += 1
	obs[b] = crate["ready"]
	b += 1
	obs[b] = crate["reroll_price"]
	b += 1
	for i in range(n_items):
		var owned = RunData.get_nb_item(item_id_hashes[i], 0)
		if owned > 0:
			obs[b] = float(owned) / float(owned + 4)
		b += 1

	var ban_budget := 0.0
	if RunData.is_ban_mode_active and RunData.is_ban_active_in_current_run() and RunData.players_data.size() > 0:
		var remaining_ban_token = RunData.players_data[0].remaining_ban_token
		ban_budget = _numeric(remaining_ban_token, 0.0, "remaining ban token") / float(RunData.BAN_MAX_TOKEN)
	obs[b] = ban_budget
	b += 1
	for i in range(OBS_TARGET_LEVEL_UP):
		obs[b] = level_up_presence[i]
		b += 1
	for hv in weapon_block_result["id_hi"]:
		obs[b] = hv
		b += 1
	for hv in typed_offers_res["id_hi"]:
		obs[b] = hv
		b += 1
	obs[b] = crate["id_hi"]
	b += 1

	var steal_remaining := 0
	var steal_delay := false
	var steal_elite_eff := 0.0
	if phase == 1 and shop_container != null and is_instance_valid(shop_container):
		steal_remaining = int(shop_container.get("item_steals"))
		if typeof(shop_container.get("_is_delay_active")) == TYPE_BOOL:
			steal_delay = bool(shop_container.get("_is_delay_active"))
		steal_elite_eff = _numeric(RunData.get_player_effect(Keys.item_steals_spawns_random_elite_hash, 0), 0.0, "item_steals_spawns_random_elite")
	obs[b] = float(steal_remaining) if (phase == 1 and steal_remaining > 0) else 0.0
	b += 1
	for si in range(SHOP_OFFERS):
		var steal_chance := 0.0
		if phase == 1 and steal_remaining > 0 and not steal_delay and si < live_offers.size() and live_offers[si] != null:
			var sitem = live_offers[si]
			var sdata = sitem.item_data
			var can_steal := false
			if sdata is ItemData:
				can_steal = true
			elif sdata is WeaponData and shop_container.has_method("_can_weapon_be_bought"):
				can_steal = bool(shop_container.call("_can_weapon_be_bought", sitem))
			if can_steal:
				steal_chance = _numeric(ItemService.get_chance_getting_caught(sitem, RunData.current_wave, steal_elite_eff), 0.0, "steal caught chance")
		obs[b] = steal_chance
		b += 1

	# --- v7 completeness block [489..586] (H1..H10, +98 floats) -----------
	# H1: 13 missing primary stats
	obs[b] = _numeric(Utils.get_stat(Keys.stat_speed_hash, 0), 0.0, "speed") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_dodge_hash, 0), 0.0, "dodge") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_percent_damage_hash, 0), 0.0, "percent_damage") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_melee_damage_hash, 0), 0.0, "melee_damage") / 20.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_ranged_damage_hash, 0), 0.0, "ranged_damage") / 20.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_elemental_damage_hash, 0), 0.0, "elemental_damage") / 20.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_crit_chance_hash, 0), 0.0, "crit_chance") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_curse_hash, 0), 0.0, "curse") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_attack_speed_hash, 0), 0.0, "attack_speed") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_engineering_hash, 0), 0.0, "engineering") / 20.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_lifesteal_hash, 0), 0.0, "lifesteal") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_range_hash, 0), 0.0, "range") / 200.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.stat_evolution_hash, 0), 0.0, "evolution") / 100.0; b += 1
	# H2: 4 core stat caps (dodge_cap, hp_cap, speed_cap_active, speed_cap)
	var dodge_cap := _numeric(RunData.get_player_effect(Keys.dodge_cap_hash, 0), 60.0, "dodge_cap")
	var hp_cap := _numeric(RunData.get_player_effect(Keys.hp_cap_hash, 0), 1e9, "hp_cap")
	var speed_cap := _numeric(RunData.get_player_effect(Keys.speed_cap_hash, 0), 1e9, "speed_cap")
	obs[b] = dodge_cap / 100.0; b += 1
	# player_run_data.gd:475-476 的无上限值 99999999 在仿真 float32 中会舍入到 1e8。
	obs[b] = (hp_cap / 64.0) if hp_cap < Utils.LARGE_NUMBER else 0.0; b += 1
	obs[b] = 1.0 if speed_cap < Utils.LARGE_NUMBER else 0.0; b += 1
	obs[b] = (speed_cap / 100.0) if speed_cap < Utils.LARGE_NUMBER else 0.0; b += 1
	# H3: hit protection charges / 10
	var hit_prot := 0
	if phase == 1:
		hit_prot = int(_numeric(RunData.get_player_effect(Keys.hit_protection_hash, 0), 0.0, "hit_protection"))
	elif player != null and is_instance_valid(player):
		hit_prot = int(_numeric(player.get("_hit_protection"), 0.0, "player._hit_protection"))
	obs[b] = float(max(0, hit_prot)) / 10.0; b += 1
	# H4: level-up tier/4 and unclamped value/60 (4 x 2)
	for v in level_up_v7:
		obs[b] = float(v); b += 1
	# H5: nearest 6 enemies extended state (6 x 7)
	for v in enemy_ext_v7:
		obs[b] = float(v); b += 1
	# H6: global top-2 live boss/elite targets (2 x 5)
	for v in boss_features_v7(enemies, px, py):
		obs[b] = float(v); b += 1
	# H7: nearest 3 enemy projectile velocities (3 x 2)
	for v in proj_vel_v7:
		obs[b] = float(v); b += 1
	# H8: floor materials (4)
	for v in material_features_v7(scene, px, py):
		obs[b] = float(v); b += 1
	# H9: consumable kind + nearest crate (5)
	for v in cons_ext_v7:
		obs[b] = float(v); b += 1
	# H10: current wave flags + next-wave forecast (5)
	for v in wave_forecast_v7(phase, scene):
		obs[b] = float(v); b += 1
	# H11: nearest 4 enemy birth red-cross warnings (4 x 4)
	for v in birth_features_v7(phase, scene, px, py):
		obs[b] = float(v); b += 1
	# H12: nearest 6 enemy kind IDs + 1 (6)
	for v in enemy_kinds_v7:
		obs[b] = float(v); b += 1
	# H13: nearest 4 terrain hazards: holes / acid / petrol puddles (4 x 4)
	for v in hazard_features_v7(phase, scene, px, py):
		obs[b] = float(v); b += 1
	# P1 W12: per-slot weapon combine legality (6)
	for v in weapon_can_combine_v7():
		obs[b] = float(v); b += 1
	# P1 E10: 8-sector live enemy threat density (8)
	for v in enemy_sector_density_v7(enemies, px, py):
		obs[b] = float(v); b += 1
	# P1 T01: nearest tree position & count (3)
	for v in tree_features_v7(phase, scene, px, py):
		obs[b] = float(v); b += 1
	# P1 U05: pending level-ups & pending crates (2)
	for v in pending_counts_v7(phase, scene, crate_offer_open):
		obs[b] = float(v); b += 1
	# P1 U06: open crate recycling value / 100 (1)
	obs[b] = float(crate["recycling_value"]); b += 1
	# P1 S10: 9 combat core secondary stats (9)
	obs[b] = _numeric(Utils.get_stat(Keys.pickup_range_hash, 0), 0.0, "pickup_range") / 200.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.explosion_damage_hash, 0), 0.0, "explosion_damage") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.explosion_size_hash, 0), 0.0, "explosion_size") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.bounce_hash, 0), 0.0, "bounce") / 5.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.piercing_hash, 0), 0.0, "piercing") / 5.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.piercing_damage_hash, 0), 0.0, "piercing_damage") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.damage_against_bosses_hash, 0), 0.0, "damage_against_bosses") / 100.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.consumable_heal_hash, 0), 0.0, "consumable_heal") / 20.0; b += 1
	obs[b] = _numeric(Utils.get_stat(Keys.knockback_hash, 0), 0.0, "knockback") / 20.0; b += 1
	# DLC2 Meca block: P12 (2), SH11 (4x7), W13 (6x8), U07 (5)
	var meca_parts_val := _numeric(RunData.get_player_meca_parts(0), 0.0, "meca_parts")
	var pend_mut_val := 0.0
	if RunData.players_data.size() > 0 and RunData.players_data[0] != null:
		pend_mut_val = _numeric(RunData.players_data[0].get("pending_mutations"), 0.0, "pending_mutations")
	obs[b] = meca_parts_val / 10.0; b += 1
	obs[b] = pend_mut_val / 5.0; b += 1
	for v in shop_meca_features_v7(phase, live_offers, shop_container):
		obs[b] = float(v); b += 1
	for v in weapon_meca_features_v7(phase, scene):
		obs[b] = float(v); b += 1
	obs[b] = float(crate["can_take_opt1"]); b += 1
	for v in crate["meca_opts"]:
		obs[b] = float(v); b += 1
	for v in v8_features(phase, scene, player, px, py, time_left, wave_duration, enemies, enemy_v8, proj_res):
		obs[b] = float(v); b += 1

	if fast_ext:
		var fast_res: Dictionary = _append_fast_ext(obs, b, scene, player, phase, px, py, max_hp, materials,
			enemies, projectiles, consumables, live_offers)
		obs = fast_res["obs"]
		b = int(fast_res["b"])
		for ci in range(b):
			var cv: float = obs[ci]
			if cv > 16.0:
				obs[ci] = 16.0
			elif cv < -16.0:
				obs[ci] = -16.0

	return {
		"obs": obs,
		"written": b,
		"phase": phase,
		"errors": sample_errors.duplicate(),
		"counts": {
			"enemies_nodes": enemies.size(),
			"enemies_slots": used_slots,
			"projectiles": projectiles.size(),
			"consumables": consumables.size(),
			"shop_active": 1 if phase == 1 else 0,
			"offers_active": 1 if phase == 2 else 0,
			"weapon_live": 1 if weapon_block_result["live"] else 0,
			"weapon_source": str(weapon_block_result["source"]),
			"weapon_ok": 1 if weapon_block_result["ok"] else 0
		},
		"notes": notes.duplicate(),
		"unmapped": unmapped.duplicate(),
		"unmapped_live": unmapped_live.duplicate()
	}


func _v8_eff(key_name: String) -> float:
	var kh = Keys.get(key_name)
	if kh == null:
		return 0.0
	return _numeric(RunData.get_player_effect(kh, 0), 0.0, key_name)


func _bullet_hell_state(scene: Node, elapsed: float) -> Array:
	# main.gd:310-312 把弹幕场景挂在 EnemyProjectiles 下。
	var container := _container(scene, "EnemyProjectiles")
	if container == null:
		return [0.0, 0.0]
	for child in container.get_children():
		if not child is BulletHell:
			continue
		# bullets_generator.gd:42 和 bt_bullet_hell_step 在首个决策后才计入发射器。
		if elapsed <= 1.0 / 60.0 + 0.00001 or child.spawn_rate <= 0.0:
			return [1.0, 0.0]
		var emitters := 0
		for generator in child.get_children():
			if generator is BulletsGenerator:
				emitters += generator.get_child_count()
		return [1.0, float(emitters) / (child.spawn_rate * 20.0)]
	return [0.0, 0.0]


func v8_features(phase: int, scene: Node, player: Node, px: float, py: float,
		time_left: float, wave_duration: float, enemies: Array, enemy_v8: Array, proj_res: Dictionary) -> Array:
	var out: Array = []
	# M1 structures (22) + M6 pets (4)
	var st_total := 0
	var st_turrets := 0
	var st_gardens := 0
	var st_traps := 0
	var st_cands: Array = []
	var pet_cnt := 0
	var pet_best_d := 1e18
	var pet_best = null
	if phase != 1 and scene != null and is_instance_valid(scene):
		var sp = scene.get_node_or_null("EntitySpawner")
		var structs = sp.get("structures") if sp != null and is_instance_valid(sp) else null
		if typeof(structs) == TYPE_ARRAY:
			for st in structs:
				if st == null or not is_instance_valid(st) or _bool_field(st, "_pending_die") or _bool_field(st, "dead"):
					continue
				st_total += 1
				var fn := str(st.filename)
				var ty := 4
				if fn.find("garden") >= 0:
					ty = 3
					st_gardens += 1
				elif fn.find("healing") >= 0:
					ty = 2
					st_turrets += 1
				elif fn.find("turret") >= 0:
					ty = 1
					st_turrets += 1
				else:
					st_traps += 1
				var pos: Vector2 = st.global_position
				var dx := pos.x - px
				var dy := pos.y - py
				var cd_frac := 0.0
				var rem_cd = st.get("_cooldown")
				var wstats = st.get("_current_weapon_stats")
				if rem_cd != null and wstats != null:
					var max_cd := _numeric(wstats.get("cooldown"), 0.0, "struct.cd") / 60.0
					if max_cd > 0.0:
						cd_frac = clamp(float(rem_cd) / max_cd, 0.0, 1.0)
				st_cands.push_back([dx * dx + dy * dy, float(ty), dx / arena_w, dy / arena_h, cd_frac])
		var pets = sp.get("pets") if sp != null and is_instance_valid(sp) else null
		if typeof(pets) == TYPE_ARRAY:
			for pt in pets:
				if pt == null or not is_instance_valid(pt):
					continue
				pet_cnt += 1
				var pos: Vector2 = pt.global_position
				var dx := pos.x - px
				var dy := pos.y - py
				var d := dx * dx + dy * dy
				if d < pet_best_d:
					pet_best_d = d
					pet_best = pt
	out.push_back(float(st_total) / 20.0)
	out.push_back(float(st_turrets) / 12.0)
	out.push_back(float(st_gardens) / 8.0)
	out.push_back(float(st_traps) / 12.0)
	var st_used := []
	for _s in range(4):
		var best := -1
		var best_d := 1e18
		for j in range(st_cands.size()):
			if st_used.has(j):
				continue
			var d: float = float(st_cands[j][0])
			if best < 0 or d < best_d:
				best_d = d
				best = j
		if best >= 0:
			st_used.push_back(best)
			out.push_back(float(st_cands[best][1]))
			out.push_back(float(st_cands[best][2]))
			out.push_back(float(st_cands[best][3]))
			out.push_back(float(st_cands[best][4]))
		else:
			out.push_back(0.0); out.push_back(0.0); out.push_back(0.0); out.push_back(0.0)
	out.push_back(_v8_eff("structure_attack_speed_hash") / 100.0)
	out.push_back(_v8_eff("structure_range_hash") / 200.0)

	# M2 economy & difficulty (12)
	out.push_back(float(RunData.bonus_gold) / 100.0)
	out.push_back(max(0.0, time_left) / 60.0)
	out.push_back(_v8_eff("xp_gain_hash") / 100.0)
	out.push_back(_v8_eff("gain_pct_gold_start_wave_hash") / 100.0)
	out.push_back(_v8_eff("gold_drops_hash") / 100.0)
	out.push_back(_v8_eff("recycling_gains_hash") / 100.0)
	out.push_back(_v8_eff("items_price_hash") / 100.0)
	out.push_back(_v8_eff("weapons_price_hash") / 100.0)
	out.push_back(_v8_eff("enemy_health_hash") / 100.0)
	out.push_back(_v8_eff("enemy_damage_hash") / 100.0)
	out.push_back(_v8_eff("enemy_speed_hash") / 100.0)
	out.push_back(_v8_eff("number_of_enemies_hash") / 100.0)

	# M3 enemy ext (12) + charmed summary (4) + time shift (2)
	for v in enemy_v8:
		out.push_back(float(v))
	var ccnt := 0
	var cbest_d := 1e18
	var cbest_dx := 0.0
	var cbest_dy := 0.0
	for enemy in enemies:
		if enemy == null or not is_instance_valid(enemy) or _bool_field(enemy, "dead"):
			continue
		if _bool_field(enemy, "charmed"):
			ccnt += 1
			var pos: Vector2 = enemy.global_position
			var dx := pos.x - px
			var dy := pos.y - py
			var d := dx * dx + dy * dy
			if d < cbest_d:
				cbest_d = d
				cbest_dx = dx / arena_w
				cbest_dy = dy / arena_h
	out.push_back(1.0 if ccnt > 0 else 0.0)
	out.push_back(float(ccnt) / 10.0)
	out.push_back(cbest_dx)
	out.push_back(cbest_dy)
	out.push_back(1.0)
	out.push_back(0.0)

	# M4 stance & real survival (6)
	# player.gd:243,272 仅在角色有对应临时属性时才应用移动或静止加成。
	out.push_back(float(_bool_field(player, "moving_bonuses_applied")))
	out.push_back(float(_bool_field(player, "not_moving_bonuses_applied")))
	var mah_flag := 0.0
	if _v8_eff("materials_as_health_hash") > 0.0:
		mah_flag = 1.0
	elif _v8_eff("damage_taken_on_materials_hash") > 0.0:
		mah_flag = 0.5
	out.push_back(mah_flag)
	var real_hp := _numeric(RunData.get_player_current_health(0), 0.0, "real_hp")
	var real_max := _numeric(RunData.get_player_max_health(0), 1.0, "real_max_hp")
	out.push_back(real_hp / real_max if real_max > 0.0 else 0.0)
	# WaveTimer 在首个战斗观测前已计时一帧，按物理帧取整避免浮点误差提前触发半波转换。
	var wave_ticks := round((wave_duration - time_left) * 60.0) - 1.0
	out.push_back(float(phase == 1 or wave_ticks >= wave_duration * 30.0))
	var gold_steps := 0.0
	for effect in RunData.get_player_effect(Keys.gain_stat_for_every_step_after_equip_hash, 0):
		if effect[0] == Keys.gold_hash and effect[2] > 0:
			gold_steps = float(RunData.steps_taken_this_wave[0] % int(effect[2])) / effect[2]
			break
	out.push_back(gold_steps)

	# M5 weapon summary + extra slots 7..24 (11)
	var pweapons: Array = RunData.get_player_weapons(0)
	var uniq := {}
	var t1 := 0
	var t4 := 0
	var ex_cnt := 0
	var ex_tier := 0
	var ex_melee := 0
	var ex_ranged := 0
	var ex_cursed := 0
	var ex_dps := 0.0
	var valid_wpns := 0
	for wi in range(pweapons.size()):
		if pweapons[wi] != null:
			valid_wpns += 1
	var set_counts := {}
	var set_nb_tiers := {}
	var all_for_sets := bool(RunData.get_player_effect_bool(Keys.all_weapons_count_for_sets_hash, 0))
	var set_bonus := int(_numeric(RunData.get_player_effect(Keys.weapon_set_bonus_hash, 0), 0.0, "weapon_set_bonus"))
	for wi in range(pweapons.size()):
		var wd = pweapons[wi]
		if wd == null:
			continue
		var wid := str(wd.get("weapon_id"))
		uniq[wid] = true
		var wt := int(_numeric(wd.get("tier"), 0.0, "wpn.tier"))
		if wt == 0:
			t1 += 1
		if wt >= 3:
			t4 += 1
		var wsets = wd.get("sets")
		if wsets is Array:
			for wset in wsets:
				if wset == null:
					continue
				var sid = wset.get("my_id_hash")
				if sid == null:
					sid = str(wset.get("my_id"))
				if all_for_sets:
					set_counts[sid] = valid_wpns
				elif set_counts.has(sid):
					set_counts[sid] = int(set_counts[sid]) + 1
				else:
					set_counts[sid] = 1
				if not set_nb_tiers.has(sid):
					var bonuses = wset.get("set_bonuses")
					set_nb_tiers[sid] = bonuses.size() if (bonuses is Array) else 0
		if wi >= SLOTS:
			ex_cnt += 1
			ex_tier += wt
			var wtype := int(_numeric(wd.get("type"), 0.0, "wpn.type"))
			if wtype == 0:
				ex_melee += 1
			else:
				ex_ranged += 1
			if _bool_field(wd, "is_cursed"):
				ex_cursed += 1
			var widx := weapon_index_by_my_id(str(wd.get("my_id")))
			if widx >= 0 and widx < weapons.size():
				var wrow: Dictionary = weapons[widx]
				var wcd := float(wrow.get("cooldown", 0))
				if wcd > 0.0:
					ex_dps += (float(wrow.get("damage", 0)) * 60.0) / wcd
	# run_data.gd:1748-1767 / brotato_weapon_set_runtime.h:69-111 / brotato_weapon_observe.h:283-292
	var set_sum := 0
	for sid in set_counts.keys():
		var c := int(set_counts[sid]) + set_bonus
		if c < 2:
			continue
		var nb := int(set_nb_tiers.get(sid, 0))
		if nb <= 0:
			continue
		var tier := int(min(c - 2, nb - 1))
		set_sum += tier + 1
	var slot_cap := int(_numeric(RunData.get_player_effect(Keys.weapon_slot_hash, 0), 6.0, "weapon_slot"))
	var free_slots := int(max(0, slot_cap - pweapons.size()))
	out.push_back(float(uniq.size()) / 6.0)
	out.push_back(float(t1) / 6.0)
	out.push_back(float(t4) / 6.0)
	out.push_back(float(free_slots) / 6.0)
	out.push_back(float(set_sum) / 12.0)
	out.push_back(float(ex_cnt) / 18.0)
	out.push_back((float(ex_tier) / (4.0 * float(ex_cnt))) if ex_cnt > 0 else 0.0)
	out.push_back(float(ex_melee) / 18.0)
	out.push_back(float(ex_ranged) / 18.0)
	out.push_back(float(ex_cursed) / 18.0)
	out.push_back(ex_dps / 100.0)

	# P8 extended projectiles (45) + bullet hell (4)
	var v8_proj: Array = proj_res.get("v8_extra", [])
	for v in v8_proj:
		out.push_back(float(v))
	var bh := _bullet_hell_state(scene, wave_duration - time_left) if phase != 1 else [0.0, 0.0]
	out.push_back(bh[0])
	out.push_back(float(int(proj_res.get("enemy_proj_cnt", 0))) / 50.0)
	out.push_back(float(int(proj_res.get("bh_proj_cnt", 0))) / 50.0)
	out.push_back(bh[1])

	# M6 compact pets (4)
	if pet_cnt > 0 and pet_best != null:
		var ppos: Vector2 = pet_best.global_position
		out.push_back(float(pet_cnt) / 10.0)
		out.push_back((ppos.x - px) / arena_w)
		out.push_back((ppos.y - py) / arena_h)
		out.push_back(0.0)
	else:
		out.push_back(0.0); out.push_back(0.0); out.push_back(0.0); out.push_back(0.0)

	# M7a dig sites (4) + M7b poacher zones (4)
	for _z in range(8):
		out.push_back(0.0)

	# M8 DLC2 mutation summary (4)
	var camp_lock := 0.0
	if _v8_eff("meca_only_hash") > 0.0:
		camp_lock = 1.0
	elif _v8_eff("mutant_only_hash") > 0.0:
		camp_lock = -1.0
	elif _v8_eff("dual_evolution_hash") > 0.0:
		camp_lock = 0.5
	out.push_back(0.0)
	out.push_back(0.0)
	out.push_back(0.0)
	out.push_back(camp_lock)

	# M9 special counters (4)
	out.push_back(0.0)
	out.push_back(float(RunData.current_wave) / float(waves))
	out.push_back(1.0 + _v8_eff("map_size_hash") / 100.0)
	out.push_back(0.0)
	return out


func live_shop_container(scene: Node) -> Node:
	if scene != null and scene.has_method("_get_shop_items_container"):
		return scene.call("_get_shop_items_container", 0)
	return null


func _live_shop_offers(container) -> Array:
	var offers := []
	# Read visible ShopItem controls, not the compacted backing resource list:
	# their indices are the action slots and value is the actual purchase price.
	if container != null and is_instance_valid(container):
		var entries = container.get("_shop_items")
		if typeof(entries) == TYPE_ARRAY:
			for entry in entries:
				offers.push_back(entry if entry != null and entry.active else null)
			return offers
	_missing("shop controls unreadable from the live shop scene")
	return offers


# Reads the four live level-up choice nodes.  The accessor chain is the game's
# own: Main._upgrades_ui (main.gd:80) -> UpgradesUI._get_player_container(0)
# (upgrades_ui.gd:239) -> UpgradesUIPlayerContainer._get_upgrade_uis()
# (upgrades_ui_player_container.gd:171), whose nodes carry the public
# `upgrade_data` set by UpgradeUI.set_upgrade (upgrade_ui.gd:12).  Every slot
# reports why it is unusable; nothing is silently replaced by the empty-slot
# encoding.
func _live_level_up_offers(scene: Node) -> Array:
	var slots := []
	if scene == null:
		_missing("scene missing while reading level-up offers")
		return slots
	var ui = scene.get("_upgrades_ui")
	if ui == null or not is_instance_valid(ui) or not ui.has_method("_get_player_container"):
		_missing("Main._upgrades_ui inaccessible; level-up offers cannot be read")
		return slots
	var container = ui._get_player_container(0)
	if container == null or not is_instance_valid(container) or not container.has_method("_get_upgrade_uis"):
		_missing("level-up player container has no _get_upgrade_uis()")
		return slots
	var nodes: Array = container._get_upgrade_uis()
	for i in range(nodes.size()):
		var node = nodes[i]
		if node == null or not is_instance_valid(node):
			slots.push_back({"visible": false, "data": null, "node": null})
			continue
		if not node.visible:
			# The data is kept even when the node is hidden: when an item box is
			# open the four nodes are hidden but their queued upgrade_data is
			# still the offer set the core reports (see the level-up slot block
			# in observe()).
			slots.push_back({"visible": false, "data": node.get("upgrade_data"), "node": node})
			continue
		slots.push_back({"visible": true, "data": node.get("upgrade_data"), "node": node})
	return slots


# Reads the held crate (item box) offer and the level-up reroll price from the
# same upgrades-UI container the level-up slots come from
# (upgrades_ui_player_container.gd:33-41: _item_data / _consumable_data /
# _reroll_price / _reroll_button).  A crate item is always an ITEM offer
# (process_item_box draws from TierData.ITEMS, item_service.gd:207-217), and
# "ready" is simply "the offer exists" - the sim has no separate purchase-delay
# timer for it.  An absent offer is the empty encoding (all zero), which is what
# the core emits from crate_kind == BT_SHOP_NONE.
#
# "The offer exists" is NOT "_item_data is non-null": show_item() sets
# _item_data/_consumable_data when the box is shown, but the container KEEPS them
# after the box closes and the four upgrade choices are re-shown over the same,
# now hidden, _items_container.  A stale pair therefore reported a crate offer
# that the action handler refuses, and because the artifact's crate selector
# REPLACES the level-up clause, ids 0..4 went masked while 29/30 could never
# apply - an unmovable loop (observed on seed 2: 26116 ticks, every action
# refused with "crate_offer_not_open").  This predicate is the action handler's
# own ownership test (rl_progress.gd _crate_action, which fails with exactly that
# reason), so the crate clause is selected exactly when the action can be taken,
# and obs 169..172 are non-zero only while the box is really open.
func _crate_container_offers(container) -> bool:
	if container == null or not is_instance_valid(container):
		return false
	var items_container = container.get("_items_container")
	if items_container == null or not is_instance_valid(items_container) or not items_container.visible:
		return false
	return container.get("_item_data") != null and container.get("_consumable_data") != null


# True while the level-up container is showing an item box offer instead of the
# four upgrade choices.
func _crate_offer_open(scene: Node) -> bool:
	if scene == null:
		return false
	var ui = scene.get("_upgrades_ui")
	if ui == null or not is_instance_valid(ui) or not ui.has_method("_get_player_container"):
		return false
	return _crate_container_offers(ui._get_player_container(0))


func _live_crate_offer(scene: Node) -> Dictionary:
	var out := {"kind": 0.0, "id": 0.0, "id_hi": 0.0, "cursed": 0.0, "ready": 0.0, "reroll_price": 0.0, "recycling_value": 0.0, "can_take_opt1": 0.0, "meca_opts": [0.0, 0.0, 0.0, 0.0]}
	if scene == null:
		return out
	var ui = scene.get("_upgrades_ui")
	if ui == null or not is_instance_valid(ui) or not ui.has_method("_get_player_container"):
		return out
	var container = ui._get_player_container(0)
	if container == null or not is_instance_valid(container):
		return out
	if _crate_container_offers(container):
		var item_data = container.get("_item_data")
		if item_data is WeaponData:
			var widx := weapon_index_by_my_id(str(item_data.my_id))
			if widx < 0:
				_unmapped("crate weapon %s is not in BT_WEAPONS" % str(item_data.my_id))
				return out
			out["kind"] = SHOP_OFFER_WEAPON
			out["id"] = float((widx & OBS_ID_LO_MASK) + 1)
			out["id_hi"] = float(widx >> OBS_ID_HI_SHIFT)
			out["cursed"] = 1.0 if _bool_field(item_data, "is_cursed") else 0.0
			out["ready"] = 1.0
			out["recycling_value"] = float(ItemService.get_item_box_recycling_value(RunData.current_wave, int(item_data.value), 0, true)) / 100.0
			out["can_take_opt1"] = 1.0 if (_bool_field(item_data, "is_meca") and bool(RunData.can_take_weapon(item_data, 0))) else 0.0
			out["meca_opts"] = _extract_effect_options_v7(item_data)
			return out
		var index := item_index_by_id(str(item_data.my_id))
		if index < 0:
			_unmapped("crate item %s is not in BT_ITEMS" % str(item_data.my_id))
			return out
		out["kind"] = SHOP_OFFER_ITEM
		out["id"] = float((index & OBS_ID_LO_MASK) + 1)
		out["id_hi"] = float(index >> OBS_ID_HI_SHIFT)
		out["cursed"] = 1.0 if _bool_field(item_data, "is_cursed") else 0.0
		out["ready"] = 1.0
		out["recycling_value"] = float(ItemService.get_item_box_recycling_value(RunData.current_wave, int(item_data.value), 0, false)) / 100.0
		return out
	# No crate: the level-up reroll price.  The button is hidden (and no price is
	# offered) when the game showed a single upgrade
	# (upgrades_ui_player_container.gd:75 `_reroll_button.visible = upgrades.size() > 1`).
	var button = container.get("_reroll_button")
	if button != null and is_instance_valid(button) and button.visible:
		out["reroll_price"] = _numeric(container.get("_reroll_price"), 0.0, "level-up reroll price")
	return out


const DURANDIAN_GUIDE_ITEM_IDS := {
	"item_tardigrade": true, "item_padding": true, "item_spicy_sauce": true,
	"item_garden": true, "item_improved_tools": true, "item_explosive_shells": true,
	"item_plastic_explosive": true, "item_alien_tongue": true, "item_hunting_trophy": true,
	"item_anvil": true, "item_alien_eyes": true, "item_vigilante_ring": true,
	"item_grinds_magical_leaf": true, "item_silver_bullet": true, "item_bag": true,
	"item_recycling_machine": true, "item_coupon": true, "item_dangerous_bunny": true,
	"item_lure": true, "item_bandana": true, "item_sharp_bullet": true,
	"item_ricochet": true, "item_giant_belt": true, "item_retromations_hoodie": true,
	"item_pearl": true, "item_mirror": true, "item_starfish": true,
	"item_black_flag": true, "item_fish_hook": true, "item_baby_with_a_beard": true,
	"item_community_support": true, "item_pumpkin": true, "item_tree": true,
	"item_alien_magic": true
}
const DURANDIAN_TRAP_ITEM_IDS := {
	"item_weird_ghost": true, "item_hourglass": true, "item_broken_hourglass": true,
	"item_bloody_hand": true, "item_blood_donation": true, "item_handcuffs": true,
	"item_shackles": true, "item_alien_baby": true, "item_peacock": true,
	"item_celery_tea": true, "item_knot": true, "item_bait": true
}

func _is_trap_item_gd(my_id_s: String, spicy_cnt: int) -> bool:
	if DURANDIAN_TRAP_ITEM_IDS.has(my_id_s):
		return true
	if my_id_s == "item_sad_tomato":
		return spicy_cnt == 0
	return false

func _is_durandian_guide_gd(my_id_s: String, wave_i: int, spicy_cnt: int, garden_cnt: int) -> bool:
	if DURANDIAN_GUIDE_ITEM_IDS.has(my_id_s):
		return true
	if my_id_s == "item_torture":
		return spicy_cnt > 0 or garden_cnt > 0
	if my_id_s == "item_sad_tomato":
		return spicy_cnt > 0
	if my_id_s == "item_piggy_bank":
		return wave_i <= 20
	if my_id_s == "item_crown":
		return wave_i < 20
	return false

func _item_gp_gd(data, wave_i: int, spicy_cnt: int, garden_cnt: int, def_s: float) -> float:
	if data == null:
		return 0.0
	var my_id_s := str(data.get("my_id"))
	if _is_trap_item_gd(my_id_s, spicy_cnt):
		return -0.50
	if _is_durandian_guide_gd(my_id_s, wave_i, spicy_cnt, garden_cnt):
		return 1.0
	var max_nb_raw = data.get("max_nb")
	if (typeof(max_nb_raw) == TYPE_INT or typeof(max_nb_raw) == TYPE_REAL) and int(max_nb_raw) == 1:
		return 0.65
	return 0.50 if def_s > 0.15 else 0.0

func _encode_shop_state_gd(buyable: bool, is_locked: bool, is_cursed: bool) -> float:
	if is_locked:
		if is_cursed:
			return -1.0
		return 0.75 if buyable else -0.50
	if buyable:
		return 1.25 if is_cursed else 1.0
	return 0.0

func _eval_item_synergy_gd(data, wave_i: int = 1, spicy_cnt: int = 0, garden_cnt: int = 0) -> Dictionary:
	var hp_d := 0.0
	var off := 0.0
	var def := 0.0
	if data != null:
		var effs = data.get("effects")
		if typeof(effs) == TYPE_ARRAY:
			for ef in effs:
				if ef == null:
					continue
				# Match BT_ITEM_EFF_ROWS filter (opcode == BT_ITEMEFF_EFFECT && storage == 0):
				# exclude conditional/proc effects (Riposte +300 Melee, Baby Elephant +25 Luck, Coral +10 Regen)!
				var ef_sc = ef.get_script()
				if ef_sc != null and not str(ef_sc.resource_path).ends_with("/effect.gd"):
					continue
				if int(_numeric(ef.get("storage_method"), 0.0, "ef_sm")) != 0:
					continue
				var k := str(ef.get("key"))
				var v := _numeric(ef.get("value"), 0.0, "fast item effect")
				if k == "stat_max_hp":
					hp_d += v
					def += v * 0.06
				elif k == "stat_hp_regeneration":
					def += v * 0.05
				elif k == "stat_armor":
					def += v * 0.18
				elif k == "stat_speed":
					def += v * 0.07
				elif k == "stat_dodge":
					def += v * 0.05
				elif k == "stat_percent_damage":
					off += v * 0.045
				elif k == "stat_melee_damage":
					off += v * 0.015
				elif k == "stat_ranged_damage":
					off += v * 0.22
				elif k == "stat_elemental_damage":
					off += v * 0.015
				elif k == "stat_crit_chance":
					off += v * 0.04
				elif k == "stat_luck":
					def += v * 0.04
				elif k == "stat_harvesting":
					def += v * 0.045
				elif k == "stat_attack_speed":
					off += v * 0.045
				elif k == "stat_engineering":
					off += v * 0.015
				elif k == "stat_lifesteal":
					def += v * 0.04
				elif k == "stat_range":
					off += v * 0.003
		var my_id_s := str(data.get("my_id"))
		if my_id_s == "item_weird_ghost" or my_id_s == "item_hourglass" or my_id_s == "item_broken_hourglass":
			def -= 0.90
		elif my_id_s == "item_bloody_hand" or my_id_s == "item_blood_donation":
			def -= 0.70
		elif my_id_s == "item_handcuffs":
			def -= 1.20
			hp_d -= 20.0
		elif my_id_s == "item_shackles":
			def -= 0.35
		elif my_id_s == "item_alien_baby" or my_id_s == "item_peacock" or my_id_s == "item_celery_tea":
			def -= 0.45
		elif my_id_s == "item_knot":
			def -= 0.85
		elif my_id_s == "item_bait":
			def -= 0.75
		elif my_id_s == "item_candy_bag":
			def -= 0.25
		elif my_id_s == "item_sad_tomato":
			if spicy_cnt > 0:
				def += 0.60
				off += 0.60
			else:
				def -= 0.85
		elif my_id_s == "item_torture":
			if spicy_cnt > 0 or garden_cnt > 0:
				def += 0.55
			else:
				def -= 0.40
		elif my_id_s == "item_bandana":
			off += 1.35
		elif my_id_s == "item_sharp_bullet":
			off += 1.05
		elif my_id_s == "item_ricochet":
			off += 1.90
		elif my_id_s == "item_baby_with_a_beard":
			off += 0.90
		elif my_id_s == "item_giant_belt":
			off += 1.10
		elif my_id_s == "item_retromations_hoodie":
			off += 1.15
		elif my_id_s == "item_spicy_sauce":
			off += 1.10
		elif my_id_s == "item_explosive_shells":
			off += 0.85
		elif my_id_s == "item_plastic_explosive":
			off += 0.75
		elif my_id_s == "item_dynamite":
			off += 0.35
		elif my_id_s == "item_alien_eyes":
			off += 0.70
		elif my_id_s == "item_pearl":
			off += 0.95
		elif my_id_s == "item_pumpkin":
			off += 0.55
		elif my_id_s == "item_community_support":
			off += 0.75
		elif my_id_s == "item_silver_bullet":
			off += 0.65
		elif my_id_s == "item_vigilante_ring":
			off += 0.80
		elif my_id_s == "item_power_generator":
			off += 0.55
		elif my_id_s == "item_cyberball" or my_id_s == "item_baby_elephant":
			off += 0.35
		elif my_id_s == "item_tardigrade":
			def += 1.50 if wave_i >= 35 else 1.35
		elif my_id_s == "item_padding":
			def += 1.25
		elif my_id_s == "item_mirror":
			def += 1.20
			off += 0.60
		elif my_id_s == "item_hunting_trophy":
			def += 0.95
		elif my_id_s == "item_piggy_bank":
			if wave_i <= 20:
				def += 0.90
		elif my_id_s == "item_crown":
			if wave_i < 20:
				def += 0.85
		elif my_id_s == "item_starfish":
			def += 1.00
		elif my_id_s == "item_black_flag":
			def += 0.80
		elif my_id_s == "item_fish_hook":
			def += 0.90
		elif my_id_s == "item_coupon":
			def += 0.65
		elif my_id_s == "item_dangerous_bunny":
			def += 0.60
		elif my_id_s == "item_garden":
			def += 0.85
			if spicy_cnt > 0:
				off += 0.60
		elif my_id_s == "item_improved_tools":
			def += 0.70
			if garden_cnt > 0 or spicy_cnt > 0:
				off += 0.50
		elif my_id_s == "item_anvil":
			def += 0.90
			off += 0.50
		elif my_id_s == "item_bag":
			def += 0.65
		elif my_id_s == "item_recycling_machine":
			def += 0.65
		elif my_id_s == "item_tree":
			def += 0.50
		elif my_id_s == "item_lure":
			def += 0.60
		elif my_id_s == "item_grinds_magical_leaf":
			def += 0.85
		elif my_id_s == "item_alien_tongue":
			def += 0.55
		elif my_id_s == "item_tractor":
			def += 0.35
		elif my_id_s == "item_stone_skin":
			def += 0.55
		elif my_id_s == "item_adrenaline":
			def += 0.50
		elif my_id_s == "item_tentacle":
			def += 0.45
		elif my_id_s == "item_cute_monkey":
			def += 0.40
		elif my_id_s == "item_metal_detector":
			def += 0.40
		elif my_id_s == "item_axolotl":
			if wave_i >= 20:
				off += 0.40
	return {
		"hp_d": hp_d,
		"off": clamp(off, -1.5, 1.5),
		"def": clamp(def, -1.5, 1.5),
		"def_raw": def,
	}


func _wpn_role_code_gd(stem: String, is_ranged: bool) -> float:
	if stem == "weapon_ghost_scepter":
		return 1.0
	if stem == "weapon_potato_thrower" or stem == "weapon_excalibur":
		return 0.75
	if stem == "weapon_pruner":
		return 0.60
	return 0.35 if is_ranged else 0.25


func _v44_tanh(x: float) -> float:
	if x >= 10.0:
		return 1.0
	if x <= -10.0:
		return -1.0
	var e2: float = exp(2.0 * x)
	return (e2 - 1.0) / (e2 + 1.0)


func _v44_polar_oct(dx: float, dy: float) -> int:
	var ang: float = atan2(dx, -dy)
	return int(floor((ang + 0.39269908) * 1.27323954)) & 7


func _v44_polar_band(d2: float) -> int:
	if d2 < 25600.0:
		return 0
	if d2 < 144400.0:
		return 1
	if d2 < 810000.0:
		return 2
	return -1


func _v44_item_idx(id: String) -> int:
	if id.empty():
		return -1
	if _v44_item_idx_cache.has(id):
		return int(_v44_item_idx_cache[id])
	var idx: int = item_index_by_id(id)
	_v44_item_idx_cache[id] = idx
	return idx


func _v44_wpn_my_idx(my_id: String) -> int:
	if my_id.empty():
		return -1
	if _v44_wpn_my_cache.has(my_id):
		return int(_v44_wpn_my_cache[my_id])
	var idx: int = weapon_index_by_my_id(my_id)
	_v44_wpn_my_cache[my_id] = idx
	return idx


func _v44_wpn_live_idx(stem: String, tier: int) -> int:
	if stem.empty():
		return -1
	var key := "%s@%d" % [stem, tier]
	if _v44_wpn_live_cache.has(key):
		return int(_v44_wpn_live_cache[key])
	var idx: int = weapon_index_by_live(stem, tier)
	_v44_wpn_live_cache[key] = idx
	return idx


func _v44_push_topk(keys: Array, rows: Array, cap: int, key: float, row: Array) -> void:
	var n: int = keys.size()
	if n >= cap and key >= float(keys[cap - 1]):
		return
	var pos: int = n
	if n < cap:
		keys.push_back(key)
		rows.push_back(row)
	else:
		pos = cap - 1
	while pos > 0 and key < float(keys[pos - 1]):
		keys[pos] = keys[pos - 1]
		rows[pos] = rows[pos - 1]
		pos -= 1
	keys[pos] = key
	rows[pos] = row


func observe_v44(tree: SceneTree, player, phase: int, wave_timer, fallback_position := Vector2.ZERO, is_v45 := false) -> Dictionary:
	var obs := PoolRealArray()
	obs.resize(FAST_V44_OBS_SIZE)
	for i in range(FAST_V44_OBS_SIZE):
		obs[i] = 0.0
	var scene = tree.current_scene if tree != null else null
	var position: Vector2 = fallback_position
	if player != null and is_instance_valid(player):
		position = player.global_position
	var px: float = position.x
	var py: float = position.y

	var has_p: bool = RunData.players_data.size() > 0
	var hp: float = _numeric(RunData.get_player_current_health(0), 0.0, "player health") if has_p else 0.0
	var max_hp: float = _numeric(RunData.get_player_max_health(0), 1.0, "player max health") if has_p else 1.0
	var mhp: float = max_hp if max_hp > 1.0 else 1.0
	var materials: float = _numeric(RunData.get_player_gold(0), 0.0, "player materials") if has_p else 0.0
	var hp_shop: bool = has_p and bool(RunData.get_player_effect_bool(Keys.hp_shop_hash, 0))
	var cur_c: float = _numeric(RunData.get_player_currency(0), materials, "player currency") if has_p else materials
	var perm_hp: float = cur_c if hp_shop else max_hp
	var danger_hp: float = hp if phase == 0 else perm_hp
	var level: float = _numeric(RunData.get_player_level(0), 0.0, "player level") if has_p else 0.0
	var xp: float = _numeric(RunData.get_player_xp(0), 0.0, "player xp") if has_p else 0.0
	var xp_need: float = _numeric(RunData.get_next_level_xp_needed(0), 1.0, "player xp_need") if has_p else 1.0
	var wave: float = _numeric(RunData.current_wave, 1.0, "wave")
	var wave_i: int = int(wave)
	var endless: float = _numeric(RunData.get_endless_factor(), 0.0, "endless factor")
	if endless < 0.0:
		endless = 0.0

	if phase == 1:
		if _v44_last_phase != 1 or _v44_last_wave != wave_i:
			_v44_shop_steps = 0
	else:
		_v44_shop_steps = 0
	_v44_last_phase = phase
	_v44_last_wave = wave_i

	var time_left := 0.0
	var wave_duration := 0.0
	if wave_timer != null and is_instance_valid(wave_timer):
		time_left = _numeric(wave_timer.time_left, 0.0, "wave time_left")
		wave_duration = _numeric(wave_timer.wait_time, 0.0, "wave duration")

	var ifr_frac := 0.0
	if player != null and is_instance_valid(player):
		var itmr = player.get("_invincibility_timer")
		if itmr != null and is_instance_valid(itmr) and not itmr.is_stopped() and itmr.time_left > 0.0:
			ifr_frac = clamp(float(itmr.time_left) * 2.5, 0.0, 1.0)

	var tardi: float = _numeric(RunData.get_player_effect("hit_protection".hash(), 0), 0.0, "hit_protection") if has_p else 0.0
	if phase == 0 and player != null and is_instance_valid(player):
		var hp_live = player.get("_hit_protection")
		if typeof(hp_live) == TYPE_INT or typeof(hp_live) == TYPE_REAL:
			tardi = float(hp_live)
	if tardi < 0.0:
		tardi = 0.0

	var ban_budget := 0.0
	if RunData.is_ban_mode_active and RunData.is_ban_active_in_current_run() and has_p:
		var rem_ban = RunData.players_data[0].remaining_ban_token
		ban_budget = _numeric(rem_ban, 0.0, "remaining ban token") / float(RunData.BAN_MAX_TOKEN)

	var crate_open := false
	var c_item = null
	var c_cons = null
	var lvl_rr_price := 0.0
	if phase == 2 and scene != null:
		var u_ui = scene.get("_upgrades_ui")
		if u_ui != null and is_instance_valid(u_ui) and u_ui.has_method("_get_player_container"):
			var c_cont = u_ui._get_player_container(0)
			if _crate_container_offers(c_cont):
				crate_open = true
				c_item = c_cont.get("_item_data")
				c_cons = c_cont.get("_consumable_data")
			elif c_cont != null:
				var rbtn = c_cont.get("_reroll_button")
				if rbtn != null and is_instance_valid(rbtn) and rbtn.visible:
					lvl_rr_price = _numeric(c_cont.get("_reroll_price"), 0.0, "lvl_rr")

	var rr_frac := 0.0
	var has_free_rr := false
	if phase == 1 and scene != null:
		var rfeat := reroll_features(1, scene)
		if float(rfeat[1]) > 0.0:
			has_free_rr = true
		else:
			rr_frac = _v44_tanh(float(rfeat[0]) / max(1.0, materials))
	elif phase == 2 and not crate_open:
		rr_frac = _v44_tanh(lvl_rr_price / max(1.0, materials))

	var proj_hp: float = floor((materials * 0.5) / 13.0)
	obs[0] = clamp((perm_hp if phase == 1 else hp) / mhp, 0.0, 1.0)
	obs[1] = log(1.0 + max(0.0, max_hp) * 0.05)
	obs[2] = log(1.0 + max(0.0, perm_hp) * 0.05)
	obs[3] = 1.0 if danger_hp <= 1.0 else (0.5 if danger_hp <= 5.0 else 0.0)
	obs[4] = px / arena_w
	obs[5] = py / arena_h
	obs[6] = 1.0 if phase == 0 else 0.0
	obs[7] = 1.0 if phase == 1 else 0.0
	obs[8] = 1.0 if (phase == 2 and not crate_open) else 0.0
	obs[9] = 1.0 if (phase == 2 and crate_open) else 0.0
	obs[10] = log(1.0 + max(0.0, materials) * 0.02)
	obs[11] = log(1.0 + max(0.0, proj_hp) * 0.1)
	obs[12] = log(1.0 + max(0.0, level) * 0.05)
	obs[13] = clamp(xp / xp_need, 0.0, 1.0) if xp_need > 0.0 else 0.0
	obs[14] = log(1.0 + max(0.0, wave) * 0.05)
	obs[15] = min(wave * 0.04, 2.0)
	obs[16] = log(1.0 + max(0.0, endless)) * 0.15
	obs[17] = clamp(time_left / wave_duration, 0.0, 1.0) if wave_duration > 0.0 else 0.0
	obs[18] = ifr_frac
	obs[19] = min(tardi * 0.1, 1.0)

	var st_reg: float = _numeric(Utils.get_stat(Keys.stat_hp_regeneration_hash, 0), 0.0, "regen") if has_p else 0.0
	var st_arm: float = _numeric(Utils.get_stat(Keys.stat_armor_hash, 0), 0.0, "armor") if has_p else 0.0
	var st_spd: float = _numeric(Utils.get_stat("stat_speed".hash(), 0), 0.0, "spd") if has_p else 0.0
	var st_dod: float = _numeric(Utils.get_stat("stat_dodge".hash(), 0), 0.0, "dod") if has_p else 0.0
	var st_dmg: float = _numeric(Utils.get_stat("stat_percent_damage".hash(), 0), 0.0, "dmg") if has_p else 0.0
	var st_mel: float = _numeric(Utils.get_stat("stat_melee_damage".hash(), 0), 0.0, "mel") if has_p else 0.0
	var st_rng: float = _numeric(Utils.get_stat("stat_ranged_damage".hash(), 0), 0.0, "rng") if has_p else 0.0
	var st_ele: float = _numeric(Utils.get_stat("stat_elemental_damage".hash(), 0), 0.0, "ele") if has_p else 0.0
	var st_crt: float = _numeric(Utils.get_stat("stat_crit_chance".hash(), 0), 0.0, "crt") if has_p else 0.0
	var st_lck: float = _numeric(Utils.get_stat(Keys.stat_luck_hash, 0), 0.0, "lck") if has_p else 0.0
	var st_hrv: float = _numeric(Utils.get_stat(Keys.stat_harvesting_hash, 0), 0.0, "hrv") if has_p else 0.0
	var st_asp: float = _numeric(Utils.get_stat("stat_attack_speed".hash(), 0), 0.0, "asp") if has_p else 0.0
	var st_eng: float = _numeric(Utils.get_stat("stat_engineering".hash(), 0), 0.0, "eng") if has_p else 0.0
	var st_lfs: float = _numeric(Utils.get_stat("stat_lifesteal".hash(), 0), 0.0, "lfs") if has_p else 0.0
	var st_ran: float = _numeric(Utils.get_stat("stat_range".hash(), 0), 0.0, "ran") if has_p else 0.0
	var st_crs: float = _numeric(Utils.get_stat("stat_curse".hash(), 0), 0.0, "crs") if has_p else 0.0
	var ef_prc: float = _numeric(RunData.get_player_effect("piercing".hash(), 0), 0.0, "prc") if has_p else 0.0
	var ef_exp: float = _numeric(RunData.get_player_effect("explosion_damage".hash(), 0), 0.0, "exp") if has_p else 0.0
	var ef_pkr: float = _numeric(RunData.get_player_effect("pickup_range".hash(), 0), 0.0, "pkr") if has_p else 0.0

	obs[20] = _v44_tanh(st_reg / 25.0)
	obs[21] = _v44_tanh(st_arm / 20.0)
	obs[22] = _v44_tanh(st_spd / 40.0)
	obs[23] = clamp(st_dod / 60.0, 0.0, 1.0)
	obs[24] = _v44_tanh(st_dmg / 150.0)
	obs[25] = _v44_tanh(st_mel / 60.0)
	obs[26] = _v44_tanh(st_rng / 60.0)
	obs[27] = _v44_tanh(st_ele / 60.0)
	obs[28] = _v44_tanh(st_crt / 60.0)
	obs[29] = _v44_tanh(st_lck / 200.0)
	obs[30] = _v44_tanh(st_hrv / 150.0)
	obs[31] = _v44_tanh(st_asp / 120.0)
	obs[32] = _v44_tanh(st_eng / 60.0)
	obs[33] = _v44_tanh(st_lfs / 40.0)
	obs[34] = _v44_tanh(st_ran / 300.0)
	obs[35] = _v44_tanh(st_crs / 50.0)
	obs[36] = _v44_tanh(ef_prc * 0.2)
	obs[37] = _v44_tanh(ef_exp / 150.0)
	obs[38] = _v44_tanh(ef_pkr / 150.0)
	obs[39] = log(1.0 + tardi) * 0.25

	var p_wpns: Array = RunData.get_player_weapons(0) if has_p else []
	var nw: int = min(6, p_wpns.size())
	obs[40] = ban_budget
	obs[41] = rr_frac
	obs[42] = 1.0 if (phase == 1 and has_free_rr) else 0.0
	obs[43] = float(nw) / 6.0
	obs[44] = min(float(_v44_shop_steps) / (36.0 if is_v45 else 28.0), 2.0) if phase == 1 else 0.0
	obs[45] = clamp(min(px, arena_w - px) / 256.0, 0.0, 1.0)
	obs[46] = clamp(min(py, arena_h - py) / 256.0, 0.0, 1.0)
	obs[47] = 1.0 if ((wave >= 25.0 and max_hp >= 400.0) or (wave >= 30.0 and max_hp >= 250.0)) else 0.0

	if has_p:
		for g in range(V44_GUIDE_ITEM_IDS.size()):
			var cnt: int = int(RunData.get_nb_item(V44_GUIDE_ITEM_IDS[g].hash(), 0))
			obs[48 + g] = float(10 if cnt >= 10 else cnt) * 0.1

	var owned_wpn_ids := {}
	var owned_wpn_stems := {}
	var s_eth := 0.0
	var s_sup := 0.0
	var s_hvy := 0.0
	var s_gp := 0.0
	for wi in range(nw):
		var wd_i = p_wpns[wi]
		if wd_i == null:
			continue
		var my_s := str(wd_i.get("my_id"))
		var st_s := str(wd_i.get("weapon_id"))
		owned_wpn_ids[my_s] = int(owned_wpn_ids.get(my_s, 0)) + 1
		owned_wpn_stems[st_s] = true
		var wsets = wd_i.get("sets")
		if typeof(wsets) == TYPE_ARRAY:
			var has_gp := false
			for sd in wsets:
				if sd == null:
					continue
				var sid := str(sd.get("my_id"))
				if sid == "set_ethereal":
					s_eth += 1.0
				elif sid == "set_support":
					s_sup += 1.0
				elif sid == "set_heavy":
					s_hvy += 1.0
				elif sid == "set_gun" or sid == "set_precise":
					has_gp = true
			if has_gp:
				s_gp += 1.0
	obs[80] = s_eth / 6.0
	obs[81] = s_sup / 6.0
	obs[82] = s_hvy / 6.0
	obs[83] = s_gp / 6.0

	if is_v45 and phase != 0:
		var nw_idx: int = int(round(wave)) + 1
		var threat := 0.0
		if nw_idx == 20 or (nw_idx > 20 and (nw_idx % 10) == 0):
			threat = 1.0
		elif has_p and typeof(RunData.elites_spawn) == TYPE_ARRAY:
			for es in RunData.elites_spawn:
				if typeof(es) == TYPE_ARRAY and es.size() >= 2 and int(es[0]) == nw_idx:
					if int(es[1]) == EliteType.ELITE:
						threat = 0.75
					elif int(es[1]) == EliteType.HORDE:
						threat = 0.40
					break
			if threat == 0.0 and nw_idx > 20:
				threat = 0.75
		obs[84] = threat
		var mir_c := 0
		if has_p:
			var dup_effs = RunData.get_player_effect("duplicate_item".hash(), 0)
			if typeof(dup_effs) == TYPE_ARRAY:
				for de in dup_effs:
					if typeof(de) == TYPE_ARRAY and de.size() >= 2:
						mir_c += int(max(0, int(de[1])))
		obs[85] = min(float(mir_c), 6.0) / 6.0
		var one_hp := 0.0
		if has_p:
			var hsn = RunData.get_player_effect("hp_start_next_wave".hash(), 0)
			if (typeof(hsn) == TYPE_INT or typeof(hsn) == TYPE_REAL) and float(hsn) < 100.0:
				one_hp = 1.0
		obs[86] = one_hp

	# [192..227] 6 owned weapons x 6
	var w_locked: bool = has_p and bool(RunData.get_player_effect_bool(Keys.lock_current_weapons_hash, 0))
	var live_wnodes: Array = []
	if phase == 0 and player != null and is_instance_valid(player):
		var cw = player.get("current_weapons")
		if typeof(cw) == TYPE_ARRAY:
			live_wnodes = cw
	for w in range(6):
		var wb: int = 192 + w * 6
		if phase == 0 and w < live_wnodes.size() and live_wnodes[w] != null and is_instance_valid(live_wnodes[w]):
			var wn = live_wnodes[w]
			var wstem := str(wn.get("weapon_id"))
			var wtier_i: int = int(round(_numeric(wn.get("tier"), 0.0, "wtier")))
			var wid: int = _v44_wpn_live_idx(wstem, wtier_i)
			if wid < 0 and w < nw and p_wpns[w] != null:
				wid = _v44_wpn_my_idx(str(p_wpns[w].get("my_id")))
			if wid >= 0:
				var wstats = wn.get("current_stats")
				var cd_max: float = _numeric(wstats.get("cooldown") if wstats != null else 1.0, 1.0, "wcd")
				var cd_cur: float = _numeric(wn.get("_current_cooldown"), 0.0, "wcd_cur")
				obs[wb + 0] = float(wid + 1) / 256.0
				obs[wb + 1] = float(wtier_i + 1) * 0.25
				obs[wb + 2] = clamp(cd_cur / max(1.0, cd_max), 0.0, 1.0)
				obs[wb + 3] = 0.0
				obs[wb + 4] = 0.0
				obs[wb + 5] = 1.0 if (FAST_DEMON_PIVOT_WEAPONS.has(wstem) or (is_v45 and (wstem == "weapon_scythe" or wstem == "weapon_particle_accelerator"))) else 0.0
		elif w < nw and p_wpns[w] != null:
			var wd = p_wpns[w]
			var wstem2 := str(wd.get("weapon_id"))
			var my_s2 := str(wd.get("my_id"))
			var wtier2_i: int = int(round(_numeric(wd.get("tier"), 0.0, "wtier2")))
			var wid2: int = _v44_wpn_my_idx(my_s2)
			if wid2 < 0:
				wid2 = _v44_wpn_live_idx(wstem2, wtier2_i)
			if wid2 >= 0:
				var can_comb: bool = wd.get("upgrades_into") != null and int(owned_wpn_ids.get(my_s2, 0)) >= 2
				var can_act := false
				if phase == 1 and nw >= 2 and not w_locked:
					if wave_i < 25 and wstem2 == "weapon_ghost_scepter":
						can_act = (nw >= 6 and can_comb)
					else:
						can_act = true
				obs[wb + 0] = float(wid2 + 1) / 256.0
				obs[wb + 1] = float(wtier2_i + 1) * 0.25
				obs[wb + 2] = 0.0 if phase == 0 else (1.0 if can_comb else 0.0)
				obs[wb + 3] = 0.0
				obs[wb + 4] = 1.0 if can_act else 0.0
				obs[wb + 5] = 1.0 if (FAST_DEMON_PIVOT_WEAPONS.has(wstem2) or (is_v45 and (wstem2 == "weapon_scythe" or wstem2 == "weapon_particle_accelerator"))) else 0.0

	# [228..259] 4 interwave offers x 8
	if phase == 1:
		var denom: float = max(1.0, cur_c)
		var scont = live_shop_container(scene)
		var soffers := _live_shop_offers(scont)
		var n_off := 0
		for i in range(min(4, soffers.size())):
			var entry = soffers[i]
			if entry == null or not is_instance_valid(entry) or entry.get("item_data") == null:
				continue
			n_off += 1
			var data = entry.get("item_data")
			var ob: int = 228 + i * 8
			var pr: float = _numeric(entry.get("value"), 0.0, "shop_pr")
			var is_w: bool = data is WeaponData
			var elig: bool = weapon_offer_eligible(scont, entry) if is_w else true
			var buyable: bool = elig and cur_c >= pr
			var is_locked: bool = _bool_field(entry, "locked")
			var is_cursed: bool = _bool_field(data, "is_cursed")
			var my_id := str(data.get("my_id"))
			var tier_v: float = _numeric(data.get("tier"), 0.0, "shop_tier")
			if is_w:
				var swid: int = _v44_wpn_my_idx(my_id)
				if swid < 0:
					swid = _v44_wpn_live_idx(str(data.get("weapon_id")), int(round(tier_v)))
				obs[ob + 0] = 2.0 if swid >= 0 else 0.0
				obs[ob + 1] = float(swid + 1) / 256.0 if swid >= 0 else 0.0
				var dup := 0.0
				if data.get("upgrades_into") != null and int(owned_wpn_ids.get(my_id, 0)) > 0:
					dup = 1.0
				elif owned_wpn_stems.has(str(data.get("weapon_id"))):
					dup = 0.5
				obs[ob + 6] = dup
			else:
				var siid: int = _v44_item_idx(my_id)
				obs[ob + 0] = 1.0 if siid >= 0 else 0.0
				obs[ob + 1] = float(siid + 1) / 256.0 if siid >= 0 else 0.0
				var oc: int = int(RunData.get_nb_item(my_id.hash(), 0)) if has_p else 0
				obs[ob + 6] = float(10 if oc >= 10 else oc) * 0.1
			obs[ob + 2] = _v44_tanh(pr / denom)
			obs[ob + 3] = 1.0 if buyable else 0.0
			obs[ob + 4] = 1.0 if is_locked else 0.0
			obs[ob + 5] = 1.0 if is_cursed else 0.0
			obs[ob + 7] = (tier_v + 1.0) * 0.25
		return {
			"obs": obs, "written": FAST_V44_OBS_SIZE, "phase": phase, "errors": [],
			"counts": {"enemies_nodes": 0, "enemies_slots": 0, "projectiles": 0, "consumables": 0,
				"shop_active": 1, "offers_active": n_off, "weapon_live": 0, "weapon_source": "run_data_inventory", "weapon_ok": 1},
			"notes": [], "unmapped": [], "unmapped_live": []
		}

	if phase == 2:
		if crate_open and c_item != null:
			var cid_s := str(c_item.get("my_id"))
			var cid: int = _v44_item_idx(cid_s)
			if cid >= 0:
				var base_val: int = int(_numeric(c_item.get("value"), 10.0, "crate_val"))
				var rec_gold: float = max(1.0, float(ItemService.get_recycling_value(RunData.current_wave, base_val, 0, false)))
				var cc: int = int(RunData.get_nb_item(cid_s.hash(), 0)) if has_p else 0
				var c_tier: float = _numeric(c_item.get("tier"), 0.0, "crate_tier")
				var is_leg: bool = c_cons != null and str(c_cons.get("my_id")) == "consumable_legendary_item_box"
				obs[228] = 1.0
				obs[229] = float(cid + 1) / 256.0
				obs[230] = _v44_tanh(rec_gold * 0.01)
				obs[231] = 1.0
				obs[232] = 0.0
				obs[233] = 0.0
				obs[234] = float(10 if cc >= 10 else cc) * 0.1
				obs[235] = 1.25 if is_leg else (c_tier + 1.0) * 0.25
		else:
			var loffers := _live_level_up_offers(scene)
			for i in range(min(4, loffers.size())):
				var lo = loffers[i]
				if not bool(lo["visible"]) or lo["data"] == null:
					continue
				var udata = lo["data"]
				var utier: float = _numeric(udata.get("tier"), 0.0, "utier")
				var dom_key := ""
				var dom_val := 0.0
				var ueffs = udata.get("effects")
				if typeof(ueffs) == TYPE_ARRAY:
					for ef in ueffs:
						if ef != null:
							var rv: float = _numeric(ef.get("value"), 0.0, "ueff")
							if abs(rv) > abs(dom_val):
								dom_val = rv
								dom_key = str(ef.get("key"))
				var st_id: int = upgrade_stat_id(dom_key) if dom_key != "" else -1
				if st_id >= 0 and st_id < 19:
					var ob2: int = 228 + i * 8
					var tn: float = (utier + 1.0) * 0.25
					obs[ob2 + 0] = 3.0
					obs[ob2 + 1] = float(st_id + 1) / 32.0
					obs[ob2 + 2] = tn
					obs[ob2 + 3] = 1.0
					obs[ob2 + 4] = 0.0
					obs[ob2 + 5] = 0.0
					obs[ob2 + 6] = _v44_tanh(dom_val / 15.0)
					obs[ob2 + 7] = tn
		return {
			"obs": obs, "written": FAST_V44_OBS_SIZE, "phase": phase, "errors": [],
			"counts": {"enemies_nodes": 0, "enemies_slots": 0, "projectiles": 0, "consumables": 0,
				"shop_active": 0, "offers_active": 1, "weapon_live": 1, "weapon_source": "arena_weapon_nodes", "weapon_ok": 1},
			"notes": [], "unmapped": [], "unmapped_live": []
		}

	# Phase 0: Combat — 8x3x4 polar radar [96..191], arena scalars [84..95],
	# top-12 enemies [260..355], top-12 projs/telegraphs/births [356..427], top-5 pickups [428..447]
	var hp_safe: float = hp if hp > 1.0 else 1.0
	var rad := PoolRealArray()
	rad.resize(V44_RAD_SIZE)
	for rk in range(V44_RAD_SIZE):
		rad[rk] = 0.0

	var sp_node = scene.get_node_or_null("EntitySpawner") if scene != null else null
	var enemies := _observation_enemies(scene, sp_node)

	var sp_keys := []
	var sp_rows := []
	var all_keys := []
	var all_rows := []
	var e_best_dx := 0.0
	var e_best_dy := 0.0
	var e_d2 := 1e30
	var any_boss := false
	var any_elite := false
	var live_en_count := 0
	for e in enemies:
		var cs = e.get("current_stats")
		if cs != null and _numeric(cs.get("health"), 1.0, "ehp") <= 0.0:
			continue
		var edx: float = e.global_position.x - px
		var edy: float = e.global_position.y - py
		if not (_finite(edx) and _finite(edy)):
			continue
		live_en_count += 1
		var is_boss: bool = (e is Boss)
		var is_elite: bool = (not is_boss) and _bool_field(e, "is_elite")
		if is_boss:
			any_boss = true
		elif is_elite:
			any_elite = true
		var d2: float = edx * edx + edy * edy
		if d2 < e_d2:
			e_d2 = d2
			e_best_dx = edx
			e_best_dy = edy
		var bd: int = _v44_polar_band(d2)
		if bd >= 0:
			var ridx: int = bd * 8 + _v44_polar_oct(edx, edy)
			rad[ridx] = rad[ridx] + (3.0 if (is_boss or is_elite) else 1.0)
		var is_chg: bool = _bool_field(e, "_move_locked")
		var is_lt: bool = _bool_field(e, "is_loot")
		var efn := str(e.filename).to_lower()
		var is_sup: bool = (efn.find("/healer") >= 0) or (efn.find("/buffer") >= 0)
		var is_sp: bool = is_boss or is_elite or is_chg or is_sup or is_lt
		var entry := [e, edx, edy, is_boss, is_elite, is_chg, is_sup, is_lt]
		if is_sp:
			_v44_push_topk(sp_keys, sp_rows, 4, d2, entry)
		_v44_push_topk(all_keys, all_rows, V44_EN_N, d2, entry)

	var chosen_en := []
	var chosen_ids := {}
	for sr in sp_rows:
		chosen_en.push_back(sr)
		chosen_ids[sr[0].get_instance_id()] = true
	for ar in all_rows:
		if chosen_en.size() >= V44_EN_N:
			break
		if not chosen_ids.has(ar[0].get_instance_id()):
			chosen_en.push_back(ar)
	for slot in range(chosen_en.size()):
		var er: Array = chosen_en[slot]
		var en = er[0]
		var edx: float = float(er[1])
		var edy: float = float(er[2])
		var is_boss: bool = bool(er[3])
		var is_elite: bool = bool(er[4])
		var is_chg: bool = bool(er[5])
		var is_sup: bool = bool(er[6])
		var is_lt: bool = bool(er[7])
		var vx := 0.0
		var vy := 0.0
		var lv = en.get("linear_velocity")
		if typeof(lv) == TYPE_VECTOR2 and lv.length_squared() > 1.0:
			vx = lv.x
			vy = lv.y
		else:
			var espd: float = _stat(en.current_stats, "speed", "enemy.speed")
			var bspd: float = _numeric(en.get("bonus_speed"), 0.0, "enemy.bonus_speed")
			var cmov = en.get("_current_movement")
			var tot_spd: float = max(0.0, espd + bspd)
			if is_chg and bspd <= 0.0:
				tot_spd = espd * 2.2
			if typeof(cmov) == TYPE_VECTOR2 and cmov.length_squared() > 1e-4:
				var cdir: Vector2 = cmov.normalized()
				vx = cdir.x * tot_spd
				vy = cdir.y * tot_spd
			elif not is_chg:
				var inv: float = 1.0 / sqrt(edx * edx + edy * edy + 1e-4)
				var sp: float = tot_spd if is_lt else -tot_spd
				vx = edx * inv * sp
				vy = edy * inv * sp
		var edmg: float = _stat(en.current_stats, "damage", "enemy.damage")
		var role := 0.20
		if is_boss:
			role = 1.0
		elif is_elite:
			role = 0.75
		elif is_chg:
			role = 0.50
		elif is_sup:
			role = 0.35
		elif is_lt:
			role = -0.50
		var tcd := 0.0
		if is_chg:
			tcd = 1.0
		else:
			var ab = en.get("_current_attack_behavior")
			if ab != null and is_instance_valid(ab):
				var acd = ab.get("_current_cd")
				if typeof(acd) == TYPE_INT or typeof(acd) == TYPE_REAL:
					var acdf: float = float(acd)
					if acdf > 0.0 and acdf < 500.0:
						tcd = clamp(1.0 - acdf / 120.0, 0.0, 1.0)
		var eb: int = 260 + slot * 8
		obs[eb + 0] = 1.0
		obs[eb + 1] = clamp(edx / 512.0, -2.0, 2.0)
		obs[eb + 2] = clamp(edy / 512.0, -2.0, 2.0)
		obs[eb + 3] = clamp(vx / 500.0, -2.0, 2.0)
		obs[eb + 4] = clamp(vy / 500.0, -2.0, 2.0)
		obs[eb + 5] = _v44_tanh(edmg / hp_safe)
		obs[eb + 6] = role
		obs[eb + 7] = tcd

	var pk_keys := []
	var pk_rows := []
	var neutrals = sp_node.get("neutrals") if sp_node != null and is_instance_valid(sp_node) else null
	if typeof(neutrals) == TYPE_ARRAY:
		for tr in neutrals:
			if tr == null or not is_instance_valid(tr) or _bool_field(tr, "dead"):
				continue
			var tdx: float = tr.global_position.x - px
			var tdy: float = tr.global_position.y - py
			var td2: float = tdx * tdx + tdy * tdy
			var tbd: int = _v44_polar_band(td2)
			if tbd >= 0:
				var tridx: int = 48 + tbd * 8 + _v44_polar_oct(tdx, tdy)
				rad[tridx] = rad[tridx] + 0.5
			_v44_push_topk(pk_keys, pk_rows, V44_PK_N, td2 * 0.65, [tdx, tdy, 0.25])

	var pr_keys := []
	var pr_rows := []
	var bul_keys := []
	var bul_rows := []
	var tele_keys := []
	var tele_rows := []
	var n_proj := 0
	var p_best_dx := 0.0
	var p_best_dy := 0.0
	var p_d2 := 1e30
	var p_cont := _container(scene, "EnemyProjectiles")
	if p_cont != null:
		for p in p_cont.get_children():
			if not (p is Projectile) or not is_instance_valid(p):
				continue
			var pfn := str(p.filename).to_lower()
			var is_slash: bool = pfn.find("slash") >= 0
			var is_pillar: bool = pfn.find("pillar") >= 0
			var is_tele: bool = is_slash or is_pillar
			var anim_pos := 0.0
			if is_v45 and is_tele:
				var ap = p.get_node_or_null("AnimationPlayer")
				if ap != null and is_instance_valid(ap) and str(ap.assigned_animation) != "":
					anim_pos = float(ap.current_animation_position)
				if is_pillar and anim_pos > 0.68:
					continue
			n_proj += 1
			var pdx: float = p.global_position.x - px
			var pdy: float = p.global_position.y - py
			var pd2: float = pdx * pdx + pdy * pdy
			var pbd: int = _v44_polar_band(pd2)
			if pbd >= 0:
				var pridx: int = 24 + pbd * 8 + _v44_polar_oct(pdx, pdy)
				rad[pridx] = rad[pridx] + (2.5 if is_tele else 1.0)
			if pd2 < p_d2:
				p_d2 = pd2
				p_best_dx = pdx
				p_best_dy = pdy
			var pvx := 0.0
			var pvy := 0.0
			var urg := 1.0
			if is_tele:
				if is_v45:
					var on_t: float = 0.48 if is_slash else 0.54
					var prog: float = clamp(anim_pos / on_t, 0.0, 1.0)
					urg = 0.70 + 0.30 * prog
					if is_slash:
						var rot_a: float = float(p.global_rotation)
						pvx = cos(rot_a) * 600.0
						pvy = sin(rot_a) * 600.0
			else:
				var pv = p.get("velocity")
				if typeof(pv) == TYPE_VECTOR2:
					pvx = pv.x
					pvy = pv.y
				var pdmg: float = float(p.get_damage()) if p.has_method("get_damage") else 1.0
				urg = 0.6 if pdmg >= hp_safe else 0.3
			if is_v45:
				if is_tele:
					_v44_push_topk(tele_keys, tele_rows, V44_PR_N, pd2, [pdx, pdy, pvx, pvy, urg])
				else:
					_v44_push_topk(bul_keys, bul_rows, V44_PR_N, pd2, [pdx, pdy, pvx, pvy, urg])
			else:
				_v44_push_topk(pr_keys, pr_rows, V44_PR_N, pd2, [pdx, pdy, pvx, pvy, urg])

	var births_box = scene.get("_births_container") if scene != null else null
	if births_box != null and is_instance_valid(births_box):
		for child in births_box.get_children():
			if child == null or not is_instance_valid(child) or not child.visible:
				continue
			var rem: float = _numeric(child.get("_current_time_before_spawn"), 30.0, "birth_rem")
			if rem <= 0.0:
				continue
			var tot: float = _numeric(child.get("time_before_spawn"), 60.0, "birth_tot")
			if tot <= 0.0:
				tot = 60.0
			var bdx: float = child.global_position.x - px
			var bdy: float = child.global_position.y - py
			var bd2: float = bdx * bdx + bdy * bdy
			var burg: float = clamp(1.0 - rem / tot, 0.1, 1.0)
			var bbd: int = _v44_polar_band(bd2)
			if bbd >= 0:
				var bridx: int = 24 + bbd * 8 + _v44_polar_oct(bdx, bdy)
				rad[bridx] = rad[bridx] + burg
			if rem <= 30.0:
				if is_v45:
					_v44_push_topk(tele_keys, tele_rows, V44_PR_N, bd2, [bdx, bdy, 0.0, 0.0, -burg])
				else:
					_v44_push_topk(pr_keys, pr_rows, V44_PR_N, bd2, [bdx, bdy, 0.0, 0.0, -burg])

	if is_v45:
		var spare_for_b: int = (6 - tele_rows.size()) if tele_rows.size() < 6 else 0
		var take_b: int = int(min(bul_rows.size(), 6 + spare_for_b))
		var take_t: int = int(min(tele_rows.size(), V44_PR_N - take_b))
		for jb in range(take_b):
			pr_rows.push_back(bul_rows[jb])
		for jt in range(take_t):
			pr_rows.push_back(tele_rows[jt])

	for j in range(pr_rows.size()):
		var prr: Array = pr_rows[j]
		var pb: int = 356 + j * 6
		obs[pb + 0] = 1.0
		obs[pb + 1] = clamp(float(prr[0]) / 512.0, -2.0, 2.0)
		obs[pb + 2] = clamp(float(prr[1]) / 512.0, -2.0, 2.0)
		obs[pb + 3] = clamp(float(prr[2]) / 600.0, -2.0, 2.0)
		obs[pb + 4] = clamp(float(prr[3]) / 600.0, -2.0, 2.0)
		obs[pb + 5] = float(prr[4])

	var m_best_dx := 0.0
	var m_best_dy := 0.0
	var m_d2 := 1e30
	var floor_gold := 0.0
	var golds = scene.get("_active_golds") if scene != null else null
	if typeof(golds) == TYPE_ARRAY:
		for gold in golds:
			if gold == null or not is_instance_valid(gold):
				continue
			var gval: float = _numeric(gold.get("value"), 1.0, "gold_val")
			floor_gold += gval
			var gdx: float = gold.global_position.x - px
			var gdy: float = gold.global_position.y - py
			var gd2: float = gdx * gdx + gdy * gdy
			if gd2 < m_d2:
				m_d2 = gd2
				m_best_dx = gdx / 1024.0
				m_best_dy = gdy / 768.0
			var gbd: int = _v44_polar_band(gd2)
			if gbd >= 0:
				var gridx: int = 72 + gbd * 8 + _v44_polar_oct(gdx, gdy)
				rad[gridx] = rad[gridx] + gval * 0.05
			_v44_push_topk(pk_keys, pk_rows, V44_PK_N, gd2, [gdx, gdy, 0.15])

	var c_best_dx := 0.0
	var c_best_dy := 0.0
	var c_d2 := 1e30
	var n_cons := 0
	var c_cont := _container(scene, "Consumables")
	if c_cont != null:
		for c in c_cont.get_children():
			if not (c is Consumable) or not is_instance_valid(c):
				continue
			n_cons += 1
			var cdx: float = c.global_position.x - px
			var cdy: float = c.global_position.y - py
			var cd2: float = cdx * cdx + cdy * cdy
			if cd2 < c_d2:
				c_d2 = cd2
				c_best_dx = cdx / 1024.0
				c_best_dy = cdy / 768.0
			var cdata = c.get("consumable_data")
			var cmid := str(cdata.get("my_id")) if cdata != null else ""
			var rw := 1.0
			var pw := 0.35
			var kc := 0.50
			if cmid == "consumable_legendary_item_box":
				rw = 3.0; pw = 0.10; kc = 1.0
			elif cmid == "consumable_item_box" or (cdata != null and _bool_field(cdata, "to_be_processed_at_end_of_wave")):
				rw = 2.0; pw = 0.20; kc = 0.75
			var cbd: int = _v44_polar_band(cd2)
			if cbd >= 0:
				var cridx: int = 48 + cbd * 8 + _v44_polar_oct(cdx, cdy)
				rad[cridx] = rad[cridx] + rw
			_v44_push_topk(pk_keys, pk_rows, V44_PK_N, cd2 * pw, [cdx, cdy, kc])

	for j in range(pk_rows.size()):
		var pkr: Array = pk_rows[j]
		var kb: int = 428 + j * 4
		obs[kb + 0] = 1.0
		obs[kb + 1] = clamp(float(pkr[0]) / 512.0, -2.0, 2.0)
		obs[kb + 2] = clamp(float(pkr[1]) / 512.0, -2.0, 2.0)
		obs[kb + 3] = float(pkr[2])

	obs[84] = _v44_tanh(float(live_en_count) / 60.0)
	obs[85] = 1.0 if any_boss else (0.5 if any_elite else 0.0)
	obs[86] = _v44_tanh(float(n_proj) / 32.0)
	obs[87] = log(1.0 + floor_gold * 0.02)
	obs[88] = m_best_dx
	obs[89] = m_best_dy
	obs[90] = c_best_dx
	obs[91] = c_best_dy
	if e_d2 < 1e29:
		obs[92] = clamp(e_best_dx / 512.0, -2.0, 2.0)
		obs[93] = clamp(e_best_dy / 512.0, -2.0, 2.0)
	if p_d2 < 1e29:
		obs[94] = clamp(p_best_dx / 512.0, -2.0, 2.0)
		obs[95] = clamp(p_best_dy / 512.0, -2.0, 2.0)

	for rk in range(V44_RAD_SIZE):
		obs[96 + rk] = min(log(1.0 + rad[rk]) * 0.35, 1.5)

	return {
		"obs": obs, "written": FAST_V44_OBS_SIZE, "phase": phase, "errors": [],
		"counts": {"enemies_nodes": live_en_count, "enemies_slots": chosen_en.size(),
			"projectiles": n_proj, "consumables": n_cons,
			"shop_active": 0, "offers_active": 0, "weapon_live": 1, "weapon_source": "arena_weapon_nodes", "weapon_ok": 1},
		"notes": [], "unmapped": [], "unmapped_live": []
	}


func observe_clean_192(tree: SceneTree, player, phase: int, wave_timer, fallback_position := Vector2.ZERO) -> Dictionary:
	var obs := PoolRealArray()
	obs.resize(FAST_OBS_SIZE)
	for i in range(FAST_OBS_SIZE):
		obs[i] = 0.0
	var scene = tree.current_scene if tree != null else null
	var position: Vector2 = fallback_position
	if player != null and is_instance_valid(player):
		position = player.global_position
	var px: float = position.x
	var py: float = position.y

	var has_p: bool = RunData.players_data.size() > 0
	var hp: float = _numeric(RunData.get_player_current_health(0), 0.0, "player health") if has_p else 0.0
	var max_hp: float = _numeric(RunData.get_player_max_health(0), 1.0, "player max health") if has_p else 1.0
	var mhp: float = max_hp if max_hp > 1.0 else 1.0
	var materials: float = _numeric(RunData.get_player_gold(0), 0.0, "player materials") if has_p else 0.0
	var level: float = _numeric(RunData.get_player_level(0), 0.0, "player level") if has_p else 0.0
	var xp: float = _numeric(RunData.get_player_xp(0), 0.0, "player xp") if has_p else 0.0
	var xp_need: float = _numeric(RunData.get_next_level_xp_needed(0), 1.0, "player xp_need") if has_p else 1.0
	var wave: float = _numeric(RunData.current_wave, 1.0, "wave")
	var endless: float = _numeric(RunData.get_endless_factor(), 0.0, "endless factor")
	if endless < 0.0:
		endless = 0.0

	var time_left := 0.0
	var wave_duration := 0.0
	if wave_timer != null and is_instance_valid(wave_timer):
		time_left = _numeric(wave_timer.time_left, 0.0, "wave time_left")
		wave_duration = _numeric(wave_timer.wait_time, 0.0, "wave duration")

	var ifr_frac := 0.0
	if player != null and is_instance_valid(player):
		var itmr = player.get("_invincibility_timer")
		if itmr != null and is_instance_valid(itmr) and not itmr.is_stopped() and itmr.time_left > 0.0:
			ifr_frac = clamp(float(itmr.time_left) * 2.5, 0.0, 1.0)

	var tardi: float = _numeric(RunData.get_player_effect("hit_protection".hash(), 0), 0.0, "hit_protection") if has_p else 0.0
	if phase == 0 and player != null and is_instance_valid(player):
		var hp_live = player.get("_hit_protection")
		if typeof(hp_live) == TYPE_INT or typeof(hp_live) == TYPE_REAL:
			tardi = float(hp_live)

	var ban_budget := 0.0
	if RunData.is_ban_mode_active and RunData.is_ban_active_in_current_run() and has_p:
		var rem_ban = RunData.players_data[0].remaining_ban_token
		ban_budget = _numeric(rem_ban, 0.0, "remaining ban token") / float(RunData.BAN_MAX_TOKEN)

	var crate_open := false
	var c_item = null
	var lvl_rr_price := 0.0
	if phase == 2 and scene != null:
		var u_ui = scene.get("_upgrades_ui")
		if u_ui != null and is_instance_valid(u_ui) and u_ui.has_method("_get_player_container"):
			var c_cont = u_ui._get_player_container(0)
			if _crate_container_offers(c_cont):
				crate_open = true
				c_item = c_cont.get("_item_data")
			elif c_cont != null:
				var rbtn = c_cont.get("_reroll_button")
				if rbtn != null and is_instance_valid(rbtn) and rbtn.visible:
					lvl_rr_price = _numeric(c_cont.get("_reroll_price"), 0.0, "lvl_rr")

	var rr_frac := 0.0
	if phase == 1 and scene != null:
		var rfeat := reroll_features(1, scene)
		if float(rfeat[1]) == 0.0:
			rr_frac = clamp(float(rfeat[0]) / max(1.0, materials), 0.0, 2.0)
	elif phase == 2 and not crate_open:
		rr_frac = clamp(lvl_rr_price / max(1.0, materials), 0.0, 2.0)

	var proj_hp: float = floor((materials * 0.5) / 13.0)
	obs[0] = (max_hp if phase == 1 else hp) / mhp
	obs[1] = log(1.0 + max(0.0, max_hp) * 0.05)
	obs[2] = px / arena_w
	obs[3] = py / arena_h
	obs[4] = float(phase) * 0.5
	obs[5] = log(1.0 + max(0.0, materials) * 0.02)
	obs[6] = min(proj_hp * 0.1, 5.0)
	obs[7] = level * 0.05
	obs[8] = clamp(xp / xp_need, 0.0, 1.0) if xp_need > 0.0 else 0.0
	obs[9] = wave * 0.02
	obs[10] = log(1.0 + max(0.0, endless)) * 0.15
	obs[11] = clamp(time_left / wave_duration, 0.0, 1.0) if wave_duration > 0.0 else 0.0
	obs[12] = ifr_frac
	obs[13] = log(1.0 + max(0.0, tardi))
	obs[14] = ban_budget
	obs[15] = rr_frac

	var st_reg: float = _numeric(Utils.get_stat(Keys.stat_hp_regeneration_hash, 0), 0.0, "regen") if has_p else 0.0
	var st_arm: float = _numeric(Utils.get_stat(Keys.stat_armor_hash, 0), 0.0, "armor") if has_p else 0.0
	var st_spd: float = _numeric(Utils.get_stat("stat_speed".hash(), 0), 0.0, "spd") if has_p else 0.0
	var st_dod: float = _numeric(Utils.get_stat("stat_dodge".hash(), 0), 0.0, "dod") if has_p else 0.0
	var st_dmg: float = _numeric(Utils.get_stat("stat_percent_damage".hash(), 0), 0.0, "dmg") if has_p else 0.0
	var st_mel: float = _numeric(Utils.get_stat("stat_melee_damage".hash(), 0), 0.0, "mel") if has_p else 0.0
	var st_rng: float = _numeric(Utils.get_stat("stat_ranged_damage".hash(), 0), 0.0, "rng") if has_p else 0.0
	var st_ele: float = _numeric(Utils.get_stat("stat_elemental_damage".hash(), 0), 0.0, "ele") if has_p else 0.0
	var st_crt: float = _numeric(Utils.get_stat("stat_crit_chance".hash(), 0), 0.0, "crt") if has_p else 0.0
	var st_lck: float = _numeric(Utils.get_stat(Keys.stat_luck_hash, 0), 0.0, "lck") if has_p else 0.0
	var st_hrv: float = _numeric(Utils.get_stat(Keys.stat_harvesting_hash, 0), 0.0, "hrv") if has_p else 0.0
	var st_asp: float = _numeric(Utils.get_stat("stat_attack_speed".hash(), 0), 0.0, "asp") if has_p else 0.0
	var st_eng: float = _numeric(Utils.get_stat("stat_engineering".hash(), 0), 0.0, "eng") if has_p else 0.0
	var st_lfs: float = _numeric(Utils.get_stat("stat_lifesteal".hash(), 0), 0.0, "lfs") if has_p else 0.0
	var st_ran: float = _numeric(Utils.get_stat("stat_range".hash(), 0), 0.0, "ran") if has_p else 0.0
	var ef_prc: float = _numeric(RunData.get_player_effect("piercing".hash(), 0), 0.0, "prc") if has_p else 0.0
	var ef_exp: float = _numeric(RunData.get_player_effect("explosion_damage".hash(), 0), 0.0, "exp") if has_p else 0.0
	var ef_pkr: float = _numeric(RunData.get_player_effect("pickup_range".hash(), 0), 0.0, "pkr") if has_p else 0.0

	obs[16] = clamp(st_reg / 30.0, -1.0, 3.0)
	obs[17] = clamp(st_arm * 0.05, -1.0, 3.0)
	obs[18] = clamp(st_spd * 0.01, -1.0, 2.0)
	obs[19] = clamp(st_dod / 60.0, 0.0, 1.0)
	obs[20] = clamp(st_dmg * 0.01, -1.0, 4.0)
	obs[21] = clamp(st_mel * 0.02, -1.0, 4.0)
	obs[22] = clamp(st_rng * 0.02, -1.0, 4.0)
	obs[23] = clamp(st_ele * 0.02, -1.0, 4.0)
	obs[24] = clamp(st_crt * 0.01, -0.5, 1.5)
	obs[25] = clamp(st_lck * 0.01, -0.5, 3.0)
	obs[26] = clamp(st_hrv * 0.01, -0.5, 4.0)
	obs[27] = clamp(st_asp * 0.01, -1.0, 4.0)
	obs[28] = clamp(st_eng * 0.02, -1.0, 3.0)
	obs[29] = clamp(st_lfs * 0.02, 0.0, 2.0)
	obs[30] = clamp(st_ran / 300.0, -1.0, 3.0)
	obs[31] = clamp(ef_prc * 0.2, 0.0, 2.0)

	var p_wpns: Array = RunData.get_player_weapons(0) if has_p else []
	obs[32] = clamp(ef_exp * 0.01, 0.0, 3.0)
	obs[33] = clamp(ef_pkr * 0.01, 0.0, 3.0)
	obs[34] = float(min(6, p_wpns.size())) / 6.0
	obs[35] = 1.0 if (phase == 2 and crate_open) else 0.0

	var owned_wpn_ids := {}
	for w in p_wpns:
		if w != null:
			var wid_s := str(w.get("my_id"))
			owned_wpn_ids[wid_s] = int(owned_wpn_ids.get(wid_s, 0)) + 1

	var live_wnodes: Array = []
	if phase == 0 and player != null and is_instance_valid(player):
		var cw = player.get("current_weapons")
		if typeof(cw) == TYPE_ARRAY:
			live_wnodes = cw

	for w in range(6):
		var wb: int = 36 + w * 3
		if phase == 0 and w < live_wnodes.size() and live_wnodes[w] != null and is_instance_valid(live_wnodes[w]):
			var wn = live_wnodes[w]
			var wstem := str(wn.get("weapon_id"))
			var wtier: float = _numeric(wn.get("tier"), 0.0, "wtier")
			var wstats = wn.get("current_stats")
			var is_rng: bool = wstats is RangedWeaponStats
			var cd_max: float = _numeric(wstats.get("cooldown") if wstats != null else 1.0, 1.0, "wcd")
			var cd_cur: float = _numeric(wn.get("_current_cooldown"), 0.0, "wcd_cur")
			obs[wb + 0] = _wpn_role_code_gd(wstem, is_rng)
			obs[wb + 1] = (wtier + 1.0) * 0.25
			obs[wb + 2] = clamp(cd_cur / max(1.0, cd_max), 0.0, 1.0)
		elif w < p_wpns.size() and p_wpns[w] != null:
			var wd = p_wpns[w]
			var wstem2 := str(wd.get("weapon_id"))
			var wtier2: float = _numeric(wd.get("tier"), 0.0, "wtier2")
			var is_rng2: bool = wd.get("stats") is RangedWeaponStats
			var my_s := str(wd.get("my_id"))
			var can_comb: bool = wd.get("upgrades_into") != null and int(owned_wpn_ids.get(my_s, 0)) >= 2
			obs[wb + 0] = _wpn_role_code_gd(wstem2, is_rng2)
			obs[wb + 1] = (wtier2 + 1.0) * 0.25
			obs[wb + 2] = 0.0 if phase == 0 else (1.0 if can_comb else 0.25)

	if phase == 1:
		var hp_shop: bool = has_p and bool(RunData.get_player_effect_bool(Keys.hp_shop_hash, 0))
		var cur: float = _numeric(RunData.get_player_currency(0), 0.0, "shop_cur") if has_p else materials
		var wave_i: int = int(wave)
		var spicy_cnt: int = int(RunData.get_nb_item("item_spicy_sauce".hash(), 0)) if has_p else 0
		var garden_cnt: int = int(RunData.get_nb_item("item_garden".hash(), 0)) if has_p else 0
		var scont = live_shop_container(scene)
		var soffers := _live_shop_offers(scont)
		for i in range(min(4, soffers.size())):
			var entry = soffers[i]
			if entry == null or not is_instance_valid(entry) or entry.get("item_data") == null:
				continue
			var data = entry.get("item_data")
			var ob: int = 54 + i * 7
			var pr: float = _numeric(entry.get("value"), 0.0, "shop_pr")
			var denom: float = mhp if hp_shop else max(1.0, materials)
			var cost_frac: float = clamp(pr / denom, 0.0, 2.0)
			var elig: bool = weapon_offer_eligible(scont, entry) if (data is WeaponData) else true
			var buyable: bool = elig and cur >= pr
			var is_locked: bool = _bool_field(entry, "locked")
			var is_cursed: bool = _bool_field(data, "is_cursed")
			var surv: float = _encode_shop_state_gd(buyable, is_locked, is_cursed)
			var hp_d: float = -pr if hp_shop else 0.0
			var off_s := 0.0
			var def_s := 0.0
			var gp := 0.0
			var is_w := 0.0
			if data is WeaponData:
				is_w = 1.0
				var ws := str(data.get("weapon_id"))
				if ws == "weapon_ghost_scepter":
					gp = 1.0
					def_s = 0.80
				elif ws == "weapon_potato_thrower" or ws == "weapon_excalibur":
					gp = 0.75
					def_s = 0.25
				elif ws == "weapon_pruner":
					gp = 0.60
					def_s = 0.40
				elif owned_wpn_ids.has(str(data.get("my_id"))):
					gp = 0.45
				var wt: float = _numeric(data.get("tier"), 0.0, "shop_wt")
				off_s = clamp((wt + 1.0) * 0.25, 0.0, 1.0)
			else:
				var syn := _eval_item_synergy_gd(data, wave_i, spicy_cnt, garden_cnt)
				hp_d += float(syn["hp_d"])
				off_s = float(syn["off"])
				def_s = float(syn["def"])
				gp = _item_gp_gd(data, wave_i, spicy_cnt, garden_cnt, float(syn["def_raw"]))
			obs[ob + 0] = cost_frac
			obs[ob + 1] = surv
			obs[ob + 2] = clamp(hp_d * 0.05, -1.0, 1.0)
			obs[ob + 3] = off_s
			obs[ob + 4] = def_s
			obs[ob + 5] = gp
			obs[ob + 6] = is_w
		return {
			"obs": obs, "written": FAST_OBS_SIZE, "phase": phase, "errors": [],
			"counts": {"enemies_nodes": 0, "enemies_slots": 0, "projectiles": 0, "consumables": 0,
				"shop_active": 1, "offers_active": 0, "weapon_live": 0, "weapon_source": "run_data_inventory", "weapon_ok": 1},
			"notes": [], "unmapped": [], "unmapped_live": []
		}

	if phase == 2:
		if crate_open and c_item != null:
			var c_wave_i: int = int(wave)
			var c_spicy: int = int(RunData.get_nb_item("item_spicy_sauce".hash(), 0)) if has_p else 0
			var c_garden: int = int(RunData.get_nb_item("item_garden".hash(), 0)) if has_p else 0
			var csyn := _eval_item_synergy_gd(c_item, c_wave_i, c_spicy, c_garden)
			var base_val: int = int(_numeric(c_item.get("value"), 10.0, "crate_val"))
			var rec_gold: float = float(ItemService.get_recycling_value(RunData.current_wave, base_val, 0, false))
			obs[54] = 0.0
			obs[55] = 1.0
			obs[56] = clamp(float(csyn["hp_d"]) * 0.05, -1.0, 1.0)
			obs[57] = float(csyn["off"])
			obs[58] = float(csyn["def"])
			obs[59] = _item_gp_gd(c_item, c_wave_i, c_spicy, c_garden, float(csyn["def_raw"]))
			obs[60] = min(max(1.0, rec_gold) * 0.01, 2.0)
		else:
			var loffers := _live_level_up_offers(scene)
			for i in range(min(4, loffers.size())):
				var lo = loffers[i]
				if not bool(lo["visible"]) or lo["data"] == null:
					continue
				var udata = lo["data"]
				var ob2: int = 54 + i * 7
				var usyn := _eval_item_synergy_gd(udata)
				var utier: int = int(_numeric(udata.get("tier"), 0.0, "utier")) + 1
				var dom_key := ""
				var dom_val := 0.0
				var ueffs = udata.get("effects")
				if typeof(ueffs) == TYPE_ARRAY:
					for ef in ueffs:
						if ef != null:
							var rv: float = _numeric(ef.get("value"), 0.0, "ueff")
							if abs(rv) > abs(dom_val):
								dom_val = rv
								dom_key = str(ef.get("key"))
				var st_id: int = upgrade_stat_id(dom_key) if dom_key != "" else -1
				obs[ob2 + 0] = float(utier) * 0.25
				obs[ob2 + 1] = 1.0
				obs[ob2 + 2] = clamp(float(usyn["hp_d"]) * 0.05, -1.0, 1.0)
				obs[ob2 + 3] = float(usyn["off"])
				obs[ob2 + 4] = float(usyn["def"])
				obs[ob2 + 5] = float(st_id + 1) * 0.05 if st_id >= 0 and st_id < 19 else 0.0
				obs[ob2 + 6] = 0.0
		return {
			"obs": obs, "written": FAST_OBS_SIZE, "phase": phase, "errors": [],
			"counts": {"enemies_nodes": 0, "enemies_slots": 0, "projectiles": 0, "consumables": 0,
				"shop_active": 0, "offers_active": 1, "weapon_live": 1, "weapon_source": "arena_weapon_nodes", "weapon_ok": 1},
			"notes": [], "unmapped": [], "unmapped_live": []
		}

	# Phase 0: Combat ([82..91] Arena Vectors + [92..191] 5x5x4 Clamped Border Pixel Grid)
	var grid_off := 92
	var half_w: float = 0.5 * float(FAST_GRID_N) * FAST_GRID_CELL
	var inv_cell: float = 1.0 / FAST_GRID_CELL
	var plane: int = FAST_GRID_N * FAST_GRID_N

	var sp_node = scene.get_node_or_null("EntitySpawner") if scene != null else null
	var enemies := _observation_enemies(scene, sp_node)

	var e_best = null
	var e_best_dx := 0.0
	var e_best_dy := 0.0
	var e_d2 := 1e30
	var any_boss := 0.0
	var live_en_count := 0
	for e in enemies:
		var cs = e.get("current_stats")
		if cs != null and _numeric(cs.get("health"), 1.0, "ehp") <= 0.0:
			continue
		var edx: float = e.global_position.x - px
		var edy: float = e.global_position.y - py
		if not (_finite(edx) and _finite(edy)):
			continue
		live_en_count += 1
		var is_big: bool = (e is Boss) or _bool_field(e, "is_elite")
		if is_big:
			any_boss = 1.0
		var d2: float = edx * edx + edy * edy
		if d2 < e_d2:
			e_d2 = d2
			e_best = e
			e_best_dx = edx
			e_best_dy = edy
		var rx: int = int(floor((edx + half_w) * inv_cell))
		var ry: int = int(floor((edy + half_w) * inv_cell))
		var in_g: bool = rx >= 0 and rx < FAST_GRID_N and ry >= 0 and ry < FAST_GRID_N
		var gx: int = 0 if rx < 0 else (FAST_GRID_N - 1 if rx >= FAST_GRID_N else rx)
		var gy: int = 0 if ry < 0 else (FAST_GRID_N - 1 if ry >= FAST_GRID_N else ry)
		var ew: float = (0.75 if is_big else 0.25) if in_g else 0.10
		obs[grid_off + gy * FAST_GRID_N + gx] += ew

	var neutrals = sp_node.get("neutrals") if sp_node != null and is_instance_valid(sp_node) else null
	if typeof(neutrals) == TYPE_ARRAY:
		for tr in neutrals:
			if tr == null or not is_instance_valid(tr) or _bool_field(tr, "dead"):
				continue
			var tdx: float = tr.global_position.x - px
			var tdy: float = tr.global_position.y - py
			var rx_t: int = int(floor((tdx + half_w) * inv_cell))
			var ry_t: int = int(floor((tdy + half_w) * inv_cell))
			var in_gt: bool = rx_t >= 0 and rx_t < FAST_GRID_N and ry_t >= 0 and ry_t < FAST_GRID_N
			var gx_t: int = 0 if rx_t < 0 else (FAST_GRID_N - 1 if rx_t >= FAST_GRID_N else rx_t)
			var gy_t: int = 0 if ry_t < 0 else (FAST_GRID_N - 1 if ry_t >= FAST_GRID_N else ry_t)
			obs[grid_off + 3 * plane + gy_t * FAST_GRID_N + gx_t] += 0.5 if in_gt else 0.15

	var n_proj := 0
	var p_cont := _container(scene, "EnemyProjectiles")
	if p_cont != null:
		for p in p_cont.get_children():
			if not (p is Projectile) or not is_instance_valid(p):
				continue
			n_proj += 1
			var pfn := str(p.filename).to_lower()
			var is_slash: bool = pfn.find("slash") >= 0
			var is_tele: bool = is_slash or (pfn.find("pillar") >= 0)
			var pdx: float = p.global_position.x - px
			var pdy: float = p.global_position.y - py
			var rx_p: int = int(floor((pdx + half_w) * inv_cell))
			var ry_p: int = int(floor((pdy + half_w) * inv_cell))
			if rx_p >= 0 and rx_p < FAST_GRID_N and ry_p >= 0 and ry_p < FAST_GRID_N:
				obs[grid_off + 1 * plane + ry_p * FAST_GRID_N + rx_p] += (0.65 if is_tele else 0.30)
				if is_slash:
					if rx_p > 0:
						obs[grid_off + 1 * plane + ry_p * FAST_GRID_N + (rx_p - 1)] += 0.30
					if rx_p + 1 < FAST_GRID_N:
						obs[grid_off + 1 * plane + ry_p * FAST_GRID_N + (rx_p + 1)] += 0.30
			elif pdx * pdx + pdy * pdy < 450.0 * 450.0:
				var gx_p: int = 0 if rx_p < 0 else (FAST_GRID_N - 1 if rx_p >= FAST_GRID_N else rx_p)
				var gy_p: int = 0 if ry_p < 0 else (FAST_GRID_N - 1 if ry_p >= FAST_GRID_N else ry_p)
				obs[grid_off + 1 * plane + gy_p * FAST_GRID_N + gx_p] += (0.25 if is_tele else 0.10)

	var births_box = scene.get("_births_container") if scene != null else null
	if births_box != null and is_instance_valid(births_box):
		for child in births_box.get_children():
			if child == null or not is_instance_valid(child) or not child.visible:
				continue
			var bdx: float = child.global_position.x - px
			var bdy: float = child.global_position.y - py
			var rx_b: int = int(floor((bdx + half_w) * inv_cell))
			var ry_b: int = int(floor((bdy + half_w) * inv_cell))
			if rx_b >= 0 and rx_b < FAST_GRID_N and ry_b >= 0 and ry_b < FAST_GRID_N:
				var rem: float = _numeric(child.get("_current_time_before_spawn"), 30.0, "birth_rem")
				var tot: float = _numeric(child.get("time_before_spawn"), 60.0, "birth_tot")
				if tot <= 0.0:
					tot = 60.0
				obs[grid_off + 2 * plane + ry_b * FAST_GRID_N + rx_b] += clamp(1.0 - rem / tot, 0.1, 1.0)

	var m_best_dx := 0.0
	var m_best_dy := 0.0
	var m_d2 := 1e30
	var floor_gold := 0.0
	var golds = scene.get("_active_golds") if scene != null else null
	if typeof(golds) == TYPE_ARRAY:
		for gold in golds:
			if gold == null or not is_instance_valid(gold):
				continue
			var gval: float = _numeric(gold.get("value"), 1.0, "gold_val")
			floor_gold += gval
			var gdx: float = gold.global_position.x - px
			var gdy: float = gold.global_position.y - py
			var gd2: float = gdx * gdx + gdy * gdy
			if gd2 < m_d2:
				m_d2 = gd2
				m_best_dx = gdx / 1024.0
				m_best_dy = gdy / 768.0
			var rx_m: int = int(floor((gdx + half_w) * inv_cell))
			var ry_m: int = int(floor((gdy + half_w) * inv_cell))
			var in_gm: bool = rx_m >= 0 and rx_m < FAST_GRID_N and ry_m >= 0 and ry_m < FAST_GRID_N
			var gx_m: int = 0 if rx_m < 0 else (FAST_GRID_N - 1 if rx_m >= FAST_GRID_N else rx_m)
			var gy_m: int = 0 if ry_m < 0 else (FAST_GRID_N - 1 if ry_m >= FAST_GRID_N else ry_m)
			obs[grid_off + 3 * plane + gy_m * FAST_GRID_N + gx_m] += gval * (0.15 if in_gm else 0.04)

	var c_best_dx := 0.0
	var c_best_dy := 0.0
	var c_d2 := 1e30
	var n_cons := 0
	var c_cont := _container(scene, "Consumables")
	if c_cont != null:
		for c in c_cont.get_children():
			if not (c is Consumable) or not is_instance_valid(c):
				continue
			n_cons += 1
			var cdx: float = c.global_position.x - px
			var cdy: float = c.global_position.y - py
			var cd2: float = cdx * cdx + cdy * cdy
			if cd2 < c_d2:
				c_d2 = cd2
				c_best_dx = cdx / arena_w
				c_best_dy = cdy / arena_h
			var rx_c: int = int(floor((cdx + half_w) * inv_cell))
			var ry_c: int = int(floor((cdy + half_w) * inv_cell))
			var in_gc: bool = rx_c >= 0 and rx_c < FAST_GRID_N and ry_c >= 0 and ry_c < FAST_GRID_N
			var gx_c: int = 0 if rx_c < 0 else (FAST_GRID_N - 1 if rx_c >= FAST_GRID_N else rx_c)
			var gy_c: int = 0 if ry_c < 0 else (FAST_GRID_N - 1 if ry_c >= FAST_GRID_N else ry_c)
			obs[grid_off + 3 * plane + gy_c * FAST_GRID_N + gx_c] += 1.0 if in_gc else 0.35

	obs[82] = float(live_en_count) * 0.01
	obs[83] = any_boss
	obs[84] = m_best_dx
	obs[85] = m_best_dy
	obs[86] = min(floor_gold * 0.01, 2.0)
	obs[87] = c_best_dx
	obs[88] = c_best_dy
	if e_best != null:
		obs[89] = clamp(e_best_dx / 512.0, -2.0, 2.0)
		obs[90] = clamp(e_best_dy / 512.0, -2.0, 2.0)
		var espd: float = _stat(e_best.current_stats, "speed", "enemy.speed")
		var bspd: float = _numeric(e_best.get("bonus_speed"), 0.0, "enemy.bonus_speed")
		var is_chg: bool = _bool_field(e_best, "_move_locked")
		var is_lt: bool = _bool_field(e_best, "is_loot")
		var cspd: float = (espd + bspd if bspd > 0.0 else espd * 2.2) if is_chg else (-espd if is_lt else max(0.0, espd + bspd))
		obs[91] = clamp(cspd / 800.0, -2.0, 2.0)

	var grid_mid: float = 0.5 * float(FAST_GRID_N - 1)
	for gy in range(FAST_GRID_N):
		var wy: float = py + (float(gy) - grid_mid) * FAST_GRID_CELL
		for gx in range(FAST_GRID_N):
			var wx: float = px + (float(gx) - grid_mid) * FAST_GRID_CELL
			var cell: int = gy * FAST_GRID_N + gx
			if wx < 0.0 or wx > arena_w or wy < 0.0 or wy > arena_h:
				obs[grid_off + 3 * plane + cell] = -1.0
			else:
				obs[grid_off + 3 * plane + cell] = clamp(obs[grid_off + 3 * plane + cell], -1.0, 1.0)
			for ch in range(3):
				var gv: float = obs[grid_off + ch * plane + cell]
				if gv > 1.0:
					obs[grid_off + ch * plane + cell] = 1.0

	for ci in range(FAST_OBS_SIZE):
		var cv: float = obs[ci]
		if cv > 16.0:
			obs[ci] = 16.0
		elif cv < -16.0:
			obs[ci] = -16.0

	return {
		"obs": obs, "written": FAST_OBS_SIZE, "phase": phase, "errors": [],
		"counts": {"enemies_nodes": live_en_count, "enemies_slots": min(6, live_en_count),
			"projectiles": n_proj, "consumables": n_cons,
			"shop_active": 0, "offers_active": 0, "weapon_live": 1, "weapon_source": "arena_weapon_nodes", "weapon_ok": 1},
		"notes": [], "unmapped": [], "unmapped_live": []
	}


# Appends the 181-float engineered brotato_fast observation tail ([203..383], total 384 % 64 == 0):
#   [203..230] Demon shop semantics + item/weapon synergy (4 slots x 7 = 28)
#   [231..234] Demon economy summary (4)
#   [235..249] Complete player build stats + crate synergy + live Tardigrade charges (15)
#   [250..259] Top-4 enemy lunge velocities + boss/elite alive + player iframe fraction (10)
#   [260..283] 8-octant far-field radar (8 x 3 = 24)
#   [284..383] 5x5x4 foveated dodge grid (112 px/cell centered on player = 100)
func _append_fast_ext(obs: PoolRealArray, start_b: int, scene, player, phase: int,
		px: float, py: float, max_hp: float, materials: float,
		enemies: Array, projectiles: Array, consumables: Array,
		live_offers: Array) -> Dictionary:
	var b := start_b
	var mhp := max_hp if max_hp > 1.0 else 1.0
	var hp_shop := false
	var cur := materials
	if RunData.players_data.size() > 0:
		if RunData.get_player_effect_bool(Keys.hp_shop_hash, 0):
			hp_shop = true
			cur = float(int(_numeric(Utils.get_stat(Keys.stat_max_hp_hash, 0), 0.0, "hp_shop max_hp")))
			if cur < 0.0:
				cur = 0.0

	var owned_wpn_ids := {}
	if RunData.players_data.size() > 0:
		var p_wpns = RunData.get_player_weapons(0)
		if typeof(p_wpns) == TYPE_ARRAY:
			for w in p_wpns:
				if w != null:
					var wid := str(w.get("my_id"))
					owned_wpn_ids[wid] = true

	# ---- [203..230] BT_OBS_DEMON_SHOP (4 * 7 = 28) ----
	for i in range(4):
		var entry = live_offers[i] if (phase == 1 and i < live_offers.size()) else null
		if entry == null or not is_instance_valid(entry):
			b += 7
			continue
		var data = entry.get("item_data")
		if data == null:
			b += 7
			continue
		var price := _numeric(entry.get("value"), 0.0, "fast shop price")
		var denom := mhp if hp_shop else max(1.0, materials)
		var hp_frac := clamp(price / denom, 0.0, 2.0)
		var survives := 1.0 if (cur - price >= 2.0) else 0.0
		var is_guide := 0.0
		var is_pivot := 0.0
		var hp_delta := -price if hp_shop else 0.0
		var off_syn := 0.0
		var def_syn := 0.0
		if data is WeaponData:
			var wstem := str(data.get("weapon_id"))
			if FAST_DEMON_PIVOT_WEAPONS.has(wstem):
				is_pivot = 1.0
			elif owned_wpn_ids.has(str(data.get("my_id"))):
				is_pivot = 0.5
			var wtier := _numeric(data.get("tier"), 0.0, "fast wpn tier")
			off_syn = clamp((wtier + 1.0) * 0.25, 0.0, 1.0)
			if wstem == "weapon_ghost_scepter" or wstem == "weapon_pruner":
				def_syn = 0.5
		else:
			var iid := str(data.get("my_id"))
			if GUIDE_ITEM_IDS.has(iid):
				is_guide = 1.0
			var syn := _eval_item_synergy_gd(data)
			hp_delta += float(syn["hp_d"])
			off_syn = float(syn["off"])
			def_syn = float(syn["def"])
			if is_guide == 0.0 and def_syn > 0.15:
				is_guide = 0.5
		obs[b] = hp_frac
		b += 1
		obs[b] = survives
		b += 1
		obs[b] = is_guide
		b += 1
		obs[b] = is_pivot
		b += 1
		obs[b] = clamp(hp_delta / 20.0, -1.0, 1.0)
		b += 1
		obs[b] = off_syn
		b += 1
		obs[b] = def_syn
		b += 1

	# ---- [231..234] BT_OBS_DEMON_ECON (4) ----
	var proj_hp := floor((materials * 0.5) / 13.0)
	var golds = scene.get("_active_golds") if (phase == 0 and scene != null) else null
	var m_best_dx := 0.0
	var m_best_dy := 0.0
	var m_best_d2 := 1e30
	var floor_gold := 0.0
	if typeof(golds) == TYPE_ARRAY:
		for gold in golds:
			if gold == null or not is_instance_valid(gold):
				continue
			var gval := _numeric(gold.get("value"), 1.0, "gold value")
			floor_gold += gval
			var gdx: float = gold.global_position.x - px
			var gdy: float = gold.global_position.y - py
			var gd2 := gdx * gdx + gdy * gdy
			if gd2 < m_best_d2:
				m_best_d2 = gd2
				m_best_dx = gdx / 1024.0
				m_best_dy = gdy / 768.0
	obs[b] = min(proj_hp / 10.0, 5.0)
	b += 1
	obs[b] = m_best_dx
	b += 1
	obs[b] = m_best_dy
	b += 1
	obs[b] = min(floor_gold / 100.0, 2.0)
	b += 1

	# ---- [235..249] BT_OBS_BUILD_STATS (15) ----
	var has_p: bool = RunData.players_data.size() > 0
	var st_spd := _numeric(Utils.get_stat("stat_speed".hash(), 0), 0.0, "stat_speed") if has_p else 0.0
	var st_dod := _numeric(Utils.get_stat("stat_dodge".hash(), 0), 0.0, "stat_dodge") if has_p else 0.0
	var st_dmg := _numeric(Utils.get_stat("stat_percent_damage".hash(), 0), 0.0, "stat_percent_damage") if has_p else 0.0
	var st_mel := _numeric(Utils.get_stat("stat_melee_damage".hash(), 0), 0.0, "stat_melee_damage") if has_p else 0.0
	var st_rng := _numeric(Utils.get_stat("stat_ranged_damage".hash(), 0), 0.0, "stat_ranged_damage") if has_p else 0.0
	var st_crt := _numeric(Utils.get_stat("stat_crit_chance".hash(), 0), 0.0, "stat_crit_chance") if has_p else 0.0
	var st_asp := _numeric(Utils.get_stat("stat_attack_speed".hash(), 0), 0.0, "stat_attack_speed") if has_p else 0.0
	var st_eng := _numeric(Utils.get_stat("stat_engineering".hash(), 0), 0.0, "stat_engineering") if has_p else 0.0
	var st_lfs := _numeric(Utils.get_stat("stat_lifesteal".hash(), 0), 0.0, "stat_lifesteal") if has_p else 0.0
	var st_ran := _numeric(Utils.get_stat("stat_range".hash(), 0), 0.0, "stat_range") if has_p else 0.0
	var ef_prc := _numeric(RunData.get_player_effect("piercing".hash(), 0), 0.0, "piercing") if has_p else 0.0
	var ef_exp := _numeric(RunData.get_player_effect("explosion_damage".hash(), 0), 0.0, "explosion_damage") if has_p else 0.0
	var ef_pkr := _numeric(RunData.get_player_effect("pickup_range".hash(), 0), 0.0, "pickup_range") if has_p else 0.0
	var crate_syn := 0.0
	if phase == 2 and scene != null:
		var u_ui = scene.get("_upgrades_ui")
		if u_ui != null and is_instance_valid(u_ui) and u_ui.has_method("_get_player_container"):
			var c_cont = u_ui._get_player_container(0)
			if _crate_container_offers(c_cont):
				var c_item = c_cont.get("_item_data")
				if c_item != null:
					var cs := _eval_item_synergy_gd(c_item)
					var g_b := 0.6 if GUIDE_ITEM_IDS.has(str(c_item.get("my_id"))) else 0.0
					crate_syn = clamp(g_b + 0.5 * (float(cs["off"]) + float(cs["def"])), -1.5, 1.5)
	var tardi := _numeric(RunData.get_player_effect("hit_protection".hash(), 0), 0.0, "hit_protection") if has_p else 0.0
	if phase == 0 and player != null and is_instance_valid(player):
		var hp_live = player.get("_hit_protection")
		if typeof(hp_live) == TYPE_INT or typeof(hp_live) == TYPE_REAL:
			tardi = float(hp_live)
	obs[b] = clamp(st_spd * 0.01, -1.0, 2.0); b += 1
	obs[b] = clamp(st_dod / 60.0, 0.0, 1.0); b += 1
	obs[b] = clamp(st_dmg * 0.01, -1.0, 4.0); b += 1
	obs[b] = clamp(st_mel * 0.02, -1.0, 4.0); b += 1
	obs[b] = clamp(st_rng * 0.02, -1.0, 4.0); b += 1
	obs[b] = clamp(st_crt * 0.01, -0.5, 1.5); b += 1
	obs[b] = clamp(st_asp * 0.01, -1.0, 4.0); b += 1
	obs[b] = clamp(st_eng * 0.02, -1.0, 3.0); b += 1
	obs[b] = clamp(st_lfs * 0.02, 0.0, 2.0); b += 1
	obs[b] = clamp(st_ran / 300.0, -1.0, 3.0); b += 1
	obs[b] = clamp(ef_prc * 0.2, 0.0, 2.0); b += 1
	obs[b] = clamp(ef_exp * 0.01, 0.0, 3.0); b += 1
	obs[b] = clamp(ef_pkr * 0.01, 0.0, 3.0); b += 1
	obs[b] = crate_syn; b += 1
	obs[b] = min(max(0.0, tardi) * 0.25, 1.0); b += 1

	# Shop / interwave leaves combat tail [250..383] at zero
	if phase != 0:
		return {"obs": obs, "b": FAST_OBS_SIZE}

	# ---- [250..259] BT_OBS_THREATS (10) + [260..283] RADAR (24) + [284..383] GRID (5x5x4 = 100) ----
	var top_d2 := [1e30, 1e30, 1e30, 1e30]
	var top_en := [null, null, null, null]
	var any_boss := 0.0
	var radar_off := b + 10
	var grid_off := radar_off + 24
	var half_w := 0.5 * float(FAST_GRID_N) * FAST_GRID_CELL
	var inv_cell := 1.0 / FAST_GRID_CELL
	var plane := FAST_GRID_N * FAST_GRID_N

	for e in enemies:
		if e == null or not is_instance_valid(e) or _bool_field(e, "dead"):
			continue
		var cs = e.get("current_stats")
		if cs != null and _numeric(cs.get("health"), 1.0, "fast enemy hp") <= 0.0:
			continue
		var edx: float = e.global_position.x - px
		var edy: float = e.global_position.y - py
		if not (_finite(edx) and _finite(edy)):
			continue
		var is_big := (e is Boss) or _bool_field(e, "is_elite")
		if is_big:
			any_boss = 1.0
		var d2 := edx * edx + edy * edy
		if d2 < top_d2[3]:
			var ins := 3
			while ins > 0 and d2 < top_d2[ins - 1]:
				top_d2[ins] = top_d2[ins - 1]
				top_en[ins] = top_en[ins - 1]
				ins -= 1
			top_d2[ins] = d2
			top_en[ins] = e
		var gx := int(floor((edx + half_w) * inv_cell))
		var gy := int(floor((edy + half_w) * inv_cell))
		if gx >= 0 and gx < FAST_GRID_N and gy >= 0 and gy < FAST_GRID_N:
			var ew := 0.75 if is_big else 0.25
			obs[grid_off + gy * FAST_GRID_N + gx] += ew
		else:
			var oct := int(floor((atan2(edy, edx) + PI) * (4.0 / PI))) & 7
			obs[radar_off + oct * 3 + 0] += 0.1

	for k in range(4):
		var te = top_en[k]
		if te != null:
			var espd := _stat(te.current_stats, "speed", "enemy.speed")
			var bspd := _numeric(te.get("bonus_speed"), 0.0, "enemy.bonus_speed")
			var tot_spd := max(0.0, espd + bspd)
			if _bool_field(te, "_move_locked") and bspd <= 0.0:
				tot_spd = espd * 2.2
			var vx := 0.0
			var vy := 0.0
			var cmov = te.get("_current_movement")
			if typeof(cmov) == TYPE_VECTOR2 and cmov.length_squared() > 1e-4:
				var dir: Vector2 = cmov.normalized()
				vx = dir.x * tot_spd
				vy = dir.y * tot_spd
			else:
				var to_p := Vector2(px - float(te.global_position.x), py - float(te.global_position.y))
				if to_p.length_squared() > 1e-4:
					to_p = to_p.normalized()
				vx = to_p.x * tot_spd
				vy = to_p.y * tot_spd
			obs[b] = clamp(vx / 800.0, -2.0, 2.0); b += 1
			obs[b] = clamp(vy / 800.0, -2.0, 2.0); b += 1
		else:
			b += 2
	obs[b] = any_boss; b += 1
	var ifr_frac := 0.0
	if player != null and is_instance_valid(player):
		var itmr = player.get("_invincibility_timer")
		if itmr != null and is_instance_valid(itmr) and not itmr.is_stopped() and itmr.time_left > 0.0:
			ifr_frac = clamp(float(itmr.time_left) * 2.5, 0.0, 1.0)
	obs[b] = ifr_frac; b += 1

	var spawner = scene.get_node_or_null("EntitySpawner") if scene != null else null
	var neutrals = spawner.get("neutrals") if spawner != null and is_instance_valid(spawner) else null
	if typeof(neutrals) == TYPE_ARRAY:
		for tr in neutrals:
			if tr == null or not is_instance_valid(tr) or _bool_field(tr, "dead"):
				continue
			var tdx: float = tr.global_position.x - px
			var tdy: float = tr.global_position.y - py
			var gx := int(floor((tdx + half_w) * inv_cell))
			var gy := int(floor((tdy + half_w) * inv_cell))
			if gx >= 0 and gx < FAST_GRID_N and gy >= 0 and gy < FAST_GRID_N:
				obs[grid_off + 3 * plane + gy * FAST_GRID_N + gx] += 0.5
			else:
				var oct := int(floor((atan2(tdy, tdx) + PI) * (4.0 / PI))) & 7
				obs[radar_off + oct * 3 + 2] += 0.2

	for p in projectiles:
		if p == null or not is_instance_valid(p):
			continue
		var pdx: float = p.global_position.x - px
		var pdy: float = p.global_position.y - py
		var gx := int(floor((pdx + half_w) * inv_cell))
		var gy := int(floor((pdy + half_w) * inv_cell))
		if gx >= 0 and gx < FAST_GRID_N and gy >= 0 and gy < FAST_GRID_N:
			obs[grid_off + 1 * plane + gy * FAST_GRID_N + gx] += 0.25

	var births_box = scene.get("_births_container") if scene != null else null
	if births_box != null and is_instance_valid(births_box):
		for child in births_box.get_children():
			if child == null or not is_instance_valid(child) or not child.visible:
				continue
			var bdx: float = child.global_position.x - px
			var bdy: float = child.global_position.y - py
			var gx := int(floor((bdx + half_w) * inv_cell))
			var gy := int(floor((bdy + half_w) * inv_cell))
			if gx >= 0 and gx < FAST_GRID_N and gy >= 0 and gy < FAST_GRID_N:
				var rem := _numeric(child.get("_current_time_before_spawn"), 30.0, "birth timer")
				var tot := _numeric(child.get("time_before_spawn"), 60.0, "birth total")
				if tot <= 0.0:
					tot = 60.0
				var urg := clamp(1.0 - rem / tot, 0.1, 1.0)
				obs[grid_off + 2 * plane + gy * FAST_GRID_N + gx] += urg

	if typeof(golds) == TYPE_ARRAY:
		for gold in golds:
			if gold == null or not is_instance_valid(gold):
				continue
			var gval := _numeric(gold.get("value"), 1.0, "gold value")
			var gdx: float = gold.global_position.x - px
			var gdy: float = gold.global_position.y - py
			var gx := int(floor((gdx + half_w) * inv_cell))
			var gy := int(floor((gdy + half_w) * inv_cell))
			if gx >= 0 and gx < FAST_GRID_N and gy >= 0 and gy < FAST_GRID_N:
				obs[grid_off + 3 * plane + gy * FAST_GRID_N + gx] += gval * 0.15
			else:
				var oct := int(floor((atan2(gdy, gdx) + PI) * (4.0 / PI))) & 7
				obs[radar_off + oct * 3 + 1] += gval * 0.04

	for c in consumables:
		if c == null or not is_instance_valid(c):
			continue
		var cdx: float = c.global_position.x - px
		var cdy: float = c.global_position.y - py
		var gx := int(floor((cdx + half_w) * inv_cell))
		var gy := int(floor((cdy + half_w) * inv_cell))
		if gx >= 0 and gx < FAST_GRID_N and gy >= 0 and gy < FAST_GRID_N:
			obs[grid_off + 3 * plane + gy * FAST_GRID_N + gx] += 1.0
		else:
			var oct := int(floor((atan2(cdy, cdx) + PI) * (4.0 / PI))) & 7
			obs[radar_off + oct * 3 + 2] += 0.35

	var grid_mid := 0.5 * float(FAST_GRID_N - 1)
	for gy in range(FAST_GRID_N):
		var wy := py + (float(gy) - grid_mid) * FAST_GRID_CELL
		for gx in range(FAST_GRID_N):
			var wx := px + (float(gx) - grid_mid) * FAST_GRID_CELL
			var cell := gy * FAST_GRID_N + gx
			if wx < 0.0 or wx > arena_w or wy < 0.0 or wy > arena_h:
				obs[grid_off + 3 * plane + cell] = -1.0
			else:
				obs[grid_off + 3 * plane + cell] = clamp(obs[grid_off + 3 * plane + cell], -1.0, 1.0)
			for ch in range(3):
				var v: float = obs[grid_off + ch * plane + cell]
				if v > 1.0:
					obs[grid_off + ch * plane + cell] = 1.0
	for i in range(24):
		if obs[radar_off + i] > 1.0:
			obs[radar_off + i] = 1.0

	return {"obs": obs, "b": FAST_OBS_SIZE}


func report() -> Dictionary:
	return {
		"obs_size": active_obs_size(),
		"arena": {"w": arena_w, "h": arena_h},
		"scale": {
			"arena_w": arena_w,
			"arena_h": arena_h,
			"max_enemies": max_enemies,
			"enemy_count_denominator": ENEMY_COUNT_DENOMINATOR,
			"waves": waves,
			"source": "brotato_obs_tables.json core_revision.obs_constants" if not core_revision.empty() else "compiled defaults"
		},
		"core_revision": core_revision,
		"slots": {"enemies": SLOTS, "projectiles": PROJ_SLOTS},
		"tables_loaded": not tables.empty(),
		"table_error": table_error,
		"stat_contract": {
			"count": stat_names.size(),
			"names": stat_names.duplicate(),
			"keys": stat_ids.keys()
		},
		"upgrade_pool_rows": pool_values.size(),
		"unpooled_resources": unpooled.size(),
		"weapon_contract": {
			"count": n_weapons,
			"slots": WEAPON_SLOTS,
			"fields": WEAPON_FIELDS,
			"ids": weapons.duplicate()
		},
		"character_contract": {
			"count": n_characters,
			"ids": characters.duplicate()
		},
		"blocks": {
			"player": [0, 10],
			"items": [11, 26],
			"upgrades": [27, 34],
			"enemies": [35, 64],
			"wave": [65, 67],
			"projectiles": [68, 76],
			"consumable": [77, 78],
			"weapons": [79, 126],
			"offers": [127, 138],
			"profile": [139, 140],
			"shop_action": [141, 160]
		},
		"notes": notes.duplicate(),
		"unmapped_ids": unmapped.duplicate(),
		"unmapped_live_last": unmapped_live.duplicate(),
		"inactive_shop_slot_index": INACTIVE_SHOP_SLOT,
		"inactive_offer_slot_index": INACTIVE_OFFER_SLOT,
		"divergences": [
			"enemy ordering follows scene-tree (spawn) order, not the core SoA index order; equidistant ties may pick a different enemy",
			"shop/level-up slots read live only in those phases; during combat they carry the core's own empty-slot encoding (BT_ITEMS[0] / BT_UPGRADES[0])",
			"the weapon block is live in every phase: the arena Weapon nodes during combat/level-up and RunData.get_player_weapons(0) (WeaponService-resolved stats, cooldown 0.0) in the shop, so a buy/recycle/combine is visible in the next row",
			"the shop-action block [141..160] reads live only in the shop phase; elsewhere every field is the core-empty encoding 0.0. Weapon eligibility uses the game's own container._can_weapon_be_bought, which additionally checks lock_current_weapons; the core's bt_wshop_can_buy omits it, but no Bull/Knight/Demon effect produces lock_current_weapons, so the two agree on every reachable profile"
		]
	}
