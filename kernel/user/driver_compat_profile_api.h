#ifndef OS_USER_DRIVER_COMPAT_PROFILE_API_H
#define OS_USER_DRIVER_COMPAT_PROFILE_API_H

#include "driver_compat_linux_shims.h"

/* A package may provide a strong definition to add audited ABI shims. */
const driver_compat_linux_shim_export_t *
driver_compat_linux_profile_exports(uint32_t *count_out);

#endif
