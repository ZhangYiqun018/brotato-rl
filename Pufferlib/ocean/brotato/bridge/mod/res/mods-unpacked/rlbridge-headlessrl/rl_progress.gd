extends Reference
# Progression actions: shop (phase 1) and level-up (phase 2), driven through the
# game's own handlers so the run advances through waves instead of stalling.
#
# Verified entry points (decompiled retail sources):
#   shop  base_shop.gd:577  buy_item(item_data: ItemData, player_index)
#         base_shop.gd:602  buy_weapon(item_data: WeaponData, player_index)
#         base_shop.gd:400  _on_RerollButton_pressed(player_index)   (action 4)
#         base_shop.gd:298  _on_GoButton_pressed(player_index)       (action 8: next wave)
#         base_shop.gd:273  get_player_shop_items(player_index)      -> the live offer list
#         base_shop.gd:707  _on_item_discard_button_pressed(weapon, player_index)  -> recycle (9..14)
#         base_shop.gd:622  _on_item_combine_button_pressed(weapon, player_index)  -> combine (15..20)
#   level-up ui/menus/ingame/upgrades_ui_player_container.gd:203
#         _on_choose_button_pressed(upgrade)  -> emits choose_button_pressed
#         -> UpgradesUI._on_choose_button_pressed(upgrade_data, player_index)
#         -> emits upgrade_selected -> Main.on_upgrade_selected -> RunData.apply_item_effects
#         offers are ui/menus/upgrades/upgrade_ui.gd's public `upgrade_data` on each
#         visible choice (container._get_upgrade_uis()).
#
#   shop  shop_item.gd:243            change_lock_status(bool)              (21..24 lock/unlock offer)
#         shop_items_container.gd:250  on_shop_item_ban_button_pressed(item) (25..28 ban offer;
#                                      shop_item.ban_item() pushes banned_items, token -= 1, then
#                                      base_shop.gd:844 on_shop_item_banned removes the offer)
#   level-up upgrades_ui_player_container.gd:303 _on_RerollButton_pressed()  (level-up 4 reroll)
#         ...:216 / :222               _on_TakeButton_pressed / _on_DiscardButton_pressed (crate 29/30)
#                                      -> main.gd:1145 RunData.add_item / main.gd:1148 RunData.add_gold
#
# The action ids are the core's (brotato_state.h BT_ACTIONS, v4 = 31): combat 0-8
# are directions, shop 0-3 buy that slot / 4 reroll / 8 skip / 9-14 recycle /
# 15-20 combine / 21-24 lock / 25-28 ban, level-up 0-3 choose that offer / 4 reroll
# the offers, crate 29 take / 30 recycle.  Nothing is applied twice: each call is
# guarded by a post-condition check that also decides `action_applied`.

var notes := []
var shop_actions_done := 0
var shop_action_budget := 0
var shop_actions_used := 0
var shop_lock_toggle_cap := 0
var _lock_toggles := [0, 0, 0, 0]
var _locked_slots := []
var shop_budget_hits := 0
var shop_rerolls := 0
var shop_skips := 0
var shop_buys := 0
var shop_buys_opt1 := 0
var shop_dismantles := 0
var shop_mechanizes := 0
var shop_recycles := 0
var shop_combines := 0
var shop_locks := 0
var shop_bans := 0
var shop_steals := 0
var level_ups_chosen := 0
var level_up_rerolls := 0
var crate_takes := 0
var crate_takes_opt1 := 0
var crate_recycles := 0
var failures := 0
var last_error := ""
var clean_actions := false
var action_count := 56


func _note(message: String) -> void:
	if not notes.has(message):
		notes.push_back(message)


func _fail(code: String) -> Dictionary:
	failures += 1
	last_error = code
	return {"ok": false, "error": code}


# ---------------------------------------------------------------------------
# Shop
# ---------------------------------------------------------------------------

# The live offer list.  base_shop stores entries as [data, ...] pairs; some
# call sites treat an entry as an object with .active/.locked, so accept both
# shapes and report anything unexpected instead of guessing.
func shop_offers(shop) -> Array:
	var offers := []
	if shop == null or not shop.has_method("get_player_shop_items"):
		_note("shop scene has no get_player_shop_items(); offers unavailable")
		return offers
	var raw = shop.get_player_shop_items(0)
	if typeof(raw) != TYPE_ARRAY:
		_note("shop offers are not an array (%s)" % str(typeof(raw)))
		return offers
	for entry in raw:
		if typeof(entry) == TYPE_ARRAY:
			offers.push_back(entry[0] if entry.size() > 0 else null)
		elif entry != null and entry.get("data") != null:
			offers.push_back(entry.get("data"))
		elif entry != null and entry.get("item") != null:
			offers.push_back(entry.get("item"))
		else:
			offers.push_back(null)
	return offers


func _weapons_sig() -> String:
	var weapons = RunData.get_player_weapons(0)
	if typeof(weapons) != TYPE_ARRAY:
		return ""
	var parts := []
	for w in weapons:
		if w == null:
			parts.push_back("null")
			continue
		var effs = w.get("effects")
		var en: int = effs.size() if typeof(effs) == TYPE_ARRAY else 0
		parts.push_back("%s:%s:%s:%s:%s:%d" % [
			str(w.get("my_id")),
			str(w.get("tier")),
			str(w.get("is_meca")),
			str(w.get("meca_rank")),
			str(w.get("meca_power")),
			en
		])
	return "|".join(parts)


