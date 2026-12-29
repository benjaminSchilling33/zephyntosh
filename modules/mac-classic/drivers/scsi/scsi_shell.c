/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * scsi scan | inquiry <id> | reset | stats
 */

#include <stdlib.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <mac/scsi.h>

#define SCSI_HOST_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(ncr_5380)

static const struct device *scsi_shell_host(const struct shell *sh)
{
#if DT_NODE_EXISTS(SCSI_HOST_NODE)
	const struct device *dev = DEVICE_DT_GET(SCSI_HOST_NODE);

	if (device_is_ready(dev)) {
		return dev;
	}
#endif
	shell_error(sh, "no SCSI host");
	return NULL;
}

static const char *const scsi_types[] = {
	"disk", "tape", "printer", "processor", "worm", "cdrom", "scanner", "optical",
};

static void print_inq(const struct shell *sh, uint8_t id, const struct scsi_inquiry_data *inq)
{
	uint8_t t = inq->peripheral & 0x1f;

	shell_print(sh, "  %u: %-8s %-16s %-4s  type %02x (%s)", id, inq->vendor, inq->product,
		    inq->revision, t, t < ARRAY_SIZE(scsi_types) ? scsi_types[t] : "?");
}

static int cmd_scan(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *host = scsi_shell_host(sh);

	if (host == NULL) {
		return -ENODEV;
	}
	for (int id = 0; id < 8; id++) {
		struct scsi_inquiry_data inq;
		int ret;

		if (id == scsi_host_id(host)) {
			shell_print(sh, "  %d: (host)", id);
			continue;
		}
		ret = scsi_inquiry(host, id, &inq);
		if (ret == 0) {
			print_inq(sh, id, &inq);
		} else if (ret != -ENODEV) {
			shell_print(sh, "  %d: error %d", id, ret);
		}
	}
	return 0;
}

static int cmd_inquiry(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *host = scsi_shell_host(sh);
	struct scsi_inquiry_data inq;
	int id = atoi(argv[1]);
	int ret;

	if (host == NULL) {
		return -ENODEV;
	}
	ret = scsi_inquiry(host, id, &inq);
	if (ret < 0) {
		shell_error(sh, "id %d: %d", id, ret);
		return ret;
	}
	print_inq(sh, id, &inq);
	return 0;
}

static int cmd_reset(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *host = scsi_shell_host(sh);

	return host ? scsi_bus_reset(host) : -ENODEV;
}

static int cmd_stats(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *host = scsi_shell_host(sh);
	const struct scsi_host_stats *s;

	if (host == NULL) {
		return -ENODEV;
	}
	s = scsi_host_get_stats(host);
	shell_print(sh, "commands %u sel_timeouts %u arb_lost %u phase_errors %u timeouts %u "
		    "resets %u check_conditions %u",
		    s->commands, s->sel_timeouts, s->arb_lost, s->phase_errors, s->timeouts,
		    s->bus_resets, s->check_conditions);
	return 0;
}

#define BENCH_BLK   512U
#define BENCH_CHUNK 8U

static int bench_rw10(const struct device *host, uint8_t id, bool wr, uint32_t lba, void *buf)
{
	uint8_t cdb[10] = {wr ? 0x2a : 0x28, 0, lba >> 24, lba >> 16, lba >> 8, lba, 0, 0,
			   BENCH_CHUNK, 0};
	size_t moved = 0;
	int ret = scsi_simple_cmd(host, id, cdb, sizeof(cdb), wr ? SCSI_DIR_OUT : SCSI_DIR_IN,
				  buf, BENCH_CHUNK * BENCH_BLK, &moved);

	if (ret == 0 && moved != BENCH_CHUNK * BENCH_BLK) {
		ret = -EIO;
	}
	return ret;
}

/*
 * scsi bench <id> [blocks] [w]: time READ(10) of @blocks 512-byte blocks
 * from LBA 0 in 4 KB commands. With "w", each chunk is read and then
 * written back unchanged, and only the WRITE(10) commands are timed.
 */
static int cmd_bench(const struct shell *sh, size_t argc, char **argv)
{
	static uint8_t buf[BENCH_CHUNK * BENCH_BLK];
	const struct device *host = scsi_shell_host(sh);
	int id = atoi(argv[1]);
	uint32_t blocks = argc > 2 ? strtoul(argv[2], NULL, 0) : 128U;
	bool wr = argc > 3 && argv[3][0] == 'w';
	uint32_t cyc = 0, bytes, clk_per_byte;
	uint64_t bps;

	if (host == NULL) {
		return -ENODEV;
	}
	blocks = MAX(ROUND_UP(blocks, BENCH_CHUNK), BENCH_CHUNK);
	for (uint32_t lba = 0; lba < blocks; lba += BENCH_CHUNK) {
		uint32_t t0;
		int ret;

		if (wr) {
			ret = bench_rw10(host, id, false, lba, buf);
			if (ret < 0) {
				shell_error(sh, "read lba %u: %d", lba, ret);
				return ret;
			}
		}
		t0 = k_cycle_get_32();
		ret = bench_rw10(host, id, wr, lba, buf);
		cyc += k_cycle_get_32() - t0;
		if (ret < 0) {
			shell_error(sh, "%s lba %u: %d", wr ? "write" : "read", lba, ret);
			return ret;
		}
	}
	bytes = blocks * BENCH_BLK;
	cyc = MAX(cyc, 1U);
	bps = (uint64_t)bytes * sys_clock_hw_cycles_per_sec() / cyc;
	/* CPU clocks per byte, assuming the 68000 at 10 VIA clocks (Mac) */
	clk_per_byte = (uint32_t)((uint64_t)cyc * 10U / bytes);
	shell_print(sh, "%s %u bytes in %u cycles: %u B/s, ~%u CPU clk/byte",
		    wr ? "write" : "read", bytes, cyc, (uint32_t)bps, clk_per_byte);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(scsi_cmds,
	SHELL_CMD_ARG(bench, NULL, "bench <id> [blocks] [w]: time READ(10)/WRITE(10) from LBA 0",
		      cmd_bench, 2, 2),
	SHELL_CMD(scan, NULL, "INQUIRY all IDs", cmd_scan),
	SHELL_CMD_ARG(inquiry, NULL, "inquiry <id>", cmd_inquiry, 2, 0),
	SHELL_CMD(reset, NULL, "reset the SCSI bus", cmd_reset),
	SHELL_CMD(stats, NULL, "host statistics", cmd_stats),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(scsi, &scsi_cmds, "SCSI host commands", NULL);
