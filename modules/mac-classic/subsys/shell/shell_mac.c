/*
 * Zephyr shell backend for the compact Macintosh: output on the built-in
 * screen (mactext console, which understands the VT100 subset the shell
 * uses), input from the ADB keyboard (Zephyr input subsystem).
 *
 * Keys -> bytes: printable ASCII, Return '\r', Delete 0x08, Tab, Esc,
 * Control-<key> control characters, Command-. = Ctrl-C (0x03), arrows /
 * Home / End as VT100 sequences (history and cursor movement).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/input/input.h>
#include <zephyr/input/input_adb.h>
#include <zephyr/shell/shell.h>
#include <zephyr/logging/log.h>

#include <mac/bootinfo.h>
#include <mac/mactext.h>
#ifdef CONFIG_NETWORKING
#include <zephyr/net/net_if.h>
#endif
#include <mac/shell_mac.h>

struct shell_mac {
	shell_transport_handler_t handler;
	void *context;
};

static struct shell_mac mac_tr;
static struct mac_keymap_state kst;
static volatile bool suspended;
static bool ready;

/* keyboard bytes for the shell thread (single producer, single consumer) */
static uint8_t rx_buf[CONFIG_SHELL_MAC_RX_RING_SIZE];
static size_t rx_head, rx_tail;
static struct k_spinlock rx_lock;

static void rx_put(const char *s, size_t n)
{
	k_spinlock_key_t key = k_spin_lock(&rx_lock);

	for (size_t i = 0; i < n; i++) {
		size_t next = (rx_head + 1) % sizeof(rx_buf);

		if (next == rx_tail) {
			break; /* full: drop */
		}
		rx_buf[rx_head] = (uint8_t)s[i];
		rx_head = next;
	}
	k_spin_unlock(&rx_lock, key);
}

static void key_cb(struct input_event *evt, void *user_data)
{
	char buf[4];
	size_t n = 0;
	int32_t r;
	int ch;

	ARG_UNUSED(user_data);
	if (evt->type != INPUT_EV_KEY) {
		return;
	}
	/* Track modifiers even while suspended, so they are right on resume. */
	if (mac_keymap_update(&kst, evt->code, evt->value) || evt->value == 0) {
		return;
	}
	if (suspended || !ready) {
		return;
	}
	if (mac_keymap_is_cancel(&kst, evt->code)) {
		buf[n++] = 0x03;
	} else {
		r = mac_keymap_translate(&kst, evt->code);
		if (r < 0) {
			return;
		}
		ch = r & MAC_KEYMAP_CHAR_MASK;
		if ((r & MAC_KEYMAP_CMD) && ch < 0x100) {
			return; /* Command chords are not shell input */
		}
		switch (ch) {
		case MAC_KEY_UP:
			n = 3; memcpy(buf, "\033[A", 3);
			break;
		case MAC_KEY_DOWN:
			n = 3; memcpy(buf, "\033[B", 3);
			break;
		case MAC_KEY_RIGHT:
			n = 3; memcpy(buf, "\033[C", 3);
			break;
		case MAC_KEY_LEFT:
			n = 3; memcpy(buf, "\033[D", 3);
			break;
		case MAC_KEY_HOME:
			buf[n++] = 0x01; /* Ctrl-A */
			break;
		case MAC_KEY_END:
			buf[n++] = 0x05; /* Ctrl-E */
			break;
		default:
			if (ch < 0x80) {
				buf[n++] = (char)ch;
			}
			break;
		}
	}
	if (n == 0) {
		return;
	}
	rx_put(buf, n);
	mac_tr.handler(SHELL_TRANSPORT_EVT_RX_RDY, mac_tr.context);
}

INPUT_CALLBACK_DEFINE(NULL, key_cb, NULL);

static int init(const struct shell_transport *transport, const void *config,
		shell_transport_handler_t evt_handler, void *context)
{
	struct shell_mac *sm = transport->ctx;

	ARG_UNUSED(config);
	sm->handler = evt_handler;
	sm->context = context;
	ready = true;
	return 0;
}

static int uninit(const struct shell_transport *transport)
{
	ARG_UNUSED(transport);
	ready = false;
	return 0;
}

static int enable(const struct shell_transport *transport, bool blocking)
{
	ARG_UNUSED(transport);
	ARG_UNUSED(blocking);
	return 0;
}

static int write(const struct shell_transport *transport, const void *data, size_t length,
		 size_t *cnt)
{
	struct shell_mac *sm = transport->ctx;

	if (!suspended) {
		mt_write(data, length);
	}
	*cnt = length;
	sm->handler(SHELL_TRANSPORT_EVT_TX_RDY, sm->context);
	return 0;
}

