/*
 * Shell commands `opencode [host [port]]` and its alias `maccon`: run the
 * macterm console full screen, then give the screen back to the shell.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

#include <maccon/maccon.h>
#ifdef CONFIG_SHELL_BACKEND_MAC
#include <mac/shell_mac.h>
#endif

static int cmd_opencode(const struct shell *sh, size_t argc, char **argv)
{
	if (argc >= 2) {
		strncpy(maccon_cfg.server, argv[1], sizeof(maccon_cfg.server) - 1);
		maccon_cfg.server[sizeof(maccon_cfg.server) - 1] = '\0';
	}
	if (argc >= 3) {
		long port = strtol(argv[2], NULL, 10);

		if (port < 1 || port > 65535) {
			shell_error(sh, "bad port %s", argv[2]);
			return -EINVAL;
		}
		maccon_cfg.port = (uint16_t)port;
	}
	maccon_cfg.autoconnect = true;
	shell_print(sh, "opencode via macterm at %s:%u (Cmd-Q or :quit returns here)",
		    maccon_cfg.server, maccon_cfg.port);
#ifdef CONFIG_SHELL_BACKEND_MAC
	if (sh == shell_backend_mac_get_ptr()) {
		k_msleep(100);
		shell_mac_suspend(true);
		(void)maccon_run();
		shell_mac_suspend(false);
		shell_print(sh, "back in the shell - 'opencode' reconnects, 'help' lists commands");
		return 0;
	}
#endif
	shell_error(sh, "opencode runs on the Mac screen shell only");
	return -ENOTSUP;
}

SHELL_CMD_ARG_REGISTER(opencode, NULL,
		       "Start the opencode remote terminal (macterm): opencode [host [port]]",
		       cmd_opencode, 1, 2);
SHELL_CMD_ARG_REGISTER(maccon, NULL, "Alias of opencode", cmd_opencode, 1, 2);

#if CONFIG_MACCON_SHELL_AUTOSTART_S > 0
static void autostart_fn(struct k_work *w)
{
	ARG_UNUSED(w);
#ifdef CONFIG_SHELL_BACKEND_MAC
	(void)shell_execute_cmd(shell_backend_mac_get_ptr(), "opencode");
#endif
}
#endif

int maccon_shell_autostart(void)
{
#if CONFIG_MACCON_SHELL_AUTOSTART_S > 0
	/* Typed into the shell so it runs in the shell thread like by hand. */
	k_msleep(CONFIG_MACCON_SHELL_AUTOSTART_S * 1000);
	autostart_fn(NULL);
#endif
	return 0;
}
