/* native_sim command line options for maccon:
 *   --maccon-server=<host>  --maccon-port=<n>  --maccon-term=stream|ansi
 *   --maccon-noconnect
 */
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include "soc.h"
#include "cmdline.h"
#include <maccon/maccon.h>

static char *opt_server;
static char *opt_port;
static char *opt_term;
static bool opt_noconnect;

static void apply(char *argv, int offset)
{
	ARG_UNUSED(argv);
	ARG_UNUSED(offset);
	if (opt_server) {
		strncpy(maccon_cfg.server, opt_server, sizeof(maccon_cfg.server) - 1);
	}
	if (opt_port) {
		maccon_cfg.port = (uint16_t)atoi(opt_port);
	}
	if (opt_term) {
		maccon_cfg.term = strcmp(opt_term, "ansi") == 0 ? MACCON_TERM_ANSI
								: MACCON_TERM_STREAM;
	}
	if (opt_noconnect) {
		maccon_cfg.autoconnect = false;
	}
}

static void maccon_args(void)
{
	static struct args_struct_t args[] = {
		{.option = "maccon-server", .name = "host", .type = 's', .dest = &opt_server,
		 .call_when_found = apply, .descript = "macterm server address"},
		{.option = "maccon-port", .name = "port", .type = 's', .dest = &opt_port,
		 .call_when_found = apply, .descript = "macterm TCP port"},
		{.option = "maccon-term", .name = "stream|ansi", .type = 's', .dest = &opt_term,
		 .call_when_found = apply, .descript = "console terminal backend"},
		{.is_switch = true, .option = "maccon-noconnect", .type = 'b',
		 .dest = &opt_noconnect, .call_when_found = apply,
		 .descript = "do not connect automatically"},
		ARG_TABLE_ENDMARKER,
	};

	native_add_command_line_opts(args);
}

NATIVE_TASK(maccon_args, PRE_BOOT_1, 50);
