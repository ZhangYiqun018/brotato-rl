extends Reference
# BrotatoPolicy — loads a portable policy artifact (see export_policy.py) and
# runs the exact forward pass of the trained PufferLib network:
#
#   encoder  : linear,  out = x @ W_enc^T          (src/algo.cu:575-584, puf_mm
#              src/algo.cu:137-146)
#   MinGRU   : per layer                            (mingru_gate src/algo.cu:218-244)
#              combined = x @ W^T -> [hidden, gate, proj]
#              gate_sig   = sigmoid_f(gate)
#              hidden_tilde = hidden >= 0 ? hidden + 0.5 : sigmoid_f(hidden)
#              mingru_out = lerp_f(state, hidden_tilde, gate_sig)
#              proj_sig   = sigmoid_f(proj)
#              out        = proj_sig * mingru_out + (1 - proj_sig) * x
#              next_state = mingru_out
#   decoder  : linear,  out = x @ W_dec^T;  first `actions` columns are logits,
#              the last column is the scalar value (src/pufferl.cu:702)
#
# Activation functions match the trainer helpers exactly (src/algo.cu:207/212):
#   sigmoid_f(x): z = exp(-abs(x)); x >= 0 ? 1/(1+z) : z/(1+z)
#   lerp_f(a,b,w): diff=b-a; abs(w) < 0.5 ? a + w*diff : b - diff*(1-w)
#
# Action mask (optional): the environment supplies a per-action legality vector
# (`Agent.action_mask`, src/pufferenv.h:29) that is NOT part of the observation.
# Masked-off logits are replaced by MASKED_LOGIT (-1e4, `load_logit_masked`
# src/algo.cu:1364-1371 — the same value the trainer feeds its softmax) before
# the argmax, so a masked action can never be selected. An empty mask means
# every action is legal.
#
# Recurrent state is kept per layer in the same layer-major order as the
# trainer (`state[layer * hidden + h]`, src/algo.cu:740-746).  Call reset()
# when an episode ends.
#
# No silent fallbacks: a missing/invalid artifact, a wrong observation length,
# a wrong mask length, or a non-finite observation is reported as an error and
# never replaced with zeros.
#
# Clean cutover: an artifact that does not declare its observation_schema, or
# whose declared schema width disagrees with its layout, is rejected outright -
# a padded or resized encoder is never accepted. The schema width and action
# count are the live core's (see the artifact's observation_schema); an artifact
# built at an older schema is refused by the bridge's obs-length check.

const SUPPORTED_FORMAT := "pufferlib-brotato-policy"
const SUPPORTED_VERSION := 1
# src/algo.cu:1364-1371: masked logits are -1e4, not -inf, before the softmax.
const MASKED_LOGIT := -1e4

var obs_size := 0
var hidden := 0
var layers := 0
var actions := 0
var continuous := false
var loaded := false
var load_error := ""
var metadata := {}

var _enc := PoolRealArray()      # [hidden * obs_size] (linear encoder)
var _use_brotato_emb := false
var _proj_w := PoolRealArray()   # [hidden * packed_dim] (brotato_emb)
var _char_emb := PoolRealArray()
var _wpn_emb := PoolRealArray()
var _item_emb := PoolRealArray()
var _enemy_emb := PoolRealArray()
var _cont_map := PoolIntArray()
var _emb_dim := 0
var _char_rows := 0
var _wpn_rows := 0
var _item_rows := 0
var _enemy_rows := 0
var _wpn_base := 0
var _wpn_stride := 0
var _weapon_slots := 0
var _shop_base := 0
var _shop_stride := 0
var _shop_slots := 0
var _char_idx := 0
var _crate_kind := 0
var _crate_id := 0
var _hi_base := 0
var _hi_count := 0
var _hi_wpn_base := 0
var _hi_shop_base := 0
var _hi_crate_idx := 0
var _enkind_base := 0
var _enkind_count := 0
var _id_hi_shift := 0
var _shop_item_kind := 0
var _shop_weapon_kind := 0
var _cont_dim := 0
var _packed_raw := 0
var _packed_dim := 0
var _dec := PoolRealArray()      # [(actions + 1) * hidden]
var _mingru := []                # Array of PoolRealArray, each [3*hidden*hidden]
var _state := PoolRealArray()    # [layers * hidden]


