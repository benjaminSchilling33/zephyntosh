/*
 * zephyr-mac - the firmware image for the compact Macs (zephyr-mac.hda) and
 * its native_sim / QEMU test builds.
 *
 * The application is configuration only (prj.conf, boards/<board>.conf): every
 * feature is a subsystem of the mac-classic module, switched on there.
 *
 * With the opencode terminal (subsys/maccon) and the Mac screen shell
 * (CONFIG_MACCON_SHELL) the board boots to the Zephyr shell and `opencode`
 * starts the terminal; with the terminal but no shell (native_sim, QEMU)
 * the terminal starts right away. Without the terminal main() returns and
 * the shell keeps running.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <maccon/maccon.h>

int main(void)
{
#if defined(CONFIG_MACCON_SHELL)
	return maccon_shell_autostart();
#elif defined(CONFIG_MACCON_APP)
	return maccon_run();
#else
	return 0;
#endif
}
