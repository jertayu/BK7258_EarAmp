SDK_DIR ?= $(abspath ../bk_avdk_smp)
export BK7258_SDK_DIR := $(abspath $(SDK_DIR))

PROJECT_MAKE_FILE := $(BK7258_SDK_DIR)/tools/build_tools/build_files/project_main.mk
ifeq ($(wildcard $(PROJECT_MAKE_FILE)),)
    $(error Set SDK_DIR to the Armino SMP release/v3.1.1.9 checkout)
endif
include $(PROJECT_MAKE_FILE)