func is_ready() -> bool:
	return loaded


# Load and validate an artifact. Returns OK on success; on failure returns the
# File/JSON error code and sets `load_error`. All-or-nothing: on any problem the
# policy is left unloaded.
func load_artifact(path: String) -> int:
	loaded = false
	load_error = ""
	metadata = {}
	_enc = PoolRealArray()
	_use_brotato_emb = false
	_proj_w = PoolRealArray()
	_char_emb = PoolRealArray()
	_wpn_emb = PoolRealArray()
	_item_emb = PoolRealArray()
	_enemy_emb = PoolRealArray()
	_cont_map = PoolIntArray()
	_dec = PoolRealArray()
	_mingru = []
	_state = PoolRealArray()

	var file := File.new()
	var err := file.open(path, File.READ)
	if err != OK:
		load_error = "cannot open artifact '%s' (error %d)" % [path, err]
		return err
	var text := file.get_as_text()
	file.close()

	var parsed := JSON.parse(text)
	if parsed.error != OK:
		load_error = "invalid JSON at line %d: %s" % [parsed.error_line, parsed.error_string]
		return ERR_PARSE_ERROR
	var doc = parsed.result
	if typeof(doc) != TYPE_DICTIONARY:
		load_error = "artifact root is not an object"
		return FAILED

	if doc.get("format", "") != SUPPORTED_FORMAT:
		load_error = "unsupported artifact format '%s'" % str(doc.get("format", ""))
		return FAILED
	if int(doc.get("format_version", -1)) != SUPPORTED_VERSION:
		load_error = "unsupported artifact version %s" % str(doc.get("format_version", ""))
		return FAILED

	var layout = doc.get("layout", null)
	if typeof(layout) != TYPE_DICTIONARY:
		load_error = "artifact is missing 'layout'"
		return FAILED

	var o := int(layout.get("obs_size", 0))
	var h := int(layout.get("hidden", 0))
	var l := int(layout.get("layers", 0))
	var a := int(layout.get("actions", 0))
	if o <= 0 or h <= 0 or l <= 0 or a <= 0:
		load_error = "invalid layout dimensions (obs=%d hidden=%d layers=%d actions=%d)" % [o, h, l, a]
		return FAILED

	# Clean-cutover guard: the artifact must declare the observation schema it was
	# exported with, and that width must equal the layout width. This rejects a
	# padded / hand-edited artifact whose encoder was resized without a schema.
	# The width itself is the live core's (161); the bridge rejects an artifact
	# whose obs_size does not match the observation it emits.
	var schema = doc.get("observation_schema", null)
	if typeof(schema) != TYPE_DICTIONARY or schema.size() == 0:
		load_error = "artifact has no observation_schema (refusing an artifact of unknown provenance)"
		return FAILED
	var declared_obs := int(schema.get("obs_size", -1))
	if declared_obs != o:
		load_error = "artifact observation_schema.obs_size %d disagrees with layout.obs_size %d (refusing a padded/incompatible artifact)" % [declared_obs, o]
		return FAILED

	var by_name := {}
	var tensors = doc.get("tensors", null)
	if typeof(tensors) != TYPE_ARRAY:
		load_error = "artifact is missing 'tensors'"
		return FAILED
	for entry in tensors:
		if typeof(entry) != TYPE_DICTIONARY:
			load_error = "tensor entry is not an object"
			return FAILED
		var tname := str(entry.get("name", ""))
		if tname == "":
			load_error = "tensor entry has no name"
			return FAILED
		if str(entry.get("dtype", "")) != "f32le":
			load_error = "tensor '%s' has unsupported dtype '%s'" % [tname, str(entry.get("dtype", ""))]
			return FAILED
		if typeof(entry.get("shape", null)) != TYPE_ARRAY:
			load_error = "tensor '%s' has no shape" % tname
			return FAILED
		var bytes := Marshalls.base64_to_raw(str(entry.get("data", "")))
		var values := _decode_f32(bytes)
		var numel := 0
		var shape := []
		for d in entry["shape"]:
			var di := int(d)
			if di <= 0:
				load_error = "tensor '%s' has non-positive dimension" % tname
				return FAILED
			shape.append(di)
			numel = di if numel == 0 else numel * di
		if values.size() != numel:
			load_error = "tensor '%s' has %d floats, shape implies %d" % [tname, values.size(), numel]
			return FAILED
		by_name[tname] = {"shape": shape, "data": values}

	var arch_name: String = str(layout.get("arch", ""))
	var enc_cfg = layout.get("encoder", null)
	var is_brotato_emb := (arch_name == "brotato_emb") or (typeof(enc_cfg) == TYPE_DICTIONARY and str(enc_cfg.get("type", "")) == "brotato_emb")

	if is_brotato_emb:
		if typeof(enc_cfg) != TYPE_DICTIONARY:
			load_error = "brotato_emb artifact is missing layout.encoder"
			return FAILED
		_emb_dim = int(enc_cfg.get("emb_dim", 0))
		_char_rows = int(enc_cfg.get("char_rows", 0))
		_wpn_rows = int(enc_cfg.get("wpn_rows", 0))
		_item_rows = int(enc_cfg.get("item_rows", 0))
		_enemy_rows = int(enc_cfg.get("enemy_rows", 0))
		_wpn_base = int(enc_cfg.get("wpn_base", 0))
		_wpn_stride = int(enc_cfg.get("wpn_stride", 0))
		_weapon_slots = int(enc_cfg.get("weapon_slots", 0))
		_shop_base = int(enc_cfg.get("shop_base", 0))
		_shop_stride = int(enc_cfg.get("shop_stride", 0))
		_shop_slots = int(enc_cfg.get("shop_slots", 0))
		_char_idx = int(enc_cfg.get("char_idx", 0))
		_crate_kind = int(enc_cfg.get("crate_kind", 0))
		_crate_id = int(enc_cfg.get("crate_id", 0))
		_hi_base = int(enc_cfg.get("hi_base", 0))
		_hi_count = int(enc_cfg.get("hi_count", 0))
		_hi_wpn_base = int(enc_cfg.get("hi_wpn_base", 0))
		_hi_shop_base = int(enc_cfg.get("hi_shop_base", 0))
		_hi_crate_idx = int(enc_cfg.get("hi_crate_idx", 0))
		_enkind_base = int(enc_cfg.get("enkind_base", 0))
		_enkind_count = int(enc_cfg.get("enkind_count", 0))
		_id_hi_shift = int(enc_cfg.get("id_hi_shift", 0))
		_shop_item_kind = int(enc_cfg.get("shop_item_kind", 0))
		_shop_weapon_kind = int(enc_cfg.get("shop_weapon_kind", 0))
		_cont_dim = int(enc_cfg.get("cont_dim", 0))
		_packed_raw = int(enc_cfg.get("packed_raw", 0))
		_packed_dim = int(enc_cfg.get("packed_dim", 0))
		var expected_slots := 1 + _weapon_slots + _shop_slots + 1 + _enkind_count
		if _emb_dim <= 0 or _char_rows <= 1 or _wpn_rows <= 1 or _item_rows <= 1 or _enemy_rows <= 1 or _packed_dim < _packed_raw or _packed_raw != _cont_dim + expected_slots * _emb_dim:
			load_error = "invalid brotato_emb encoder dimensions in layout.encoder"
			return FAILED
		var cont_list := []
		for col in range(o):
			if not _is_raw_id_col(col):
				cont_list.append(col)
		if cont_list.size() != _cont_dim:
			load_error = "brotato_emb cont_dim %d disagrees with computed %d" % [_cont_dim, cont_list.size()]
			return FAILED
		_cont_map.resize(_cont_dim)
		for ci in range(_cont_dim):
			_cont_map[ci] = int(cont_list[ci])
		var proj = _require(by_name, "encoder.proj_w", [h, _packed_dim])
		if proj == null:
			return FAILED
		var c_emb = _require(by_name, "encoder.char_emb", [_char_rows, _emb_dim])
		if c_emb == null:
			return FAILED
		var w_emb = _require(by_name, "encoder.wpn_emb", [_wpn_rows, _emb_dim])
		if w_emb == null:
			return FAILED
		var i_emb = _require(by_name, "encoder.item_emb", [_item_rows, _emb_dim])
		if i_emb == null:
			return FAILED
		var e_emb = _require(by_name, "encoder.enemy_emb", [_enemy_rows, _emb_dim])
		if e_emb == null:
			return FAILED
		_proj_w = proj["data"]
		_char_emb = c_emb["data"]
		_wpn_emb = w_emb["data"]
		_item_emb = i_emb["data"]
		_enemy_emb = e_emb["data"]
		_use_brotato_emb = true
	else:
		# Encoder weight: [hidden, obs_size].
		var enc = _require(by_name, "encoder.weight", [h, o])
		if enc == null:
			return FAILED
		_enc = enc["data"]

	# Decoder weight: [actions + 1, hidden].
	var dec = _require(by_name, "decoder.weight", [a + 1, h])
	if dec == null:
		return FAILED
	var mingru := []
	for i in range(l):
		var w = _require(by_name, "mingru.%d.weight" % i, [3 * h, h])
		if w == null:
			return FAILED
		mingru.append(w["data"])

	_dec = dec["data"]
	_mingru = mingru
	obs_size = o
	hidden = h
	layers = l
	actions = a
	continuous = bool(layout.get("continuous", false))
	_state = PoolRealArray()
	_state.resize(l * h)
	# PoolRealArray.resize() does not initialise the elements it grows on this
	# engine build (the same Linux quirk rl_obs.observe documents), so a policy
	# returned by load_artifact() would otherwise start its recurrence from
	# whatever the allocation carried -- a different value for every run.  Zero
	# it here as well as in reset(), so a caller that forgets the documented
	# episode-start reset() still gets a defined state.
	for i in range(l * h):
		_state[i] = 0.0
	metadata = {
		"format": doc.get("format", ""),
		"format_version": doc.get("format_version", 0),
		"layout": layout,
		"observation_schema": doc.get("observation_schema", {}),
		"action_map": doc.get("action_map", {}),
		# The artifact's action-mask contract (legal_by_phase, conditionals,
		# selectors, phase_field_index, masked_logit).  rl_policy.gd reads it from
		# here to derive the per-step mask the trainer applies before the argmax;
		# without this key the bridge would feed the network an unmasked logit
		# vector (every id legal), which is not the policy the artifact declares.
		"action_mask": doc.get("action_mask", {}),
		"notes": doc.get("notes", {}),
		"source_checkpoint": doc.get("source_checkpoint", {}),
		"weight_order": doc.get("weight_order", []),
	}
	loaded = true
	return OK


