/*
 * zsnake game logic: grid movement, turn queue, growth, wall/self collision,
 * wrap mode, food and bonus star placement, speed curve, autopilot.
 * Portable C, no OS calls (<mac/snake.h>).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stddef.h>
#include <string.h>
#include <mac/snake.h>

static uint32_t rnd(struct snake *g)
{
	uint32_t x;

	if (g->rand32 != NULL) {
		return g->rand32();
	}
	x = g->rng;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	g->rng = x;
	return x;
}

static inline void occ_set(struct snake *g, uint16_t c)
{
	g->occ[c >> 3] |= (uint8_t)(1u << (c & 7));
}

static inline void occ_clr(struct snake *g, uint16_t c)
{
	g->occ[c >> 3] &= (uint8_t)~(1u << (c & 7));
}

static inline uint16_t cells(const struct snake *g)
{
	return (uint16_t)(g->w * g->h);
}

static inline uint16_t ring_next(uint16_t i)
{
	return i + 1u == SNAKE_MAX_CELLS ? 0 : (uint16_t)(i + 1u);
}

/* 4-bit popcount */
static const uint8_t nib_bits[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};

void snake_place_food(struct snake *g)
{
	uint16_t n = cells(g);
	uint16_t avoid = g->bonus;
	uint32_t free_cells = (uint32_t)n - g->len - (avoid != SNAKE_NONE ? 1u : 0u);
	uint32_t k;

	g->food = SNAKE_NONE;
	if (free_cells == 0 || g->len >= n) {
		return;
	}
	k = rnd(g) % free_cells;
	/* k-th free cell; whole bytes of the bitmap are skipped by popcount */
	for (uint16_t b = 0; b * 8u < n; b++) {
		uint8_t used = g->occ[b];
		uint16_t c0 = (uint16_t)(b * 8u);
		uint32_t nfree;

		if (c0 + 8u > n) {
			used |= (uint8_t)(0xFFu << (n - c0)); /* past the board */
		}
		if (avoid != SNAKE_NONE && avoid >= c0 && avoid < c0 + 8u) {
			used |= (uint8_t)(1u << (avoid - c0));
		}
		nfree = 8u - nib_bits[used & 15] - nib_bits[used >> 4];
		if (k >= nfree) {
			k -= nfree;
			continue;
		}
		for (int i = 0; i < 8; i++) {
			if (!(used & (1u << i))) {
				if (k == 0) {
					g->food = (uint16_t)(c0 + i);
					return;
				}
				k--;
			}
		}
	}
}

/* The bonus star: a random free cell that is not the food. */
static void place_bonus(struct snake *g)
{
	uint16_t food = g->food;

	/* reuse the food placer: it avoids g->bonus, so swap the roles */
	g->bonus = food;
	snake_place_food(g);
	g->bonus = g->food;
	g->food = food;
	g->bonus_left = g->bonus != SNAKE_NONE ? SNAKE_BONUS_STEPS : 0;
}

void snake_reset(struct snake *g)
{
	int x0 = g->w / 2 - SNAKE_START_LEN / 2, y0 = g->h / 2;

	memset(g->occ, 0, sizeof(g->occ));
	g->len = 0;
	g->head_i = SNAKE_MAX_CELLS - 1;
	/* tail first, heading right */
	for (int i = 0; i < SNAKE_START_LEN; i++) {
		uint16_t c = (uint16_t)(y0 * g->w + x0 + i);

		g->head_i = ring_next(g->head_i);
		g->body[g->head_i] = c;
		occ_set(g, c);
		g->len++;
	}
	g->dir = SNAKE_RIGHT;
	g->nq = 0;
	g->grow = 0;
	g->bonus = SNAKE_NONE;
	g->bonus_left = 0;
	g->prev_head = SNAKE_NONE;
	g->freed = SNAKE_NONE;
	g->eaten = 0;
	g->ticks = 0;
	g->score = 0;
	g->steps = 0;
	g->state = SNAKE_READY;
	snake_place_food(g);
}

void snake_init(struct snake *g, int w, int h, uint8_t flags, uint32_t (*rand32)(void),
		uint32_t seed)
{
	w = w < 4 ? 4 : (w > SNAKE_MAX_W ? SNAKE_MAX_W : w);
	h = h < 4 ? 4 : (h > SNAKE_MAX_H ? SNAKE_MAX_H : h);
	g->w = (uint8_t)w;
	g->h = (uint8_t)h;
	g->flags = flags;
	g->rand32 = rand32;
	g->rng = seed ? seed : 0x2545F491u;
	g->high = 0;
	snake_reset(g);
}

bool snake_turn(struct snake *g, uint8_t dir)
{
	uint8_t ref;

	dir &= 3;
	if (g->state != SNAKE_PLAY && g->state != SNAKE_READY) {
		return false;
	}
	ref = g->nq ? g->q[g->nq - 1] : g->dir;
	if (dir == ref || dir == SNAKE_OPPOSITE(ref) || g->nq >= SNAKE_TURNQ) {
		if (g->state == SNAKE_READY && dir != SNAKE_OPPOSITE(ref)) {
			g->state = SNAKE_PLAY; /* the arrow in the current direction starts */
		}
		return false;
	}
	g->q[g->nq++] = dir;
	if (g->state == SNAKE_READY) {
		g->state = SNAKE_PLAY;
	}
	return true;
}

