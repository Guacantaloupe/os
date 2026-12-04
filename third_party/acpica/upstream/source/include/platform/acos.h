/******************************************************************************
 * ACPICA platform definitions for this freestanding OS port.
 * SPDX-License-Identifier: BSD-3-Clause
 *****************************************************************************/

#ifndef __ACOS_H__
#define __ACOS_H__

#define ACPI_USE_LOCAL_CACHE
#define ACPI_USE_NATIVE_DIVIDE
#define USE_NATIVE_ALLOCATE_ZEROED
#define ACPI_MUTEX_TYPE ACPI_BINARY_SEMAPHORE

#endif /* __ACOS_H__ */