func _require(by_name: Dictionary, name: String, shape: Array):
	if not by_name.has(name):
		load_error = "artifact is missing tensor '%s'" % name
		return null
	var got = by_name[name]["shape"]
	if got.size() != shape.size():
		load_error = "tensor '%s' rank mismatch (got %s, expected %s)" % [name, str(got), str(shape)]
		return null
	for i in range(shape.size()):
		if int(got[i]) != int(shape[i]):
			load_error = "tensor '%s' shape mismatch (got %s, expected %s)" % [name, str(got), str(shape)]
			return null
	return by_name[name]


func _decode_f32(bytes: PoolByteArray) -> PoolRealArray:
	var out := PoolRealArray()
	if bytes.size() % 4 != 0:
		load_error = "tensor byte length %d is not a multiple of 4" % bytes.size()
		return out
	var count := bytes.size() / 4
	out.resize(count)
	var sp := StreamPeerBuffer.new()
	sp.big_endian = false
	sp.data_array = bytes
	for i in range(count):
		out[i] = sp.get_float()
	return out


# Zero the recurrent state. Must be called at episode start / after a terminal.
func reset() -> void:
	if _state.size() > 0:
		for i in range(_state.size()):
			_state[i] = 0.0


# Copy of the current recurrent state (layer-major, `layers * hidden` floats).
# The bridge uses this to snapshot across a terminal; the validator uses it to
# prove that a rejected observation never mutates state.
func get_state() -> PoolRealArray:
	var copy := PoolRealArray()
	copy.resize(_state.size())
	for i in range(_state.size()):
		copy[i] = _state[i]
	return copy