func _buy_shop_slot(shop, slot_idx: int, meca_option: int = 0) -> Dictionary:
	var container = shop._get_shop_items_container(0)
	if container == null:
		return _fail("shop_container_missing")
	if typeof(container.get("_is_delay_active")) == TYPE_BOOL and bool(container.get("_is_delay_active")):
		return _fail("shop_buy_delay_active")
	var slots = container.get("_shop_items")
	if typeof(slots) != TYPE_ARRAY or slot_idx >= slots.size():
		return _fail("shop_slot_%d_empty" % slot_idx)
	var slot = slots[slot_idx]
	if slot == null or not slot.active or slot.item_data == null:
		return _fail("shop_slot_%d_empty" % slot_idx)
	if RunData.get_player_currency(0) < slot.value:
		return _fail("shop_slot_%d_insufficient_currency" % slot_idx)
	var data = slot.item_data
	if not (data is ItemData or data is WeaponData):
		return _fail("shop_slot_%d_unsupported_type" % slot_idx)
	var is_meca: bool = (data is WeaponData) and bool(data.get("is_meca"))
	if meca_option == 1 and not is_meca:
		return _fail("shop_slot_%d_not_meca" % slot_idx)
	if data is WeaponData:
		if container.has_method("_can_weapon_be_bought") and not bool(container.call("_can_weapon_be_bought", slot)):
			return _fail("shop_slot_%d_weapon_not_eligible" % slot_idx)
	if is_meca:
		if meca_option == 1:
			if slot.has_method("_on_EffectButton1_pressed"):
				slot._on_EffectButton1_pressed()
			else:
				slot.set("effect_choice_selected", 1)
		else:
			if slot.has_method("_on_EffectButton0_pressed"):
				slot._on_EffectButton0_pressed()
			else:
				slot.set("effect_choice_selected", 0)
	container.on_shop_item_buy_button_pressed(slot)
	if slot.active:
		return _fail("shop_slot_%d_purchase_not_applied" % slot_idx)
	_consume_offer(slot_idx)
	shop_buys += 1
	if meca_option == 1:
		shop_buys_opt1 += 1
	return {
		"ok": true,
		"kind": "buy_weapon" if data is WeaponData else "buy_item",
		"slot": slot_idx,
		"meca_option": meca_option
	}


func _dismantle_shop_slot(shop, slot_idx: int) -> Dictionary:
	var container = shop._get_shop_items_container(0)
	if container == null:
		return _fail("shop_container_missing")
	if typeof(container.get("_is_delay_active")) == TYPE_BOOL and bool(container.get("_is_delay_active")):
		return _fail("shop_buy_delay_active")
	var slots = container.get("_shop_items")
	if typeof(slots) != TYPE_ARRAY or slot_idx < 0 or slot_idx >= slots.size():
		return _fail("shop_slot_%d_empty" % slot_idx)
	var slot = slots[slot_idx]
	if slot == null or not slot.active or slot.item_data == null:
		return _fail("shop_slot_%d_empty" % slot_idx)
	var data = slot.item_data
	if not (data is WeaponData) or not bool(data.get("is_meca")):
		return _fail("shop_slot_%d_not_meca" % slot_idx)
	if not slot.has_method("get_dismantle_price"):
		return _fail("shop_dismantle_price_missing")
	var dprice: float = float(slot.get_dismantle_price())
	if float(RunData.get_player_currency(0)) < dprice:
		return _fail("shop_slot_%d_insufficient_currency" % slot_idx)
	if not container.has_method("on_shop_item_dismantle_button_pressed"):
		return _fail("shop_dismantle_handler_missing")
	var parts_before: int = int(RunData.get_player_meca_parts(0))
	container.on_shop_item_dismantle_button_pressed(slot)
	if slot.active or int(RunData.get_player_meca_parts(0)) <= parts_before:
		return _fail("shop_slot_%d_dismantle_not_applied" % slot_idx)
	_consume_offer(slot_idx)
	shop_dismantles += 1
	return {"ok": true, "kind": "dismantle", "slot": slot_idx}


func _mechanize_weapon_slot(shop, slot_idx: int, option: int) -> Dictionary:
	if not bool(ProgressData.is_evolution_active()):
		return _fail("shop_evolution_inactive")
	var weapons = RunData.get_player_weapons(0)
	if typeof(weapons) != TYPE_ARRAY or slot_idx < 0 or slot_idx >= weapons.size() or weapons[slot_idx] == null:
		return _fail("mechanize_slot_%d_empty" % slot_idx)
	var weapon_data = weapons[slot_idx]
	if not bool(ItemService.can_weapon_be_mechanized(weapon_data)):
		return _fail("mechanize_slot_%d_ineligible" % slot_idx)
	var cost: int = int(weapon_data.get("meca_rank")) + 1
	var parts_before: int = int(RunData.get_player_meca_parts(0))
	if parts_before < cost:
		return _fail("mechanize_slot_%d_insufficient_parts" % slot_idx)
	var item_popup = shop._get_item_popup(0) if shop.has_method("_get_item_popup") else null
	if item_popup == null or not is_instance_valid(item_popup):
		return _fail("shop_item_popup_missing")
	var el = null
	if shop.has_method("_get_gear_container") and shop.has_method("_get_weapon_element"):
		var gear = shop._get_gear_container(0)
		if gear != null and is_instance_valid(gear):
			var wcont = gear.get("weapons_container")
			if wcont != null and is_instance_valid(wcont):
				var elems = wcont.get("_elements")
				if elems != null and is_instance_valid(elems):
					el = shop._get_weapon_element(elems, weapon_data)
	if el != null and is_instance_valid(el) and item_popup.has_method("display_element") and item_popup.has_method("_on_UpgradeButton_pressed"):
		item_popup.display_element(el)
		item_popup._on_UpgradeButton_pressed()
		if option == 1 and item_popup.has_method("_on_EffectButton1_pressed"):
			item_popup._on_EffectButton1_pressed()
		elif item_popup.has_method("_on_EffectButton0_pressed"):
			item_popup._on_EffectButton0_pressed()
		else:
			return _fail("shop_item_popup_effect_handler_missing")
	else:
		item_popup.set("_item_data", weapon_data)
		var preview = item_popup._get_upgrade_preview() if item_popup.has_method("_get_upgrade_preview") else null
		if preview == null:
			return _fail("mechanize_slot_%d_preview_missing" % slot_idx)
		var upgraded = DLC2Data.change_effect_option_to_modular_effect(preview, option)
		if not shop.has_method("_on_item_meca_upgrade_selected"):
			return _fail("shop_mechanize_handler_missing")
		shop._on_item_meca_upgrade_selected(weapon_data, upgraded, 0)
	if int(RunData.get_player_meca_parts(0)) != parts_before - cost:
		return _fail("mechanize_slot_%d_not_applied" % slot_idx)
	shop_mechanizes += 1
	return {
		"ok": true,
		"kind": "mechanize",
		"slot": slot_idx,
		"option": option,
		"weapon": str(weapon_data.get("my_id"))
	}


