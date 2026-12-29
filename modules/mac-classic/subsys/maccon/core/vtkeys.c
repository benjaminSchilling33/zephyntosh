/* VT100/xterm key decoder, see maccon/vtkeys.h */
#include <string.h>
#include <maccon/vtkeys.h>

enum { V_GROUND, V_ESC, V_CSI, V_SS3 };

void vtk_init(struct vtk *v)
{
	memset(v, 0, sizeof(*v));
}

static uint8_t xmods(uint16_t p)
{
	uint8_t m = 0;

	if (p < 2) {
		return 0;
	}
	p--;
	if (p & 1) {
		m |= MC_MOD_SHIFT;
	}
	if (p & (2 | 8)) { /* Alt or Meta */
		m |= MC_MOD_CMD;
	}
	if (p & 4) {
		m |= MC_MOD_CTRL;
	}
	return m;
}

static bool letter_key(uint8_t b, struct mc_key *k)
{
	switch (b) {
	case 'A': k->code = MC_KEY_UP; return true;
	case 'B': k->code = MC_KEY_DOWN; return true;
	case 'C': k->code = MC_KEY_RIGHT; return true;
	case 'D': k->code = MC_KEY_LEFT; return true;
	case 'H': k->code = MC_KEY_HOME; return true;
	case 'F': k->code = MC_KEY_END; return true;
	case 'P': case 'Q': case 'R': case 'S':
		k->code = (uint16_t)(MC_KEY_F1 + (b - 'P'));
		return true;
	default: return false;
	}
}

static bool tilde_key(uint16_t n, struct mc_key *k)
{
	static const uint8_t fmap[] = {11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 23, 24};

	switch (n) {
	case 1: case 7: k->code = MC_KEY_HOME; return true;
	case 2: k->code = MC_KEY_INS; return true;
	case 3: k->code = MC_KEY_DEL; return true;
	case 4: case 8: k->code = MC_KEY_END; return true;
	case 5: k->code = MC_KEY_PGUP; return true;
	case 6: k->code = MC_KEY_PGDN; return true;
	default:
		for (unsigned int i = 0; i < sizeof(fmap); i++) {
			if (fmap[i] == n) {
				k->code = (uint16_t)(MC_KEY_F1 + i);
				return true;
			}
		}
		return false;
	}
}

bool vtk_feed(struct vtk *v, uint8_t b, struct mc_key *k)
{
	k->mods = 0;
	switch (v->state) {
	case V_ESC:
		if (b == '[') {
			v->state = V_CSI;
			v->nparam = 0;
			v->param[0] = v->param[1] = 0;
			return false;
		}
		if (b == 'O') {
			v->state = V_SS3;
			return false;
		}
		v->state = V_GROUND;
		if (b == 0x1b) { /* ESC ESC: one Esc key, stay in ESC */
			v->state = V_ESC;
			k->code = 0x1b;
			return true;
		}
		/* Alt/Meta-x -> Cmd-x */
		k->code = (b >= 'A' && b <= 'Z') ? (uint16_t)(b + 32) : b;
		k->mods = MC_MOD_CMD | ((b >= 'A' && b <= 'Z') ? MC_MOD_SHIFT : 0);
		return true;
	case V_SS3:
		v->state = V_GROUND;
		return letter_key(b, k);
	case V_CSI:
		if (b >= '0' && b <= '9') {
			if (v->nparam == 0) {
				v->nparam = 1;
			}
			uint16_t *p = &v->param[v->nparam - 1];

			if (*p < 1000) {
				*p = (uint16_t)(*p * 10u + (b - '0'));
			}
			return false;
		}
		if (b == ';') {
			if (v->nparam == 0) {
				v->nparam = 1;
			}
			if (v->nparam < 2) {
				v->nparam++;
			}
			return false;
		}
		if (b >= 0x20 && b < 0x40) {
			return false; /* other intermediates/params: ignore */
		}
		v->state = V_GROUND;
		k->mods = xmods(v->param[1]);
		if (b == '~') {
			return tilde_key(v->param[0], k);
		}
		return letter_key(b, k);
	default:
		break;
	}

	if (b == 0x1b) {
		v->state = V_ESC;
		v->last_cr = false;
		return false;
	}
	if ((b == '\n' || b == 0) && v->last_cr) {
		v->last_cr = false;
		return false;
	}
	v->last_cr = (b == '\r');
	if (b == 0) {
		return false;
	}
	k->code = (b == '\n') ? '\r' : b;
	return true;
}

bool vtk_idle(struct vtk *v, struct mc_key *k)
{
	if (v->state == V_ESC) {
		v->state = V_GROUND;
		k->code = 0x1b;
		k->mods = 0;
		return true;
	}
	return false;
}