# Replace the recurrent state. Returns OK when the length matches, otherwise the
# state is left untouched and FAILED is returned.
func set_state(state: PoolRealArray) -> int:
	if state.size() != _state.size():
		return FAILED
	for i in range(state.size()):
		_state[i] = state[i]
	return OK


func _sigmoid_f(x: float) -> float:
	var z := exp(-abs(x))
	if x >= 0.0:
		return 1.0 / (1.0 + z)
	return z / (1.0 + z)


func _lerp_f(a: float, b: float, w: float) -> float:
	var diff := b - a
	if abs(w) < 0.5:
		return a + w * diff
	return b - diff * (1.0 - w)


func _is_raw_id_col(col: int) -> bool:
	if col >= _hi_base and col < _hi_base + _hi_count:
		return true
	if col >= _enkind_base and col < _enkind_base + _enkind_count:
		return true
	if col == _char_idx or col == _crate_id:
		return true
	if col >= _wpn_base and col < _wpn_base + _weapon_slots * _wpn_stride:
		if (col - _wpn_base) % _wpn_stride == 0:
			return true
	if col >= _shop_base and col < _shop_base + _shop_slots * _shop_stride:
		if (col - _shop_base) % _shop_stride == 1:
			return true
	return false


func _decode_single(v: float, max_code: int) -> int:
	var c := int(floor(v + 0.5))
	if c <= 0 or c > max_code:
		return 0
	return c


