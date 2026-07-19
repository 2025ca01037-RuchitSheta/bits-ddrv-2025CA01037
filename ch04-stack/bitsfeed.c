// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "bitsfeed: " fmt

#include <linux/module.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/moduleparam.h>

#include "bitscore.h"

static int nsamples = 5;
module_param(nsamples, int, 0444);
MODULE_PARM_DESC(nsamples, "number of samples to feed into bitscore (1-50, default 5)");

static int __init bitsfeed_init(void)
{
	int i, value;

	if (nsamples < 1 || nsamples > 50) {
		pr_warn_ratelimited("nsamples=%d out of range, clamping to [1,50]\n",
				    nsamples);
		nsamples = clamp(nsamples, 1, 50);
	}

	for (i = 0; i < nsamples; i++) {
		/* derive a pseudo-varying value from the current jiffies */
		value = (int)(jiffies_to_msecs(jiffies + i) % 1000);
		bitscore_add_sample(value);
	}

	pr_info("fed %d samples -> count=%d avg=%d\n",
		nsamples, bitscore_sample_count(), bitscore_sample_avg());

	return 0;
}

static void __exit bitsfeed_exit(void)
{
	pr_info("module unloaded\n");
}

module_init(bitsfeed_init);
module_exit(bitsfeed_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Ruchit Sheta <2025CA01037>");
MODULE_DESCRIPTION("bitsfeed: feeds jiffies-derived samples into bitscore via its exported API");
