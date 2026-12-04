#   SPDX-License-Identifier: BSD-3-Clause

SPDK_ROOT_DIR := $(abspath $(CURDIR)/../..)
include $(SPDK_ROOT_DIR)/mk/spdk.common.mk

SO_VER := 1
SO_MINOR := 0
C_SRCS = env.c $(SPDK_ROOT_DIR)/../../kernel/user/spdk_os_dma.c
LIBNAME = env_os
SPDK_MAP_FILE = $(abspath $(CURDIR)/spdk_env_os.map)

include $(SPDK_ROOT_DIR)/mk/spdk.lib.mk
