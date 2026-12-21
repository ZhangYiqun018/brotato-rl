extends Reference

const FIELDS = [
	"cooldown", "damage", "accuracy", "crit_chance", "crit_damage",
	"min_range", "max_range", "knockback", "knockback_piercing",
	"effect_scale", "lifesteal", "recoil", "recoil_duration",
	"additional_cooldown_every_x_shots", "additional_cooldown_multiplier",
	"speed_percent_modifier", "nb_projectiles", "projectile_spread",
	"piercing", "piercing_dmg_reduction", "bounce", "bounce_dmg_reduction",
	"projectile_speed", "is_healing", "can_bounce",
	"increase_projectile_speed_with_range", "can_have_positive_knockback",
	"can_have_negative_knockback", "deal_dmg_on_return", "attack_type",
	"alternate_attack_type"
]

static func dump(stats, keys, base: bool) -> Dictionary:
	var data := {}
	for field in FIELDS:
		if not field in stats:
			continue
		if not base and field in ["deal_dmg_on_return", "attack_type", "can_bounce", "increase_projectile_speed_with_range"]:
			continue
		data[field] = stats.get(field)
	data.scaling_stats = []
	for pair in stats.scaling_stats:
		data.scaling_stats.append({"stat": keys.hash_to_string.get(pair[0], pair[0]), "ratio": pair[1]})
	return data