void snake_space(struct snake *g)
{
	switch (g->state) {
	case SNAKE_READY:
	case SNAKE_PAUSED:
		g->state = SNAKE_PLAY;
		break;
	case SNAKE_PLAY:
		g->state = SNAKE_PAUSED;
		break;
	default:
		snake_reset(g);
		g->state = SNAKE_PLAY;
		break;
	}
}

void snake_toggle_pause(struct snake *g)
{
	if (g->state == SNAKE_PLAY) {
		g->state = SNAKE_PAUSED;
	} else if (g->state == SNAKE_PAUSED) {
		g->state = SNAKE_PLAY;
	}
}

int snake_period(uint16_t eaten)
{
	int p = SNAKE_PERIOD_START - eaten / SNAKE_FOODS_PER_LEVEL;

	return p < SNAKE_PERIOD_MIN ? SNAKE_PERIOD_MIN : p;
}

/*
 * Neighbour of cell (x, y) in direction d; SNAKE_NONE outside the board
 * (unless wrap mode). No division: the 68000 divides slowly.
 */
static uint16_t neighbour_xy(const struct snake *g, int x, int y, uint8_t d)
{
	bool wrap = (g->flags & SNAKE_F_WRAP) != 0;

	switch (d) {
	case SNAKE_RIGHT: x++; break;
	case SNAKE_LEFT: x--; break;
	case SNAKE_DOWN: y++; break;
	default: y--; break;
	}
	if (x < 0 || x >= g->w || y < 0 || y >= g->h) {
		if (!wrap) {
			return SNAKE_NONE;
		}
		x = x < 0 ? g->w - 1 : (x >= g->w ? 0 : x);
		y = y < 0 ? g->h - 1 : (y >= g->h ? 0 : y);
	}
	return (uint16_t)(y * g->w + x);
}

static uint16_t neighbour(const struct snake *g, uint16_t c, uint8_t d)
{
	int x, y;

	snake_xy(g, c, &x, &y);
	return neighbour_xy(g, x, y, d);
}

static uint16_t tail_index(const struct snake *g)
{
	int k = (int)g->head_i - (g->len - 1);

	return (uint16_t)(k < 0 ? k + SNAKE_MAX_CELLS : k);
}

uint8_t snake_step(struct snake *g)
{
	uint8_t ev = SNAKE_EV_STEP;
	uint16_t head, next, tail_i;
	bool moving_tail;

	if (g->state != SNAKE_PLAY) {
		return 0;
	}
	if (g->nq) {
		g->dir = g->q[0];
		g->q[0] = g->q[1];
		g->nq--;
	} else if (g->flags & SNAKE_F_AUTO) {
		g->dir = snake_autopilot(g);
	}
	g->steps++;
	g->prev_head = SNAKE_NONE;
	g->freed = SNAKE_NONE;
	head = snake_head(g);
	next = neighbour(g, head, g->dir);
	if (next == SNAKE_NONE) {
		g->state = SNAKE_OVER;
		return ev | SNAKE_EV_DIE;
	}
	/* the tail moves away this step unless the snake grows */
	moving_tail = g->grow == 0;
	tail_i = tail_index(g);
	if (snake_occupied(g, next) && !(moving_tail && g->body[tail_i] == next)) {
		g->state = SNAKE_OVER;
		return ev | SNAKE_EV_DIE;
	}
	if (moving_tail) {
		g->freed = g->body[tail_i];
		occ_clr(g, g->freed);
		g->len--;
	} else {
		g->grow--;
	}
	g->head_i = ring_next(g->head_i);
	g->body[g->head_i] = next;
	occ_set(g, next);
	g->len++;
	g->prev_head = head;
	if (g->freed == next) {
		g->freed = SNAKE_NONE; /* the head moved into the cell the tail left */
	}

	if (g->bonus != SNAKE_NONE) {
		if (next == g->bonus) {
			g->bonus = SNAKE_NONE;
			g->bonus_left = 0;
			g->score += SNAKE_BONUS_POINTS;
			g->grow++;
			ev |= SNAKE_EV_BONUS;
		} else if (--g->bonus_left == 0) {
			g->bonus = SNAKE_NONE;
			ev |= SNAKE_EV_EXPIRE;
		}
	}
	if (next == g->food) {
		g->score += SNAKE_FOOD_POINTS;
		g->eaten++;
		g->grow++;
		ev |= SNAKE_EV_EAT;
		snake_place_food(g);
		if (g->eaten % SNAKE_BONUS_EVERY == 0 && g->bonus == SNAKE_NONE) {
			place_bonus(g);
		}
	}
	if (g->score > g->high) {
		g->high = g->score;
	}
	/* full board: the snake with its pending growth covers every cell */
	if (g->len + g->grow >= cells(g)) {
		g->food = SNAKE_NONE; /* nothing left to eat */
		g->bonus = SNAKE_NONE;
		g->state = SNAKE_WON;
		ev |= SNAKE_EV_WIN;
	}
	return ev;
}