func _steal_shop_slot(shop, slot_idx: int) -> Dictionary:
	var container = shop._get_shop_items_container(0)
	if container == null:
		return _fail("shop_container_missing")
	var steals_before := int(container.get("item_steals"))
	if steals_before <= 0:
		return _fail("shop_no_item_steals_remaining")
	var slots = container.get("_shop_items")
	if typeof(slots) != TYPE_ARRAY or slot_idx >= slots.size():
		return _fail("shop_slot_%d_empty" % slot_idx)
	var slot = slots[slot_idx]
	if slot == null or not slot.active or slot.item_data == null:
		return _fail("shop_slot_%d_empty" % slot_idx)
	var data = slot.item_data
	if not (data is ItemData or data is WeaponData):
		return _fail("shop_slot_%d_unsupported_type" % slot_idx)
	if data is WeaponData:
		if container.has_method("_can_weapon_be_bought") and not bool(container.call("_can_weapon_be_bought", slot)):
			return _fail("shop_slot_%d_weapon_not_eligible" % slot_idx)
		if bool(data.get("is_meca")) and int(slot.get("effect_choice_selected")) < 0:
			if slot.has_method("_on_EffectButton0_pressed"):
				slot._on_EffectButton0_pressed()
			else:
				slot.set("effect_choice_selected", 0)
	container.on_shop_item_steal_button_pressed(slot)
	if slot.active:
		return _fail("shop_slot_%d_steal_not_applied" % slot_idx)
	_consume_offer(slot_idx)
	shop_steals += 1
	return {"ok": true, "kind": "steal_weapon" if data is WeaponData else "steal_item", "slot": slot_idx}


func enter_shop(shop) -> void:
	shop_actions_used = 0
	_lock_toggles = [0, 0, 0, 0]
	_locked_slots.clear()
	if shop_lock_toggle_cap > 0:
		var slots = shop._get_shop_items_container(0)._shop_items
		for i in range(4):
			if slots[i].active and slots[i].locked:
				_locked_slots.append(i)


func _lock_cap_reached(slot: int) -> bool:
	return shop_lock_toggle_cap > 0 and _lock_toggles[slot] >= shop_lock_toggle_cap


func _consume_offer(slot: int) -> void:
	_lock_toggles[slot] = 0
	_locked_slots.erase(slot)


func _reroll_shop(shop) -> Dictionary:
	var before := int(shop._reroll_count[0])
	shop._on_RerollButton_pressed(0)
	if int(shop._reroll_count[0]) == before:
		return _fail("shop_reroll_not_applied")
	# base_shop.gd:455,532-540 按锁定顺序将保留商品放到前几个槽位。
	var carried := [0, 0, 0, 0]
	for i in range(_locked_slots.size()):
		carried[i] = _lock_toggles[_locked_slots[i]]
		_locked_slots[i] = i
	_lock_toggles = carried
	shop_rerolls += 1
	return {"ok": true, "kind": "reroll"}


func shop_budget_exhausted() -> bool:
	return shop_action_budget > 0 and shop_actions_used >= shop_action_budget


func policy_mask(phase: int, scene, policy, obs: PoolRealArray) -> PoolByteArray:
	if phase == 1 and shop_budget_exhausted():
		var skip := PoolByteArray()
		skip.resize(action_count)
		for i in range(action_count):
			skip[i] = 0
		skip[14 if clean_actions else 8] = 1
		return skip
	if clean_actions:
		return live_action_mask(phase, scene)
	var mask: PoolByteArray = policy.legal_mask_for(obs)
	if mask.empty():
		return mask
	if phase == 2:
		var container = scene._upgrades_ui._get_player_container(0)
		if container.is_showing_item():
			var item = container._item_data
			if item is WeaponData and not RunData.can_take_weapon(item, 0):
				mask[29] = 0
		else:
			mask[4] = int(container._reroll_button.visible and RunData.get_player_gold(0) >= container._reroll_price)
		return mask
	var slots = scene._get_shop_items_container(0)
	var locking_disabled = RunData.get_player_effect_bool(Keys.disable_item_locking_hash, 0)
	var weapons_locked = RunData.get_player_effect_bool(Keys.lock_current_weapons_hash, 0)
	if weapons_locked:
		for i in range(9, 21):
			mask[i] = 0
	if RunData.get_player_locked_shop_items(0).size() >= ItemService.NB_SHOP_ITEMS:
		mask[4] = 0
	for i in range(4):
		var slot = slots._shop_items[i]
		var active: bool = slot.active and slot.item_data != null
		if locking_disabled or not active or not slot.item_data.is_lockable or _lock_cap_reached(i):
			mask[21 + i] = 0
		if not active or not slot._ban_button.visible or RunData.players_data[0].banned_items.has(slot.item_data.my_id_hash):
			mask[25 + i] = 0
		if mask.size() > 52 + i:
			mask[52 + i] = int(active and slots.item_steals > 0 and (slot.item_data is ItemData or slots._can_weapon_be_bought(slot)))
	return mask