func _decode_split(vlo: float, vhi: float, max_code: int) -> int:
	var lo := int(floor(vlo + 0.5))
	if lo <= 0:
		return 0
	var hi := int(floor(vhi + 0.5))
	if hi < 0:
		return 0
	var c := lo + (hi << _id_hi_shift)
	if c <= 0 or c > max_code:
		return 0
	return c


func _pack_brotato_obs(obs: PoolRealArray) -> PoolRealArray:
	# PoolRealArray is copy-on-write in Godot 3, so all writes stay in this scope.
	var packed := PoolRealArray()
	packed.resize(_packed_dim)
	for i in range(_cont_dim):
		packed[i] = obs[_cont_map[i]]

	var dst := _cont_dim
	var char_code := _decode_single(obs[_char_idx], _char_rows - 1)
	if char_code > 0:
		var src_c := char_code * _emb_dim
		for d in range(_emb_dim):
			packed[dst + d] = _char_emb[src_c + d]
	else:
		for d in range(_emb_dim):
			packed[dst + d] = 0.0
	dst += _emb_dim

	for w in range(_weapon_slots):
		var wcode := _decode_split(obs[_wpn_base + w * _wpn_stride], obs[_hi_wpn_base + w], _wpn_rows - 1)
		if wcode > 0:
			var src_w := wcode * _emb_dim
			for d in range(_emb_dim):
				packed[dst + d] = _wpn_emb[src_w + d]
		else:
			for d in range(_emb_dim):
				packed[dst + d] = 0.0
		dst += _emb_dim

	for s in range(_shop_slots):
		var skind := int(floor(obs[_shop_base + s * _shop_stride] + 0.5))
		var svlo: float = obs[_shop_base + s * _shop_stride + 1]
		var svhi: float = obs[_hi_shop_base + s]
		if skind == _shop_item_kind:
			var icode := _decode_split(svlo, svhi, _item_rows - 1)
			if icode > 0:
				var src_i := icode * _emb_dim
				for d in range(_emb_dim):
					packed[dst + d] = _item_emb[src_i + d]
			else:
				for d in range(_emb_dim):
					packed[dst + d] = 0.0
		elif skind == _shop_weapon_kind:
			var swcode := _decode_split(svlo, svhi, _wpn_rows - 1)
			if swcode > 0:
				var src_sw := swcode * _emb_dim
				for d in range(_emb_dim):
					packed[dst + d] = _wpn_emb[src_sw + d]
			else:
				for d in range(_emb_dim):
					packed[dst + d] = 0.0
		else:
			for d in range(_emb_dim):
				packed[dst + d] = 0.0
		dst += _emb_dim

	var ckind := int(floor(obs[_crate_kind] + 0.5))
	var cvlo: float = obs[_crate_id]
	var cvhi: float = obs[_hi_crate_idx]
	if ckind == _shop_item_kind:
		var cicode := _decode_split(cvlo, cvhi, _item_rows - 1)
		if cicode > 0:
			var src_ci := cicode * _emb_dim
			for d in range(_emb_dim):
				packed[dst + d] = _item_emb[src_ci + d]
		else:
			for d in range(_emb_dim):
				packed[dst + d] = 0.0
	elif ckind == _shop_weapon_kind:
		var cwcode := _decode_split(cvlo, cvhi, _wpn_rows - 1)
		if cwcode > 0:
			var src_cw := cwcode * _emb_dim
			for d in range(_emb_dim):
				packed[dst + d] = _wpn_emb[src_cw + d]
		else:
			for d in range(_emb_dim):
				packed[dst + d] = 0.0
	else:
		for d in range(_emb_dim):
			packed[dst + d] = 0.0
	dst += _emb_dim

	for e in range(_enkind_count):
		var ecode := _decode_single(obs[_enkind_base + e], _enemy_rows - 1)
		if ecode > 0:
			var src_e := ecode * _emb_dim
			for d in range(_emb_dim):
				packed[dst + d] = _enemy_emb[src_e + d]
		else:
			for d in range(_emb_dim):
				packed[dst + d] = 0.0
		dst += _emb_dim

	for p in range(_packed_raw, _packed_dim):
		packed[p] = 0.0
	return packed


