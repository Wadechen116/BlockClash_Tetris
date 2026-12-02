class_name PiecePreview
extends Control
## Draws a vertical list of tetromino names (next queue or hold).

const SHAPES := {
	"I": [[0, 1], [1, 1], [2, 1], [3, 1]],
	"O": [[1, 0], [2, 0], [1, 1], [2, 1]],
	"T": [[1, 0], [0, 1], [1, 1], [2, 1]],
	"S": [[1, 0], [2, 0], [0, 1], [1, 1]],
	"Z": [[0, 0], [1, 0], [1, 1], [2, 1]],
	"J": [[0, 0], [0, 1], [1, 1], [2, 1]],
	"L": [[2, 0], [0, 1], [1, 1], [2, 1]],
}
const COLOR_INDEX := {"I": 1, "O": 2, "T": 3, "S": 4, "Z": 5, "J": 6, "L": 7}

var palette: Array[Color] = Palettes.cells(Palettes.DEFAULT_ID)
var max_items := 5
var _names: Array[String] = []


func _ready() -> void:
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	resized.connect(queue_redraw)


func set_palette(p: Array[Color]) -> void:
	palette = p
	queue_redraw()


func set_names(v: Variant) -> void:
	var out: Array[String] = []
	if typeof(v) == TYPE_ARRAY:
		var arr: Array = v
		for n in arr:
			if typeof(n) == TYPE_STRING:
				out.append(String(n).to_upper())
	elif typeof(v) == TYPE_STRING:
		out.append(String(v).to_upper())
	if out.size() > max_items:
		out.resize(max_items)
	if out == _names:
		return
	_names = out
	queue_redraw()


func _draw() -> void:
	draw_rect(Rect2(Vector2.ZERO, size), Color(palette[0], 0.9), true)
	draw_rect(Rect2(Vector2.ZERO, size), Color(0.25, 0.85, 1.0, 0.35), false, 1.0)
	if _names.is_empty():
		return
	var slot_h: float = size.y / maxf(1.0, float(max_items))
	var cell: float = floorf(minf(size.x / 5.0, slot_h / 2.6))
	for i in range(_names.size()):
		var name_s: String = _names[i]
		if not SHAPES.has(name_s):
			continue
		var shape: Array = SHAPES[name_s]
		var col: Color = palette[int(COLOR_INDEX[name_s])]
		var w: float = (4.0 if name_s == "I" else 3.0) * cell
		if name_s == "O":
			w = 4.0 * cell
		var origin := Vector2((size.x - w) * 0.5, i * slot_h + (slot_h - 2.0 * cell) * 0.5)
		if name_s == "I":
			origin.y -= cell * 0.5
		for c in shape:
			var cc: Array = c
			var r := Rect2(origin + Vector2(int(cc[0]) * cell, int(cc[1]) * cell), Vector2(cell, cell)).grow(-1.0)
			draw_rect(r, col.darkened(0.35), true)
			draw_rect(r.grow(-cell * 0.18), col, true)
