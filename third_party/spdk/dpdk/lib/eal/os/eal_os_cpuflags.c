/* SPDX-License-Identifier: BSD-3-Clause */

#include <errno.h>
#include <string.h>
#include <sys/auxv.h>

#include <rte_cpuflags.h>

unsigned long
rte_cpu_getauxval(unsigned long type)
{
	errno = 0;
	return getauxval(type);
}

int
rte_cpu_strcmp_auxval(unsigned long type, const char *str)
{
	unsigned long value;

	errno = 0;
	value = getauxval(type);
	if (value == 0 && errno != 0)
		return 0;
	return strcmp((const char *)value, str);
}
