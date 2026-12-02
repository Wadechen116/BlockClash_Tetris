class_name BoardView
extends Control
## Draws a 10x20 board: settled cells, ghost, active piece. Redraws only when data changes.

const COLS := 10
const ROWS := 20

var palette: Array[Color] = Palettes.cells(Palettes.DEFAULT_ID)
var compact := false

var _board: Array = []
var _piece_cells: Array = []
var _piece_color: int = 0
var _ghost: Array = []
var _over := false
var _sig: int = -1


func _ready() -> void:
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	resized.connect(queue_redraw)


func set_palette(p: Array[Color]) -> void:
	palette = p
	queue_redraw()


func clear_board() -> void:
	set_state(null, null, null, false)


func set_state(board: Variant, piece: Variant, ghost: Variant, over: bool) -> void:
	var sig: int = hash([board, piece, ghost, over])
	if sig == _sig:
		return
	_sig = sig
	_board = board if typeof(board) == TYPE_ARRAY else []
	_piece_cells = []
	_piece_color = 0
	if typeof(piece) == TYPE_DICTIONARY:
		var pd: Dictionary = piece
		var cells: Variant = pd.get("cells", [])
		if typeof(cells) == TYPE_ARRAY:
			_piece_cells = cells
		_piece_color = _to_int(pd.get("color", 0))
	_ghost = ghost if typeof(ghost) == TYPE_ARRAY else []
	_over = over
	queue_redraw()


static func _to_int(v: Variant) -> int:
	if typeof(v) == TYPE_INT or typeof(v) == TYPE_FLOAT:
		return int(v)
	return 0


func _geometry() -> Rect2:
	var cell: float = floorf(minf(size.x / COLS, size.y / ROWS))
	cell = maxf(cell, 2.0)
	var w: float = cell * COLS
	var h: float = cell * ROWS
	return Rect2((size.x - w) * 0.5, (size.y - h) * 0.5, cell, cell)


func _color(idx: int) -> Color:
	if idx < 0 or idx >= palette.size():
		return palette[palette.size() - 1]
	return palette[idx]


func _draw() -> void:
	var g: Rect2 = _geometry()
	var cell: float = g.size.x
	var origin := Vector2(g.position.x, g.position.y)
	var full := Rect2(origin, Vector2(cell * COLS, cell * ROWS))
	draw_rect(full.grow(2.0), Color(0.25, 0.85, 1.0, 0.55), false, 2.0)
	draw_rect(full, _color(0), true)
	if not compact:
		var gc := Color(1, 1, 1, 0.05)
		for x in range(1, COLS):
			draw_line(origin + Vector2(x * cell, 0), origin + Vector2(x * cell, ROWS * cell), gc)
		for y in range(1, ROWS):
			draw_line(origin + Vector2(0, y * cell), origin + Vector2(COLS * cell, y * cell), gc)
	# settled
	for y in range(mini(_board.size(), ROWS)):
		var row_v: Variant = _board[y]
		if typeof(row_v) != TYPE_ARRAY:
			continue
		var row: Array = row_v
		for x in range(mini(row.size(), COLS)):
			var v: int = _to_int(row[x])
			if v > 0:
				_draw_cell(origin, cell, x, y, _color(v), 1.0)
	# ghost
	var pc: Color = _color(_piece_color if _piece_color > 0 else 1)
	for c in _ghost:
		var p: Vector2i = _cell_pos(c)
		if p.x >= 0:
			var r := Rect2(origin + Vector2(p.x * cell, p.y * cell), Vector2(cell, cell)).grow(-1.5)
			draw_rect(r, Color(pc, 0.15), true)
			draw_rect(r, Color(pc, 0.6), false, 1.0)
	# active
	for c in _piece_cells:
		var p: Vector2i = _cell_pos(c)
		if p.x >= 0:
			_draw_cell(origin, cell, p.x, p.y, pc, 1.0)
	if _over:
		draw_rect(full, Color(0, 0, 0, 0.55), true)


func _cell_pos(c: Variant) -> Vector2i:
	if typeof(c) != TYPE_ARRAY:
		return Vector2i(-1, -1)
	var a: Array = c
	if a.size() < 2:
		return Vector2i(-1, -1)
	var x: int = _to_int(a[0])
	var y: int = _to_int(a[1])
	if x < 0 or x >= COLS or y < 0 or y >= ROWS:
		return Vector2i(-1, -1)
	return Vector2i(x, y)


func _draw_cell(origin: Vector2, cell: float, x: int, y: int, col: Color, alpha: float) -> void:
	var r := Rect2(origin + Vector2(x * cell, y * cell), Vector2(cell, cell)).grow(-1.0)
	draw_rect(r, Color(col.darkened(0.35), alpha), true)
	if cell >= 8.0:
		draw_rect(r.grow(-cell * 0.18), Color(col, alpha), true)
		draw_rect(r, Color(col.lightened(0.4), alpha), false, 1.0)
	else:
		draw_rect(r, Color(col, alpha), true)
