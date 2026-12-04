#   SPDX-License-Identifier: BSD-3-Clause

ENV_CFLAGS += -I$(SPDK_ROOT_DIR)/../../kernel/user
ENV_CXXFLAGS += -I$(SPDK_ROOT_DIR)/../../kernel/user
ENV_LIBS += -pthread
