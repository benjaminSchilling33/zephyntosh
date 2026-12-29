/* maccon input backend: console UART bytes (VT100 escapes) -> keys. */
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <maccon/maccon.h>
#include <maccon/vtkeys.h>

#define ESC_TIMEOUT_MS 60

static const struct device *const uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
static struct vtk vt;
static int64_t last_byte_ms;
static bool inited;

void maccon_input_uart_poll(int64_t now_ms)
{
	unsigned char c;
	struct mc_key k;

	if (!inited) {
		vtk_init(&vt);
		inited = true;
	}
	if (!device_is_ready(uart)) {
		return;
	}
	while (uart_poll_in(uart, &c) == 0) {
		last_byte_ms = now_ms;
		if (vtk_feed(&vt, c, &k)) {
			maccon_key_push(k);
		}
	}
	if (now_ms - last_byte_ms >= ESC_TIMEOUT_MS && vtk_idle(&vt, &k)) {
		maccon_key_push(k);
	}
}