func _linear(x: PoolRealArray, w: PoolRealArray, in_dim: int, out_dim: int) -> PoolRealArray:
	var y := PoolRealArray()
	y.resize(out_dim)
	for o in range(out_dim):
		var acc := 0.0
		var base := o * in_dim
		for i in range(in_dim):
			acc += x[i] * w[base + i]
		y[o] = acc
	return y


# Run one recurrent step. Returns a Dictionary:
#   {"ok": true,  "action": int, "logits": PoolRealArray,
#    "masked_logits": PoolRealArray, "value": float}
#   {"ok": false, "error": String}
# `mask` is an optional per-action legality vector (one byte per action, 1 =
# legal); an empty mask means every action is legal. Masked-off logits become
# MASKED_LOGIT before the argmax, exactly as the trainer does before its
# softmax (src/algo.cu:1364-1371). `logits` stays the raw decoder output, so a
# parity check can compare weights end to end; `masked_logits` is what a
# sampler must use.
# A failure never mutates the recurrent state and never substitutes zeros.
func step(obs: PoolRealArray, mask := PoolByteArray()) -> Dictionary:
	if not loaded:
		return {"ok": false, "error": "policy not loaded"}
	if obs.size() != obs_size:
		return {"ok": false, "error": "observation length %d, expected %d" % [obs.size(), obs_size]}
	if mask.size() != 0 and mask.size() != actions:
		return {"ok": false, "error": "action mask length %d, expected %d or none" % [mask.size(), actions]}
	for i in range(obs.size()):
		var v := obs[i]
		if is_nan(v) or is_inf(v):
			return {"ok": false, "error": "observation[%d] is not finite" % i}

	var x: PoolRealArray
	if _use_brotato_emb:
		var packed := _pack_brotato_obs(obs)
		x = _linear(packed, _proj_w, _packed_dim, hidden)
	else:
		x = _linear(obs, _enc, obs_size, hidden)
	var out := PoolRealArray()
	var combined := PoolRealArray()
	for l in range(layers):
		combined = _linear(x, _mingru[l], hidden, 3 * hidden)
		out.resize(hidden)
		var layer_base := l * hidden
		for hi in range(hidden):
			var hid_val := combined[hi]
			var gate_val := combined[hidden + hi]
			var proj_val := combined[2 * hidden + hi]
			var state_val := _state[layer_base + hi]
			var gate_sig := _sigmoid_f(gate_val)
			var tilde = hid_val + 0.5 if hid_val >= 0.0 else _sigmoid_f(hid_val)
			var mingru_out := _lerp_f(state_val, tilde, gate_sig)
			var proj_sig := _sigmoid_f(proj_val)
			_state[layer_base + hi] = mingru_out
			out[hi] = proj_sig * mingru_out + (1.0 - proj_sig) * x[hi]
		x = out

	var dec := _linear(x, _dec, hidden, actions + 1)
	var logits := PoolRealArray()
	var masked_logits := PoolRealArray()
	logits.resize(actions)
	masked_logits.resize(actions)
	var best := 0
	var best_val := -INF
	for ai in range(actions):
		var lv := dec[ai]
		var effective := lv
		if mask.size() != 0 and mask[ai] == 0:
			effective = MASKED_LOGIT
		logits[ai] = lv
		masked_logits[ai] = effective
		if effective > best_val:
			best_val = effective
			best = ai
	return {"ok": true, "action": best, "logits": logits,
		"masked_logits": masked_logits, "value": dec[actions]}
