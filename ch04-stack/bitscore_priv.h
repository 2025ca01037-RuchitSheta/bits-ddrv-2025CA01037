/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _BITSCORE_PRIV_H
#define _BITSCORE_PRIV_H

/*
 * Internal helpers shared between core.c and stats.c only.
 * These are NOT exported outside bitscore.ko.
 */
#define BITSCORE_MAX_SAMPLES 128

int bitscore_get_samples(int *buf, int max);
int bitscore_get_count(void);

#endif /* _BITSCORE_PRIV_H */
