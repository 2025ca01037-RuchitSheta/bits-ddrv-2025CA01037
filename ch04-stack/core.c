// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "bitscore: " fmt

#include <linux/module.h>
#include <linux/init.h>
#include <linux/mutex.h>
#include <linux/minmax.h>

#include "bitscore.h"
#include "bitscore_priv.h"

static int samples[BITSCORE_MAX_SAMPLES];
static int sample_count;
static int sample_head;
static DEFINE_MUTEX(bitscore_lock);

/*
 * bitscore_add_sample() - store one sample in the in-kernel ring buffer.
 * Exported so that dependent modules (e.g. bitsfeed) can feed data in.
 */
int bitscore_add_sample(int value)
{
	mutex_lock(&bitscore_lock);

	samples[sample_head] = value;
	sample_head = (sample_head + 1) % BITSCORE_MAX_SAMPLES;

	if (sample_count < BITSCORE_MAX_SAMPLES)
		sample_count++;

	mutex_unlock(&bitscore_lock);

	return 0;
}
EXPORT_SYMBOL_GPL(bitscore_add_sample);

/*
 * bitscore_get_samples() - internal helper used by stats.c to read out
 * a private copy of the current samples under the lock.
 */
int bitscore_get_samples(int *buf, int max)
{
	int n;

	mutex_lock(&bitscore_lock);
	n = min(sample_count, max);
	memcpy(buf, samples, n * sizeof(int));
	mutex_unlock(&bitscore_lock);

	return n;
}

/* bitscore_get_count() - internal helper, protected read of sample_count */
int bitscore_get_count(void)
{
	int c;

	mutex_lock(&bitscore_lock);
	c = sample_count;
	mutex_unlock(&bitscore_lock);

	return c;
}

static int __init bitscore_init(void)
{
	pr_info("module loaded (max_samples=%d)\n", BITSCORE_MAX_SAMPLES);
	return 0;
}

static void __exit bitscore_exit(void)
{
	pr_info("module unloaded\n");
}

module_init(bitscore_init);
module_exit(bitscore_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Ruchit Sheta <2025CA01037>");
MODULE_DESCRIPTION("bitscore: in-kernel sample store with exported API");
