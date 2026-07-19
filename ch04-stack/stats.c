// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "bitscore: " fmt

#include <linux/module.h>
#include <linux/kernel.h>

#include "bitscore.h"
#include "bitscore_priv.h"

/* bitscore_sample_count() - exported: number of samples currently stored */
int bitscore_sample_count(void)
{
	return bitscore_get_count();
}
EXPORT_SYMBOL_GPL(bitscore_sample_count);

/* bitscore_sample_avg() - exported: integer average of stored samples */
int bitscore_sample_avg(void)
{
	int buf[BITSCORE_MAX_SAMPLES];
	long sum = 0;
	int n, i;

	n = bitscore_get_samples(buf, BITSCORE_MAX_SAMPLES);
	if (n == 0)
		return 0;

	for (i = 0; i < n; i++)
		sum += buf[i];

	return (int)(sum / n);
}
EXPORT_SYMBOL_GPL(bitscore_sample_avg);
