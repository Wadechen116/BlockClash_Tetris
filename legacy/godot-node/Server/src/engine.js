// Pure deterministic rules: no clocks, network, storage, or dependencies.
const WIDTH = 10;
const HEIGHT = 20;
const SHAPES = {
  I: [[0, 0, 0, 0], [1, 1, 1, 1], [0, 0, 0, 0], [0, 0, 0, 0]],
  O: [[1, 1], [1, 1]],
  T: [[0, 1, 0], [1, 1, 1], [0, 0, 0]],
  S: [[0, 1, 1], [1, 1, 0], [0, 0, 0]],
  Z: [[1, 1, 0], [0, 1, 1], [0, 0, 0]],
  J: [[1, 0, 0], [1, 1, 1], [0, 0, 0]],
  L: [[0, 0, 1], [1, 1, 1], [0, 0, 0]],
};
const TYPES = Object.keys(SHAPES);
const rotate = matrix => matrix[0].map((_, x) => matrix.map(row => row[x]).reverse());
const ROTATIONS = Object.fromEntries(TYPES.map(type => {
  const matrices = [SHAPES[type]];
  for (let r = 1; r < 4; r++) matrices.push(type === 'O' ? SHAPES.O : rotate(matrices[r - 1]));
  return [type, matrices];
}));
const emptyRow = () => Array(WIDTH).fill(0);
const noEvent = () => ({ lines: 0, attack: 0 });

export class Game {
  constructor(seed = Date.now()) {
    this.randomState = Number(seed) >>> 0;
    this.board = Array.from({ length: HEIGHT }, emptyRow);
    this.queue = [];
    this.hold = null;
    this.holdUsed = false;
    this.score = 0;
    this.lines = 0;
    this.level = 1;
    this.over = false;
    this._fillQueue();
    this._spawn(this.queue.shift());
    this._fillQueue();
  }

  _random() {
    // Mulberry32 supports seed 0 as well as every other uint32 seed.
    this.randomState = (this.randomState + 0x6D2B79F5) >>> 0;
    let value = this.randomState;
    value = Math.imul(value ^ (value >>> 15), value | 1);
    value ^= value + Math.imul(value ^ (value >>> 7), value | 61);
    return ((value ^ (value >>> 14)) >>> 0) / 4294967296;
  }

  _fillQueue() {
    while (this.queue.length < 7) {
      const bag = [...TYPES];
      for (let i = bag.length - 1; i > 0; i--) {
        const j = Math.floor(this._random() * (i + 1));
        [bag[i], bag[j]] = [bag[j], bag[i]];
      }
      this.queue.push(...bag);
    }
  }

  _spawn(type) {
    this.piece = { type, x: Math.floor((WIDTH - SHAPES[type].length) / 2), y: 0, r: 0 };
    if (!this._fits(this.piece)) this.over = true;
  }

  _cells(piece = this.piece) {
    const result = [];
    if (!piece) return result;
    const matrix = ROTATIONS[piece.type][piece.r];
    matrix.forEach((row, y) => row.forEach((cell, x) => {
      if (cell) result.push([piece.x + x, piece.y + y]);
    }));
    return result;
  }

  _fits(piece, board = this.board) {
    return this._cells(piece).every(([x, y]) =>
      x >= 0 && x < WIDTH && y < HEIGHT && (y < 0 || board[y][x] === 0));
  }

  _rotated(piece) {
    const rotated = { ...piece, r: (piece.r + 1) % 4 };
    // Basic kicks only. Upward floor kicks and the complete official SRS are
    // intentionally excluded; this also bounds CPU reachability search.
    for (const offset of [0, -1, 1, -2, 2]) {
      const candidate = { ...rotated, x: rotated.x + offset };
      if (this._fits(candidate)) return candidate;
    }
    return null;
  }

  input(action) {
    if (this.over) return noEvent();
    if (action === 'drop') {
      let distance = 0;
      while (this._fits({ ...this.piece, y: this.piece.y + 1 })) {
        this.piece.y++;
        distance++;
      }
      this.score += distance * 2;
      return this._lock();
    }
    if (action === 'hold') {
      if (this.holdUsed) return noEvent();
      const previous = this.hold;
      this.hold = this.piece.type;
      this._spawn(previous ?? this.queue.shift());
      this._fillQueue();
      this.holdUsed = true;
      return noEvent();
    }
    if (action === 'rotate') {
      const candidate = this._rotated(this.piece);
      if (candidate) this.piece = candidate;
      return noEvent();
    }
    if (action === 'down') return this._descend(true);
    const delta = action === 'left' ? -1 : action === 'right' ? 1 : 0;
    if (delta && this._fits({ ...this.piece, x: this.piece.x + delta })) this.piece.x += delta;
    return noEvent();
  }