uint8_t snake_tick(struct snake *g)
{
	if (g->state != SNAKE_PLAY) {
		return 0;
	}
	if (++g->ticks < snake_period(g->eaten)) {
		return 0;
	}
	g->ticks = 0;
	return snake_step(g);
}

/* ---- autopilot ---- */

#define FLOOD_MAX 32 /* bounds the autopilot's work per step */

/* Flood-fill marks; all zero between calls (only the set bits are cleared) */
static uint8_t seen[(SNAKE_MAX_CELLS + 7) / 8];

static inline bool blocked(const struct snake *g, uint16_t n, uint16_t tail)
{
	return ((seen[n >> 3] >> (n & 7)) & 1) || (snake_occupied(g, n) && n != tail);
}

/*
 * Free cells reachable from `start`, counted up to `limit` (<= FLOOD_MAX).
 * The tail cell counts as free: it moves away. Bounded work: at most
 * `limit` cells are expanded, no division but one divu per cell.
 */
static int reachable(const struct snake *g, uint16_t start, int limit)
{
	uint16_t list[FLOOD_MAX + 4]; /* found cells; the first `done` are expanded */
	uint16_t tail = g->body[tail_index(g)];
	bool wrap = (g->flags & SNAKE_F_WRAP) != 0;
	int n = 0, done = 0;

	list[n++] = start;
	seen[start >> 3] |= (uint8_t)(1u << (start & 7));
	while (done < n && n < limit) {
		uint16_t c = list[done++], nb[4];
		int x, y, k = 0;

		snake_xy(g, c, &x, &y);
		if (x + 1 < g->w) {
			nb[k++] = c + 1;
		} else if (wrap) {
			nb[k++] = c + 1 - g->w;
		}
		if (x > 0) {
			nb[k++] = c - 1;
		} else if (wrap) {
			nb[k++] = c + g->w - 1;
		}
		if (y + 1 < g->h) {
			nb[k++] = c + g->w;
		} else if (wrap) {
			nb[k++] = (uint16_t)x;
		}
		if (y > 0) {
			nb[k++] = c - g->w;
		} else if (wrap) {
			nb[k++] = (uint16_t)((g->h - 1) * g->w + x);
		}
		for (int i = 0; i < k && n < limit; i++) {
			if (!blocked(g, nb[i], tail)) {
				seen[nb[i] >> 3] |= (uint8_t)(1u << (nb[i] & 7));
				list[n++] = nb[i];
			}
		}
	}
	for (int i = 0; i < n; i++) {
		seen[list[i] >> 3] = 0; /* only list cells were marked */
	}
	return n;
}

static int distance(const struct snake *g, uint16_t a, uint16_t b)
{
	int ax, ay, bx, by, dx, dy;

	snake_xy(g, a, &ax, &ay);
	snake_xy(g, b, &bx, &by);
	dx = ax - bx;
	dy = ay - by;

	dx = dx < 0 ? -dx : dx;
	dy = dy < 0 ? -dy : dy;
	if (g->flags & SNAKE_F_WRAP) {
		dx = dx > g->w - dx ? g->w - dx : dx;
		dy = dy > g->h - dy ? g->h - dy : dy;
	}
	return dx + dy;
}

uint8_t snake_autopilot(const struct snake *g)
{
	uint16_t head = snake_head(g), tail = g->body[tail_index(g)];
	uint16_t target = g->bonus != SNAKE_NONE ? g->bonus : g->food;
	int need = g->len + 2 < FLOOD_MAX ? g->len + 2 : FLOOD_MAX;
	uint8_t cand[3];
	int dist[3], n = 0;
	uint8_t best = g->dir;
	int best_room = -1;

	/* safe moves, ordered by distance to the target (straight on wins ties) */
	for (uint8_t k = 0; k < 4; k++) {
		uint8_t d = (uint8_t)((g->dir + k) & 3);
		uint16_t c;
		int dd, i;

		if (d == SNAKE_OPPOSITE(g->dir)) {
			continue;
		}
		c = neighbour(g, head, d);
		if (c == SNAKE_NONE || (snake_occupied(g, c) && !(c == tail && g->grow == 0))) {
			continue;
		}
		dd = target != SNAKE_NONE ? distance(g, c, target) : 0;
		for (i = n; i > 0 && dist[i - 1] > dd; i--) {
			cand[i] = cand[i - 1];
			dist[i] = dist[i - 1];
		}
		cand[i] = d;
		dist[i] = dd;
		n++;
	}
	/*
	 * The nearest move whose cell leads to enough room (a flood fill of at
	 * most FLOOD_MAX cells, usually only one per step); if every move
	 * runs into a pocket, the one with the most room.
	 */
	for (int i = 0; i < n; i++) {
		int room = reachable(g, neighbour(g, head, cand[i]), need);

		if (room >= need) {
			return cand[i];
		}
		if (room > best_room) {
			best_room = room;
			best = cand[i];
		}
	}
	return best;
}