static int read(const struct shell_transport *transport, void *data, size_t length, size_t *cnt)
{
	k_spinlock_key_t key = k_spin_lock(&rx_lock);

	ARG_UNUSED(transport);
	uint8_t *d = data;
	size_t n = 0;

	while (n < length && rx_tail != rx_head) {
		d[n++] = rx_buf[rx_tail];
		rx_tail = (rx_tail + 1) % sizeof(rx_buf);
	}
	*cnt = n;
	k_spin_unlock(&rx_lock, key);
	return 0;
}

static const struct shell_transport_api shell_mac_transport_api = {
	.init = init,
	.uninit = uninit,
	.enable = enable,
	.write = write,
	.read = read,
};

static struct shell_transport shell_transport_mac = {
	.api = &shell_mac_transport_api,
	.ctx = &mac_tr,
};

SHELL_DEFINE(shell_mac, CONFIG_SHELL_MAC_PROMPT, &shell_transport_mac,
	     CONFIG_SHELL_MAC_LOG_MESSAGE_QUEUE_SIZE, CONFIG_SHELL_MAC_LOG_MESSAGE_QUEUE_TIMEOUT,
	     SHELL_FLAG_OLF_CRLF);

const struct shell *shell_backend_mac_get_ptr(void)
{
	return &shell_mac;
}

void shell_mac_suspend(bool suspend)
{
	k_spinlock_key_t key = k_spin_lock(&rx_lock);

	rx_head = rx_tail = 0;
	k_spin_unlock(&rx_lock, key);
	if (!suspend) {
		/* Back from a full-screen program: clean screen, printk on it. */
		mt_set_region(0, MT_ROWS - 1);
		mt_set_attr(MT_ATTR_NORMAL);
		mt_clear();
		mt_goto(0, 0);
		mt_cursor_show(true);
		mt_console_attach(true);
	}
	suspended = suspend;
}

bool shell_mac_suspended(void)
{
	return suspended;
}

/* A few lines about the machine before the first prompt. */
static void boot_summary(void)
{
	const struct zboot_info *bi = mac_bootinfo();

	if (bi != NULL) {
		printk("%s: %u KB RAM, ROM %04x, booted by ZBoot v%u from SCSI ID %u\n",
		       CONFIG_BOARD, bi->memtop / 1024U, bi->rom_version, bi->loader_version,
		       bi->boot_scsi_id);
	} else {
		printk("%s (no ZBoot boot info)\n", CONFIG_BOARD);
	}
#ifdef CONFIG_NETWORKING
	struct net_if *iface = net_if_get_default();

	if (iface != NULL) {
		struct net_linkaddr *ll = net_if_get_link_addr(iface);

		if (ll != NULL && ll->len == 6) {
#if defined(CONFIG_MAC_NET_STATIC_IPV4)
			printk("eth0: DaynaPORT %02x:%02x:%02x:%02x:%02x:%02x, static IPv4 %s/%s"
			       " gw %s\n",
			       ll->addr[0], ll->addr[1], ll->addr[2], ll->addr[3], ll->addr[4],
			       ll->addr[5], CONFIG_MAC_NET_STATIC_IPV4_ADDR,
			       CONFIG_MAC_NET_STATIC_IPV4_NETMASK,
			       sizeof(CONFIG_MAC_NET_STATIC_IPV4_GW) > 1U ?
			       CONFIG_MAC_NET_STATIC_IPV4_GW : "-");
#else
			printk("eth0: DaynaPORT %02x:%02x:%02x:%02x:%02x:%02x, DHCPv4 started "
			       "('net iface' shows the lease)\n",
			       ll->addr[0], ll->addr[1], ll->addr[2], ll->addr[3], ll->addr[4],
			       ll->addr[5]);
#endif
		}
	}
#endif
}

static int shell_mac_start(void)
{
	static const struct shell_backend_config_flags cfg_flags = {
		.insert_mode = 0,
		.echo = 1,
		.obscure = 0,
		.mode_delete = 1,
		.use_colors = 0, /* 1-bit screen */
		.use_vt100 = 1,
	};
	bool log_backend = CONFIG_SHELL_MAC_INIT_LOG_LEVEL > 0;
	uint32_t level = (CONFIG_SHELL_MAC_INIT_LOG_LEVEL > LOG_LEVEL_DBG) ?
			 CONFIG_LOG_MAX_LEVEL : CONFIG_SHELL_MAC_INIT_LOG_LEVEL;

	boot_summary();
	printk("%s\n", CONFIG_SHELL_MAC_BANNER);
	/* The text console starts with the cursor hidden; the shell needs it. */
	mt_cursor_show(true);
	return shell_init(&shell_mac, NULL, cfg_flags, log_backend, level);
}

/* APPLICATION level: after the "*** Booting Zephyr" banner (POST_KERNEL). */
SYS_INIT(shell_mac_start, APPLICATION, 99);