func shop_action(shop, action: int) -> Dictionary:
	if shop_budget_exhausted():
		shop_budget_hits += 1
		action = 14 if clean_actions else 8
	shop_actions_used += 1
	shop_actions_done += 1
	if shop == null:
		return _fail("shop_scene_missing")
	if clean_actions:
		if action >= 9 and action <= 12:
			return _buy_shop_slot(shop, action - 9)
		if action == 13:
			return _reroll_shop(shop)
		if action == 14:
			shop._on_GoButton_pressed(0)
			shop_skips += 1
			return {"ok": true, "kind": "skip"}
		if action >= 15 and action <= 20:
			if RunData.get_player_effect_bool(Keys.lock_current_weapons_hash, 0):
				return _fail("weapons_locked_by_knot")
			var wslot: int = action - 15
			var cweapons: Array = RunData.get_player_weapons(0)
			if cweapons.size() < 2 or wslot >= cweapons.size() or cweapons[wslot] == null:
				return _fail("recycle_slot_%d_empty" % wslot)
			var wdata = cweapons[wslot]
			var count_before: int = cweapons.size()
			if wdata.get("upgrades_into") != null and shop.has_method("_on_item_combine_button_pressed"):
				var dups := 0
				for weapon in cweapons:
					if weapon != null and ItemService.is_same_weapon(weapon, wdata):
						dups += 1
				if dups >= 2:
					shop._on_item_combine_button_pressed(wdata, 0)
					if RunData.get_player_weapons(0).size() == count_before - 1:
						shop_combines += 1
						return {"ok": true, "kind": "combine", "slot": wslot,
							"weapon": str(wdata.get("my_id"))}
			if not shop.has_method("_on_item_discard_button_pressed"):
				return _fail("shop_recycle_handler_missing")
			shop._on_item_discard_button_pressed(wdata, 0)
			if RunData.get_player_weapons(0).size() != count_before - 1:
				return _fail("shop_recycle_not_applied")
			shop_recycles += 1
			return {"ok": true, "kind": "recycle", "slot": wslot,
				"weapon": str(wdata.get("my_id"))}
		if action >= 21 and action <= 24:
			return _shop_ban_offer(shop, action - 21)
		if action >= 31 and action <= 34:
			return _shop_lock_toggle(shop, action - 31)
		return _fail("unsupported_shop_action_%d" % action)
	if action >= 0 and action <= 3:
		return _buy_shop_slot(shop, action)
	if action == 4:
		return _reroll_shop(shop)
	if action == 8:
		shop._on_GoButton_pressed(0)
		shop_skips += 1
		return {"ok": true, "kind": "skip"}
	# Recycle owned weapon slot (action-9) through base_shop.gd
	# _on_item_discard_button_pressed(weapon_data, player_index): the game's own
	# handler removes the weapon, adds the recycling value and reloads the shop.
	if action >= 9 and action <= 14:
		var recycle_slot := action - 9
		var weapons = RunData.get_player_weapons(0)
		if recycle_slot >= weapons.size() or weapons[recycle_slot] == null:
			return _fail("recycle_slot_%d_empty" % recycle_slot)
		if not shop.has_method("_on_item_discard_button_pressed"):
			return _fail("shop_recycle_handler_missing")
		var recycle_weapon = weapons[recycle_slot]
		shop._on_item_discard_button_pressed(recycle_weapon, 0)
		shop_recycles += 1
		return {"ok": true, "kind": "recycle", "slot": recycle_slot,
			"weapon": str(recycle_weapon.get("my_id"))}
	# Combine owned weapon slot (action-15) through base_shop.gd
	# _on_item_combine_button_pressed(weapon_data, player_index) ->
	# _combine_weapon: it removes this weapon plus a same-id duplicate and adds the
	# upgraded weapon (2 removed, 1 added).  Guard the source preconditions (an
	# upgrades_into target and a duplicate must exist) so the game's own method is
	# never called on a weapon it cannot combine.
	if action >= 15 and action <= 20:
		var combine_slot := action - 15
		var cweapons = RunData.get_player_weapons(0)
		if combine_slot >= cweapons.size() or cweapons[combine_slot] == null:
			return _fail("combine_slot_%d_empty" % combine_slot)
		var combine_weapon = cweapons[combine_slot]
		if combine_weapon.get("upgrades_into") == null:
			return _fail("combine_slot_%d_no_upgrade_target" % combine_slot)
		if not RunData.can_combine(combine_weapon, 0):
			return _fail("combine_slot_%d_ineligible" % combine_slot)
		if not shop.has_method("_on_item_combine_button_pressed"):
			return _fail("shop_combine_handler_missing")
		shop._on_item_combine_button_pressed(combine_weapon, 0)
		shop_combines += 1
		return {"ok": true, "kind": "combine", "slot": combine_slot,
			"weapon": str(combine_weapon.get("my_id"))}
	if action >= 21 and action <= 24:
		return _shop_lock_toggle(shop, action - 21)
	if action >= 25 and action <= 28:
		return _shop_ban_offer(shop, action - 25)
	if action >= 31 and action <= 34:
		return _buy_shop_slot(shop, action - 31, 1)
	if action >= 35 and action <= 38:
		return _dismantle_shop_slot(shop, action - 35)
	if action >= 39 and action <= 50:
		return _mechanize_weapon_slot(shop, int((action - 39) / 2), (action - 39) % 2)
	if action >= 52 and action <= 55:
		return _steal_shop_slot(shop, action - 52)
	return _fail("unsupported_shop_action_%d" % action)