  _descend(manual = false) {
    if (this.over) return noEvent();
    if (this._fits({ ...this.piece, y: this.piece.y + 1 })) {
      this.piece.y++;
      if (manual) this.score++;
      return noEvent();
    }
    return this._lock();
  }

  tick() { return this._descend(); }

  _lock() {
    const cells = this._cells();
    if (cells.some(([, y]) => y < 0)) {
      this.over = true;
      return noEvent();
    }
    const color = TYPES.indexOf(this.piece.type) + 1;
    for (const [x, y] of cells) this.board[y][x] = color;
    const remaining = this.board.filter(row => row.some(cell => cell === 0));
    const lines = HEIGHT - remaining.length;
    this.board = [...Array.from({ length: lines }, emptyRow), ...remaining];
    this.score += [0, 100, 300, 500, 800][lines] * this.level;
    this.lines += lines;
    this.level = 1 + Math.floor(this.lines / 10);
    this.holdUsed = false;
    this._spawn(this.queue.shift());
    this._fillQueue();
    return { lines, attack: [0, 0, 1, 2, 4][lines] };
  }

  addGarbage(count) {
    if (this.over || !Number.isInteger(count) || count <= 0) return;
    count = Math.min(count, HEIGHT);
    if (this.board.slice(0, count).some(row => row.some(Boolean))) this.over = true;
    const hole = Math.floor(this._random() * WIDTH);
    this.board.splice(0, count);
    for (let i = 0; i < count; i++) {
      const row = Array(WIDTH).fill(8);
      row[hole] = 0;
      this.board.push(row);
    }
    // Lift a falling piece along with the rising stack to avoid intersection.
    this.piece.y -= count;
    if (!this._fits(this.piece)) this.over = true;
  }

  snapshot() {
    let ghost = [];
    if (!this.over) {
      const landing = { ...this.piece };
      while (this._fits({ ...landing, y: landing.y + 1 })) landing.y++;
      ghost = this._cells(landing);
    }
    return {
      board: this.board.map(row => [...row]),
      piece: this.over ? null : {
        type: this.piece.type,
        color: TYPES.indexOf(this.piece.type) + 1,
        cells: this._cells(),
      },
      ghost,
      next: this.queue.slice(0, 5),
      hold: this.hold,
      score: this.score,
      lines: this.lines,
      level: this.level,
      over: this.over,
    };
  }

  _placementValue(piece) {
    const board = this.board.map(row => [...row]);
    if (this._cells(piece).some(([, y]) => y < 0)) return -Infinity;
    for (const [x, y] of this._cells(piece)) board[y][x] = 1;
    const remaining = board.filter(row => row.some(cell => cell === 0));
    const cleared = HEIGHT - remaining.length;
    const result = [...Array.from({ length: cleared }, emptyRow), ...remaining];
    const heights = [];
    let holes = 0;
    for (let x = 0; x < WIDTH; x++) {
      let height = 0;
      for (let y = 0; y < HEIGHT; y++) {
        if (result[y][x] && height === 0) height = HEIGHT - y;
        if (!result[y][x] && height > 0) holes++;
      }
      heights.push(height);
    }
    const aggregateHeight = heights.reduce((sum, height) => sum + height, 0);
    const bumpiness = heights.slice(1).reduce((sum, height, i) => sum + Math.abs(height - heights[i]), 0);
    return cleared * 8 - holes * 7 - aggregateHeight * 0.5 - bumpiness * 0.4;
  }

  cpuStep() {
    if (this.over) return noEvent();
    // Search actual reachable moves rather than teleporting through the stack.
    const queue = [{ ...this.piece }];
    const seen = new Set();
    let best = null;
    let bestValue = -Infinity;
    for (let cursor = 0; cursor < queue.length; cursor++) {
      const piece = queue[cursor];
      const key = `${piece.x},${piece.y},${piece.r}`;
      if (seen.has(key)) continue;
      seen.add(key);
      const down = { ...piece, y: piece.y + 1 };
      if (!this._fits(down)) {
        const value = this._placementValue(piece);
        if (value > bestValue) { best = piece; bestValue = value; }
      } else queue.push(down);
      for (const dx of [-1, 1]) {
        const candidate = { ...piece, x: piece.x + dx };
        if (this._fits(candidate)) queue.push(candidate);
      }
      const rotated = this._rotated(piece);
      if (rotated) queue.push(rotated);
    }
    if (!best) { this.over = true; return noEvent(); }
    this.piece = best;
    return this._lock();
  }
}
