// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ve_probe - sanity checker for the sunxi Cedar VE driver
 *
 * Opens /dev/cedar_dev, asks for the environment, maps the register block and
 * prints the IC version, VE_MODE, encoder status and the VE clock.
 *
 * Build:  make -C tools
 * Use:    sudo tools/ve_probe [/dev/cedar_dev]
 *
 * The ioctl numbers are the plain integers used by the Allwinner driver
 * (they are not _IOC-encoded).
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#define DEV_DEFAULT      "/dev/cedar_dev"

#define IOCTL_GET_ENV_INFO 0x101
#define IOCTL_SET_VE_FREQ  0x107

/* offset that maps the MACC / VE register block */
#define MACC_REGS_OFFSET   0x0F000000UL
#define MACC_REGS_SIZE     0x1000

struct cedarv_env_infomation_compat {
	uint32_t phymem_start;
	uint32_t phymem_total_size;
	uint32_t address_macc;
};

static uint32_t rd(volatile uint8_t *base, unsigned int off)
{
	return *(volatile uint32_t *)(base + off);
}

int main(int argc, char **argv)
{
	const char *dev = argc > 1 ? argv[1] : DEV_DEFAULT;
	struct cedarv_env_infomation_compat env;
	volatile uint8_t *regs;
	int fd, rate;
	uint32_t ic_f0, ic_e0, ver;
	char name[64] = "";

	fd = open(dev, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", dev, strerror(errno));
		return 1;
	}

	memset(&env, 0, sizeof(env));
	if (ioctl(fd, IOCTL_GET_ENV_INFO, &env) < 0) {
		fprintf(stderr, "IOCTL_GET_ENV_INFO: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	printf("device      : %s\n", dev);
	printf("env.start   : 0x%08x\n", env.phymem_start);
	printf("env.size    : %u MiB\n", env.phymem_total_size >> 20);
	printf("env.macc    : 0x%08x\n", env.address_macc);

	/* ask for the documented 360 MHz encoder clock */
	rate = ioctl(fd, IOCTL_SET_VE_FREQ, 360);
	if (rate > 0)
		printf("ve clock    : %d Hz\n", rate);

	regs = mmap(NULL, MACC_REGS_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
		    fd, MACC_REGS_OFFSET);
	if (regs == MAP_FAILED) {
		fprintf(stderr, "mmap(%#lx): %s\n", MACC_REGS_OFFSET,
			strerror(errno));
		close(fd);
		return 1;
	}

	ic_f0 = rd(regs, 0xf0);
	ic_e0 = rd(regs, 0xe0);

	/*
	 * H5 reports 0x1718: the IC version is the upper 16 bits of 0xf0
	 * (0x17180040 on this part, low half is a revision). Some parts
	 * expose it at 0xe0 instead.
	 */
	ver = ((ic_f0 ? ic_f0 : ic_e0) >> 16) & 0xffff;
	printf("ic version  : 0x%04x (0xf0=0x%08x 0xe0=0x%08x)\n",
	       ver, ic_f0, ic_e0);
	printf("ve mode     : 0x%08x\n", rd(regs, 0x00));
	printf("enc status  : 0x%08x\n", rd(regs, 0xb00 + 0x1c));
	printf("enc bit len : %u bits\n", rd(regs, 0xb00 + 0x90));

	/* clock name is informative only */
	if (rate > 0)
		snprintf(name, sizeof(name), "%d MHz", rate / 1000000);
	printf("summary     : VE 0x%04x, %s\n", ver,
	       name[0] ? name : "clock not reported");

	munmap((void *)regs, MACC_REGS_SIZE);
	close(fd);
	return 0;
}