# Post-condition verification: a buy must move gold (or consume the slot), a
# reroll must change the offer list, a skip must leave the shop scene.
func verify_shop(shop, kind: String, before: Dictionary, scene_name: String) -> Dictionary:
	var scont = shop._get_shop_items_container(0) if (shop != null and shop.has_method("_get_shop_items_container")) else null
	var now := {
		"gold": RunData.get_player_gold(0),
		"currency": RunData.get_player_currency(0),
		"offers": str(shop_offers(shop)) if shop != null else "",
		"scene": scene_name,
		"weapon_count": RunData.get_player_weapons(0).size(),
		"weapon_sig": _weapons_sig(),
		"meca_parts": int(RunData.get_player_meca_parts(0)),
		# The lock/ban rules below read these; they must be present on BOTH sides
		# of the comparison (shop_snapshot() already carries them for `before`).
		"ban_tokens": ban_tokens(),
		"banned_count": RunData.players_data[0].banned_items.size(),
		"locked_count": RunData.locked_shop_items[0].size(),
		"item_steals": int(scont.get("item_steals")) if scont != null else 0
	}
	var applied := 0
	var error := ""
	match kind:
		"buy_item", "buy_weapon":
			if now["gold"] != before["gold"] or now["currency"] != before.get("currency", now["currency"]) or now["offers"] != before["offers"]:
				applied = 1
			else:
				error = "currency unchanged (%s -> %s)" % [str(before.get("currency")), str(now["currency"])]
		"steal_item", "steal_weapon":
			var steals_before := int(before.get("item_steals", -1))
			if steals_before > 0 and int(now["item_steals"]) == steals_before - 1:
				applied = 1
			elif now["offers"] != before["offers"]:
				applied = 1
			else:
				error = "item_steals unchanged (%s -> %s)" % [str(before.get("item_steals")), str(now["item_steals"])]
		"reroll":
			if now["offers"] != before["offers"]:
				applied = 1
			else:
				error = "offer list unchanged by reroll"
		"skip":
			# base_shop.gd _on_GoButton_pressed() runs the go handler and asks the
			# tree for a scene change, which Godot defers to the frame boundary --
			# so at verification time the scene is still Shop and comparing scene
			# names would always report a false negative.  The handler having run
			# without error IS the registration; the next row's `scene` field
			# (Main) confirms the switch that followed.
			applied = 1
		"lock", "unlock":
			# change_lock_status flips ShopItem.locked and mirrors the change into
			# RunData.locked_shop_items(player_index) (shop_item.gd:243-252).
			if int(now["locked_count"]) != int(before.get("locked_count", now["locked_count"])):
				applied = 1
			else:
				error = "locked-item count unchanged (%s -> %s)" % [
					str(before.get("locked_count")), str(now["locked_count"])]
		"ban":
			# shop_item.ban_item() spends exactly one token and records the item id.
			var tokens_before = int(before.get("ban_tokens", -1))
			if tokens_before < 0:
				error = "no ban-token snapshot before ban"
			elif int(now["ban_tokens"]) == tokens_before - 1:
				applied = 1
			else:
				error = "ban did not spend a token (%d -> %d)" % [tokens_before, int(now["ban_tokens"])]
		"recycle", "combine":
			# Both the game's recycle (1 removed, +value) and combine (2 removed,
			# 1 upgraded added) drop the owned weapon count by exactly one; a locked
			# or uncombinable weapon leaves it unchanged, so applied stays 0.
			var before_count := int(before.get("weapon_count", -1))
			if before_count < 0:
				error = "no weapon-count snapshot before %s" % kind
			elif int(now["weapon_count"]) == before_count - 1:
				applied = 1
			else:
				error = "weapon count did not drop by 1 for %s (%d -> %d)" % [
					kind, before_count, int(now["weapon_count"])]
		"dismantle":
			var parts_before := int(before.get("meca_parts", -1))
			if parts_before >= 0 and int(now["meca_parts"]) > parts_before:
				applied = 1
			else:
				error = "meca_parts did not increase on dismantle (%s -> %s)" % [
					str(before.get("meca_parts")), str(now["meca_parts"])]
		"mechanize":
			var mparts_before := int(before.get("meca_parts", -1))
			if mparts_before >= 0 and int(now["meca_parts"]) < mparts_before and str(now["weapon_sig"]) != str(before.get("weapon_sig", "")):
				applied = 1
			else:
				error = "mechanize did not spend meca_parts and upgrade weapon (%s -> %s)" % [
					str(before.get("meca_parts")), str(now["meca_parts"])]
		_:
			error = "no verification rule for %s" % kind
	return {"applied": applied, "error": error, "after": now}


# Shop 21..24: toggle the lock on the offer in slot `slot`.  The game's own
# input path (base_shop.gd:230-231) guards on the locking-disabled effect and on
# `item_data.is_lockable`, so this driver does the same before calling the
# ShopItem handler, and verifies the RunData locked list actually moved.
func _shop_lock_toggle(shop, slot: int) -> Dictionary:
	var container = shop._get_shop_items_container(0) if shop.has_method("_get_shop_items_container") else null
	if container == null:
		return _fail("shop_container_missing")
	var slots = container.get("_shop_items")
	if typeof(slots) != TYPE_ARRAY or slot >= slots.size():
		return _fail("shop_slot_%d_empty" % slot)
	var item = slots[slot]
	if item == null or not item.active or item.item_data == null:
		return _fail("shop_slot_%d_empty" % slot)
	if RunData.get_player_effect_bool(Keys.disable_item_locking_hash, 0):
		return _fail("shop_lock_disabled_by_effect")
	if not bool(item.item_data.get("is_lockable")):
		return _fail("shop_slot_%d_not_lockable" % slot)
	if _lock_cap_reached(slot):
		return _fail("shop_slot_%d_lock_cap_reached" % slot)
	var was_locked = bool(item.locked)
	item.change_lock_status(not was_locked)
	if bool(item.locked) == was_locked:
		return _fail("shop_slot_%d_lock_not_applied" % slot)
	if shop_lock_toggle_cap > 0:
		_lock_toggles[slot] += 1
		if was_locked:
			_locked_slots.erase(slot)
		else:
			_locked_slots.append(slot)
	shop_locks += 1
	return {"ok": true, "kind": "unlock" if was_locked else "lock", "slot": slot}


