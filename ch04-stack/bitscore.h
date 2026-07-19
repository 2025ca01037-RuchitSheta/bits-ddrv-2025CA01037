/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _BITSCORE_H
#define _BITSCORE_H

/* Public API exported by bitscore.ko (core.o + stats.o) */
int bitscore_add_sample(int value);
int bitscore_sample_count(void);
int bitscore_sample_avg(void);

#endif /* _BITSCORE_H */
