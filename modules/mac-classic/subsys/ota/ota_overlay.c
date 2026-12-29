/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * OTA progress box in the top-right screen corner (CONFIG_ZBOOT_OTA_OVERLAY).
 *
 * MCUmgr image-upload notifications update the state; a 500 ms timer
 * repaints the box straight into the frame buffer (mt_draw_bitmap), so it
 * stays visible over the shell, opencode and full-screen games, which may
 * paint over it between two repaints. "OTA 43%" plus a bar while
 * uploading, then "OTA DONE" / "OTA STOP" for a while, then the box is
 * cleared once.
 */

#include <stdint.h>
#include <string.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#include <zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt.h>
#include <zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt_callbacks.h>
#include <mac/mactext.h>

#define BOX_W      72 /* pixels, multiple of 8 */
#define BOX_H      12
#define BOX_X      (512 - BOX_W)
#define BOX_Y      0
#define BAR_X      3
#define BAR_W      (BOX_W - 6)
#define REPAINT_MS 500
#define HOLD_MS    30000 /* keep DONE/STOP visible */

enum ov_state { OV_OFF, OV_UPLOAD, OV_DONE, OV_STOP };

static struct {
	enum ov_state state;
	uint8_t pct;
	int64_t until; /* end of DONE/STOP display */
} ov;

/* Own 5x7 glyphs, bit 4 = leftmost column. */
static const struct {
	char c;
	uint8_t rows[7];
} glyphs[] = {
	{'0', {0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e}},
	{'1', {0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e}},
	{'2', {0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f}},
	{'3', {0x1f, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0e}},
	{'4', {0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02}},
	{'5', {0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e}},
	{'6', {0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e}},
	{'7', {0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
	{'8', {0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e}},
	{'9', {0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c}},
	{'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
	{'O', {0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e}},
	{'T', {0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
	{'A', {0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11}},
	{'D', {0x1e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1e}},
	{'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
	{'E', {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f}},
	{'S', {0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e}},
	{'P', {0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10}},
};

static uint8_t box[BOX_H][BOX_W / 8];

static void px_clear(int x, int y)
{
	box[y][x >> 3] &= (uint8_t)~(0x80U >> (x & 7));
}

static void draw_text(int x, int y, const char *s)
{
	for (; *s != '\0'; s++, x += 6) {
		for (size_t g = 0; g < ARRAY_SIZE(glyphs); g++) {
			if (glyphs[g].c != *s) {
				continue;
			}
			for (int r = 0; r < 7; r++) {
				for (int c = 0; c < 5; c++) {
					if ((glyphs[g].rows[r] & (0x10U >> c)) != 0U) {
						px_clear(x + c, y + r); /* white on black */
					}
				}
			}
			break;
		}
	}
}

static void paint(struct k_work *work)
{
	char txt[12];
	enum ov_state st = ov.state;

	ARG_UNUSED(work);
	if (st == OV_OFF) {
		return;
	}
	if (st != OV_UPLOAD && k_uptime_get() >= ov.until) {
		ov.state = OV_OFF;
		memset(box, 0, sizeof(box)); /* white: clear the corner once */
		(void)mt_draw_bitmap(BOX_X, BOX_Y, BOX_W, BOX_H, &box[0][0]);
		return;
	}
	memset(box, 0xff, sizeof(box));
	if (st == OV_UPLOAD) {
		uint8_t p = ov.pct;

		txt[0] = 'O';
		txt[1] = 'T';
		txt[2] = 'A';
		txt[3] = ' ';
		int i = 4;

		if (p >= 100U) {
			txt[i++] = '1';
		}
		if (p >= 10U) {
			txt[i++] = (char)('0' + (p / 10U) % 10U);
		}
		txt[i++] = (char)('0' + p % 10U);
		txt[i++] = '%';
		txt[i] = '\0';
		draw_text(3, 1, txt);
		for (int x = 0; x < BAR_W * p / 100; x++) {
			px_clear(BAR_X + x, 9);
			px_clear(BAR_X + x, 10);
		}
	} else {
		draw_text(3, 2, st == OV_DONE ? "OTA DONE" : "OTA STOP");
	}
	(void)mt_draw_bitmap(BOX_X, BOX_Y, BOX_W, BOX_H, &box[0][0]);
}

static K_WORK_DEFINE(paint_work, paint);

static void tick(struct k_timer *t)
{
	ARG_UNUSED(t);
	if (ov.state != OV_OFF) {
		k_work_submit(&paint_work);
	}
}

static K_TIMER_DEFINE(ov_timer, tick, NULL);

static enum mgmt_cb_return on_img(uint32_t event, enum mgmt_cb_return prev, int32_t *rc,
				  uint16_t *group, bool *abort_more, void *data, size_t data_size)
{
	ARG_UNUSED(prev);
	ARG_UNUSED(rc);
	ARG_UNUSED(group);
	ARG_UNUSED(abort_more);
	ARG_UNUSED(data_size);

	switch (event) {
	case MGMT_EVT_OP_IMG_MGMT_DFU_STARTED:
		ov.pct = 0U;
		ov.state = OV_UPLOAD;
		break;
	case MGMT_EVT_OP_IMG_MGMT_DFU_CHUNK: {
		const struct img_mgmt_upload_check *chk = data;
		uint64_t total = chk->action->size;
		uint64_t off = chk->req->off;

		if (total > 0U && off != SIZE_MAX) {
			ov.pct = (uint8_t)MIN(100U, off * 100U / total);
		}
		ov.state = OV_UPLOAD;
		break;
	}
	case MGMT_EVT_OP_IMG_MGMT_DFU_PENDING:
		ov.pct = 100U;
		ov.state = OV_DONE;
		ov.until = k_uptime_get() + HOLD_MS;
		break;
	case MGMT_EVT_OP_IMG_MGMT_DFU_STOPPED:
		if (ov.state == OV_UPLOAD) {
			ov.state = OV_STOP;
			ov.until = k_uptime_get() + HOLD_MS;
		}
		break;
	default:
		return MGMT_CB_OK;
	}
	k_work_submit(&paint_work);
	return MGMT_CB_OK;
}

static struct mgmt_callback ov_cb = {
	.callback = on_img,
	.event_id = MGMT_EVT_OP_IMG_MGMT_DFU_STARTED | MGMT_EVT_OP_IMG_MGMT_DFU_CHUNK |
		    MGMT_EVT_OP_IMG_MGMT_DFU_PENDING | MGMT_EVT_OP_IMG_MGMT_DFU_STOPPED,
};

static int ota_overlay_init(void)
{
	mgmt_callback_register(&ov_cb);
	k_timer_start(&ov_timer, K_MSEC(REPAINT_MS), K_MSEC(REPAINT_MS));
	return 0;
}

SYS_INIT(ota_overlay_init, APPLICATION, 95);