# Shop 25..28: ban the offer in slot `slot` through the shop container's own ban
# handler (the one its ban button calls).  Weapons cannot be banned (base_shop's
# own condition at :240), the ban needs a remaining token, and a ban also pays
# the recycling value: main.gd:1158 owns that path for the crate UI, while the
# shop path (base_shop.gd:844) removes the offer from the shop list.
func _shop_ban_offer(shop, slot: int) -> Dictionary:
	var container = shop._get_shop_items_container(0) if shop.has_method("_get_shop_items_container") else null
	if container == null:
		return _fail("shop_container_missing")
	if not RunData.is_ban_active_in_current_run():
		return _fail("shop_ban_inactive_in_this_run")
	var slots = container.get("_shop_items")
	if typeof(slots) != TYPE_ARRAY or slot >= slots.size():
		return _fail("shop_slot_%d_empty" % slot)
	var item = slots[slot]
	if item == null or not item.active or item.item_data == null:
		return _fail("shop_slot_%d_empty" % slot)
	if item.item_data is WeaponData:
		return _fail("shop_slot_%d_ban_weapon_unsupported" % slot)
	if not item._ban_button.visible:
		return _fail("shop_slot_%d_ban_hidden" % slot)
	if ban_tokens() <= 0:
		return _fail("shop_ban_no_tokens")
	if RunData.players_data[0].banned_items.has(item.item_data.my_id_hash):
		return _fail("shop_slot_%d_already_banned" % slot)
	var tokens_before = ban_tokens()
	container.on_shop_item_ban_button_pressed(item)
	if ban_tokens() != tokens_before - 1:
		return _fail("shop_slot_%d_ban_not_applied" % slot)
	_consume_offer(slot)
	shop_bans += 1
	return {"ok": true, "kind": "ban", "slot": slot}


func shop_snapshot(shop, scene_name: String) -> Dictionary:
	var scont = shop._get_shop_items_container(0) if (shop != null and shop.has_method("_get_shop_items_container")) else null
	return {
		"gold": RunData.get_player_gold(0),
		"currency": RunData.get_player_currency(0),
		"offers": str(shop_offers(shop)) if shop != null else "",
		"scene": scene_name,
		"weapon_count": RunData.get_player_weapons(0).size(),
		"weapon_sig": _weapons_sig(),
		"meca_parts": int(RunData.get_player_meca_parts(0)),
		"ban_tokens": ban_tokens(),
		"banned_count": RunData.players_data[0].banned_items.size(),
		"locked_count": RunData.locked_shop_items[0].size(),
		"item_steals": int(scont.get("item_steals")) if scont != null else 0
	}


# The player's remaining ban tokens (run_data.gd:19 BAN_MAX_TOKEN, :560 reset).
func ban_tokens() -> int:
	return int(RunData.players_data[0].remaining_ban_token)


# ---------------------------------------------------------------------------
# Level-up (arena's UpgradesUI)
# ---------------------------------------------------------------------------

func level_up_offers(ui) -> Array:
	var offers := []
	if ui == null or not ui.has_method("_get_player_container"):
		_note("UpgradesUI has no _get_player_container(); offers unavailable")
		return offers
	var container = ui._get_player_container(0)
	if container == null or not container.has_method("_get_upgrade_uis"):
		_note("level-up container has no _get_upgrade_uis(); offers unavailable")
		return offers
	for node in container._get_upgrade_uis():
		if node == null:
			continue
		if not node.visible:
			offers.push_back(null)
			continue
		var data = node.get("upgrade_data")
		offers.push_back(data)
	return offers


func level_up_action(ui, action: int) -> Dictionary:
	if ui == null:
		return _fail("upgrades_ui_missing")
	var container = ui._get_player_container(0)
	if container != null and container._button_pressed:
		return _fail("level_up_button_delay_active")
	if clean_actions:
		if action == 13:
			return _level_up_reroll(container)
		if action == 29 or action == 30:
			return _crate_action(container, action)
		var slot_idx: int = action - 25
		if slot_idx < 0 or slot_idx > 3:
			return _fail("unsupported_level_up_action_%d" % action)
		var clean_offers := level_up_offers(ui)
		if slot_idx >= clean_offers.size() or clean_offers[slot_idx] == null:
			return _fail("level_up_offer_%d_unavailable" % slot_idx)
		container._on_choose_button_pressed(clean_offers[slot_idx])
		level_ups_chosen += 1
		return {"ok": true, "kind": "level_up", "offer": slot_idx}
	if action == 4:
		return _level_up_reroll(container)
	if action == 29 or action == 30 or action == 51:
		return _crate_action(container, action)
	if action < 0 or action > 3:
		return _fail("unsupported_level_up_action_%d" % action)
	var offers := level_up_offers(ui)
	if action >= offers.size() or offers[action] == null:
		return _fail("level_up_offer_%d_unavailable" % action)
	container._on_choose_button_pressed(offers[action])
	level_ups_chosen += 1
	return {"ok": true, "kind": "level_up", "offer": action}


# Level-up 4: the UI's own reroll button (upgrades_ui_player_container.gd:303):
# it debits the reroll price and re-rolls the four offers.  The handler itself
# refuses when the price is unaffordable, so a rejected reroll keeps that reason.
func _level_up_reroll(container) -> Dictionary:
	if container == null or not container.has_method("_on_RerollButton_pressed"):
		return _fail("level_up_reroll_handler_missing")
	if container.is_showing_item() or not container._reroll_button.visible:
		return _fail("level_up_reroll_hidden")
	var gold_before = RunData.get_player_gold(0)
	var price = container._reroll_price
	if gold_before < price:
		return _fail("level_up_reroll_insufficient_gold")
	var count_before = container._reroll_count
	container._on_RerollButton_pressed()
	if container._reroll_count != count_before + 1 or RunData.get_player_gold(0) != gold_before - price:
		return _fail("level_up_reroll_not_applied")
	level_up_rerolls += 1
	return {"ok": true, "kind": "level_up_reroll"}


