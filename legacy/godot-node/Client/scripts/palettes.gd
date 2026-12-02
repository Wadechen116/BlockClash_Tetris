class_name Palettes
extends RefCounted
## Color themes. Index 0 = empty cell, 1-7 = piece colors, 8 = garbage.

const DEFAULT_ID := "default"

static func ids() -> Array[String]:
	return [DEFAULT_ID, "theme_ocean", "theme_sunset"]

static func cells(theme_id: String) -> Array[Color]:
	match theme_id:
		"theme_ocean":
			return [Color(0.02, 0.07, 0.13), Color("#3ee8ff"), Color("#7fd7ff"), Color("#4f8dff"),
				Color("#2ef2c2"), Color("#1fb5d6"), Color("#6a6dff"), Color("#9be7ff"), Color("#3a4a5e")]
		"theme_sunset":
			return [Color(0.10, 0.04, 0.09), Color("#ffb347"), Color("#ffd166"), Color("#ff5e9c"),
				Color("#ff8c42"), Color("#ef476f"), Color("#c77dff"), Color("#ff9e7a"), Color("#5a4050")]
		_:
			return [Color(0.04, 0.06, 0.16), Color("#00f0ff"), Color("#ffe600"), Color("#c040ff"),
				Color("#39ff6a"), Color("#ff3860"), Color("#3d7bff"), Color("#ff9a1f"), Color("#4a5270")]

static func background(theme_id: String) -> Color:
	match theme_id:
		"theme_ocean":
			return Color(0.01, 0.06, 0.11)
		"theme_sunset":
			return Color(0.09, 0.03, 0.08)
		_:
			return Color(0.03, 0.05, 0.12)

static func accent(theme_id: String) -> Color:
	match theme_id:
		"theme_ocean":
			return Color("#3ee8ff")
		"theme_sunset":
			return Color("#ff8c42")
		_:
			return Color("#00f0ff")