# Crate offers (29 take / 30 recycle / 51 meca weapon take option 1): show_item()
# swaps the container from the four upgrade choices to one crate item, so the
# action is only valid while that item container is visible and _item_data /
# _consumable_data are set.
func _crate_action(container, action: int) -> Dictionary:
	if container == null:
		return _fail("level_up_container_missing")
	if typeof(container.get("_button_pressed")) == TYPE_BOOL and bool(container.get("_button_pressed")):
		return _fail("crate_button_delay_active")
	var items_container = container.get("_items_container")
	var data = container.get("_item_data")
	var consumable = container.get("_consumable_data")
	if items_container == null or not items_container.visible or data == null or consumable == null:
		return _fail("crate_offer_not_open")
	# The game's own take/discard handlers emit upgrade_selected with the
	# container's player_index, and Main.on_upgrade_selected (main.gdc:1137) indexes
	# it: a crate container whose player_index was never set raises
	# "Invalid get index 'player_index' (on base: 'Nil')" inside the game.  Require a
	# valid index instead of driving the game into that error.
	var owner_index = container.get("player_index")
	if owner_index == null or int(owner_index) < 0:
		return _fail("crate_player_index_unset")
	if action == 29 or action == 51:
		if not container.has_method("_on_TakeButton_pressed"):
			return _fail("crate_take_handler_missing")
		var is_wpn: bool = data is WeaponData
		var is_meca: bool = is_wpn and bool(data.get("is_meca"))
		if action == 51 and not is_meca:
			return _fail("crate_not_meca_weapon")
		if is_wpn and not bool(RunData.can_take_weapon(data, 0)):
			return _fail("crate_weapon_cannot_take")
		if is_meca:
			if action == 51:
				if container.has_method("_on_MecaEffectButton1_pressed"):
					container._on_MecaEffectButton1_pressed()
				else:
					container.set("_meca_effect_choice_selected", 1)
			else:
				if container.has_method("_on_MecaEffectButton0_pressed"):
					container._on_MecaEffectButton0_pressed()
				else:
					container.set("_meca_effect_choice_selected", 0)
		var items_before: int = int(RunData.get_player_items(0).size())
		var weapons_before: String = _weapons_sig()
		container._on_TakeButton_pressed()
		if is_wpn:
			if _weapons_sig() == weapons_before:
				return _fail("crate_weapon_take_not_applied")
		elif int(RunData.get_player_items(0).size()) != items_before + 1:
			return _fail("crate_take_not_applied")
		crate_takes += 1
		if action == 51:
			crate_takes_opt1 += 1
		return {"ok": true, "kind": "crate_take_opt1" if action == 51 else "crate_take"}
	if not container.has_method("_on_DiscardButton_pressed"):
		return _fail("crate_recycle_handler_missing")
	var gold_before = RunData.get_player_gold(0)
	var parts_before: int = int(RunData.get_player_meca_parts(0))
	container._on_DiscardButton_pressed()
	if RunData.get_player_gold(0) <= gold_before and int(RunData.get_player_meca_parts(0)) <= parts_before:
		return _fail("crate_recycle_not_applied")
	crate_recycles += 1
	return {"ok": true, "kind": "crate_recycle"}


# A chosen upgrade must reduce the pending list for player 0 or change a stat.
func verify_level_up(ui, before: Dictionary, kind: String = "") -> Dictionary:
	var now := level_up_snapshot(ui)
	var pending := int(now["pending"])
	var applied := 0
	var error := ""
	if kind == "level_up_reroll":
		if now["reroll_count"] == before["reroll_count"] + 1 and now["gold"] == before["gold"] - before["reroll_price"] and now["offers"] != before["offers"]:
			applied = 1
		else:
			error = "reroll count, price or candidates mismatch"
	elif kind == "crate_take" or kind == "crate_take_opt1":
		if int(now["item_count"]) == int(before.get("item_count", now["item_count"])) + 1 or str(now["weapon_sig"]) != str(before.get("weapon_sig", "")):
			applied = 1
		else:
			error = "owned item/weapon state did not change on %s" % kind
	elif kind == "crate_recycle":
		if (now["gold"] > int(before.get("gold", now["gold"])) - 1 and now["gold"] != before.get("gold", now["gold"])) or int(now["meca_parts"]) > int(before.get("meca_parts", now["meca_parts"])):
			applied = 1
		else:
			error = "gold and meca_parts did not increase on crate recycle"
	elif before.has("pending") and before["pending"] >= 0 and pending >= 0:
		if pending < before["pending"]:
			applied = 1
		else:
			error = "pending upgrades did not decrease (%s -> %s)" % [str(before["pending"]), str(pending)]
	elif now["level"] != before.get("level", now["level"]) or now["max_hp"] != before.get("max_hp", now["max_hp"]):
		applied = 1
	else:
		error = "no observable state change after choosing an upgrade"
	return {"applied": applied, "error": error, "after": now}


func level_up_snapshot(ui) -> Dictionary:
	var container = ui._get_player_container(0)
	var offers := []
	for data in level_up_offers(ui):
		offers.append([data.upgrade_id, data.tier] if data != null else null)
	var pending := -1
	if ui != null and ui.get("_upgrades_to_process") != null:
		var lists = ui.get("_upgrades_to_process")
		if typeof(lists) == TYPE_ARRAY and lists.size() > 0 and typeof(lists[0]) == TYPE_ARRAY:
			pending = lists[0].size()
	return {
		"max_hp": RunData.get_player_max_health(0),
		"level": RunData.get_player_level(0),
		"pending": pending,
		"gold": RunData.get_player_gold(0),
		"item_count": RunData.get_player_items(0).size(),
		"weapon_sig": _weapons_sig(),
		"meca_parts": int(RunData.get_player_meca_parts(0)),
		"offers": offers,
		"reroll_count": container._reroll_count,
		"reroll_price": container._reroll_price
	}


# Deterministic progression fallback, used when the action source is script or
# when the policy's action is not valid for the phase.
func scripted_shop_action(step_index: int, reroll_budget: int, rerolls_done: int) -> int:
	if clean_actions:
		if rerolls_done < reroll_budget:
			return 13
		return 14
	if rerolls_done < reroll_budget:
		return 4
	return 8


func scripted_level_up_action(_step_index: int) -> int:
	return 25 if clean_actions else 0


func live_action_mask(phase: int, scene) -> PoolByteArray:
	var n_act: int = max(31, action_count)
	var mask := PoolByteArray()
	mask.resize(n_act)
	for i in range(n_act):
		mask[i] = 0
	if phase == 0:
		for i in range(9):
			mask[i] = 1
		return mask
	if phase == 2:
		var ui = scene.get("_upgrades_ui") if scene != null and is_instance_valid(scene) else null
		var container = ui._get_player_container(0) if ui != null and is_instance_valid(ui) and ui.has_method("_get_player_container") else null
		if container != null:
			var icont = container.get("_items_container")
			if icont != null and is_instance_valid(icont) and icont.visible and container.get("_item_data") != null:
				mask[29] = 1
				mask[30] = 1
				return mask
		var offers := level_up_offers(ui)
		var present_n := 0
		for i in range(min(4, offers.size())):
			if offers[i] != null:
				mask[25 + i] = 1
				present_n += 1
		if present_n == 0:
			mask[25] = 1
		if container != null and present_n > 1:
			var btn_busy: bool = typeof(container.get("_button_pressed")) == TYPE_BOOL and bool(container.get("_button_pressed"))
			var rr_btn = container.get("_reroll_button")
			if not btn_busy and rr_btn != null and is_instance_valid(rr_btn) and rr_btn.visible:
				var rr_p: float = float(container.get("_reroll_price")) if container.get("_reroll_price") != null else 0.0
				var pgold: float = float(RunData.get_player_gold(0))
				if pgold >= rr_p:
					mask[13] = 1
		return mask
	# Phase 1: Shop (actions 9..24)
	mask[14] = 1
	if scene == null or not is_instance_valid(scene):
		return mask
	var scont = scene._get_shop_items_container(0) if scene.has_method("_get_shop_items_container") else null
	var cur: float = float(RunData.get_player_currency(0))
	var ban_ok: bool = bool(RunData.is_ban_mode_active) and bool(RunData.is_ban_active_in_current_run()) and ban_tokens() > 0
	var lock_disabled: bool = bool(RunData.get_player_effect_bool(Keys.disable_item_locking_hash, 0))
	if scont != null and is_instance_valid(scont):
		var delay_on: bool = bool(scont.get("_is_delay_active")) if typeof(scont.get("_is_delay_active")) == TYPE_BOOL else false
		var slots = scont.get("_shop_items")
		if typeof(slots) == TYPE_ARRAY:
			for i in range(min(4, slots.size())):
				var sitem = slots[i]
				if sitem == null or not sitem.active or sitem.item_data == null:
					continue
				var sdata = sitem.item_data
				var sprice: float = float(sitem.value)
				if not delay_on and cur >= sprice:
					if sdata is WeaponData:
						if scont.has_method("_can_weapon_be_bought") and bool(scont.call("_can_weapon_be_bought", sitem)):
							mask[9 + i] = 1
					elif sdata is ItemData:
						mask[9 + i] = 1
				if ban_ok and sitem._ban_button.visible and (sdata is ItemData) and not RunData.players_data[0].banned_items.has(sdata.my_id_hash):
					mask[21 + i] = 1
				if n_act >= 35 and not lock_disabled and not bool(sitem.locked) and bool(sdata.get("is_lockable")) and not _lock_cap_reached(i):
					mask[31 + i] = 1
	var free_rr := false
	var frees = scene.get("_free_rerolls")
	if typeof(frees) == TYPE_ARRAY and frees.size() >= 1 and int(frees[0]) > 0:
		free_rr = true
	var bonus = scene.get("_has_bonus_free_reroll")
	if typeof(bonus) == TYPE_ARRAY and bonus.size() >= 1 and bool(bonus[0]):
		free_rr = true
	var prices = scene.get("_reroll_price")
	var rr_cost: float = float(prices[0]) if (typeof(prices) == TYPE_ARRAY and prices.size() >= 1) else 999999.0
	if free_rr or float(RunData.get_player_gold(0)) >= rr_cost:
		mask[13] = 1
	var wpns: Array = RunData.get_player_weapons(0)
	var w_locked: bool = bool(RunData.get_player_effect_bool(Keys.lock_current_weapons_hash, 0))
	var cur_wave: int = int(RunData.current_wave)
	if wpns.size() >= 2 and not w_locked:
		for w in range(min(6, wpns.size())):
			if wpns[w] != null:
				var wdata = wpns[w]
				var wstem := str(wdata.get("weapon_id"))
				if cur_wave < 25 and wstem == "weapon_ghost_scepter":
					var can_comb := false
					if wpns.size() >= 6 and wdata.get("upgrades_into") != null:
						var dups := 0
						for ow in wpns:
							if ow != null and ItemService.is_same_weapon(ow, wdata):
								dups += 1
						can_comb = (dups >= 2)
					if can_comb:
						mask[15 + w] = 1
				else:
					mask[15 + w] = 1
	return mask


func report() -> Dictionary:
	return {
		"shop_actions": shop_actions_done,
		"shop_action_budget": shop_action_budget,
		"shop_lock_toggle_cap": shop_lock_toggle_cap,
		"shop_actions_used": shop_actions_used,
		"shop_budget_hits": shop_budget_hits,
		"shop_buys": shop_buys,
		"shop_buys_opt1": shop_buys_opt1,
		"shop_dismantles": shop_dismantles,
		"shop_mechanizes": shop_mechanizes,
		"shop_recycles": shop_recycles,
		"shop_combines": shop_combines,
		"shop_rerolls": shop_rerolls,
		"shop_skips": shop_skips,
		"shop_locks": shop_locks,
		"shop_bans": shop_bans,
		"shop_steals": shop_steals,
		"level_ups_chosen": level_ups_chosen,
		"level_up_rerolls": level_up_rerolls,
		"crate_takes": crate_takes,
		"crate_takes_opt1": crate_takes_opt1,
		"crate_recycles": crate_recycles,
		"failures": failures,
		"last_error": last_error,
		"notes": notes.duplicate()
	}
