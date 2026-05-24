COMPONENT_NAME = PulseAuth

LIBMCU_ROOT ?= $(firstword $(wildcard ../build/_deps/libmcu-src ../build/_deps/external_libmcu-src))

ifeq ($(LIBMCU_ROOT),)
$(error LIBMCU_ROOT not found in ../build/_deps; run CMake configure first)
endif

SRC_FILES = \
	../src/pulse_auth.c \
	$(LIBMCU_ROOT)/modules/common/src/base64.c \

TEST_SRC_FILES = \
	src/pulse_auth_test.cpp \
	src/test_all.cpp \

INCLUDE_DIRS = \
	$(CPPUTEST_HOME)/include \
	../include \
	$(LIBMCU_ROOT)/modules/metrics/include \
	$(LIBMCU_ROOT)/modules/common/include \
	$(LIBMCU_ROOT)/interfaces/kvstore/include \

CPPUTEST_CPPFLAGS = \
	-include $(abspath $(LIBMCU_ROOT)/modules/metrics/include/libmcu/metrics_overrides.h) \
	-DMETRICS_USER_DEFINES=\"$(abspath ../examples/metrics.def)\"

include runners/MakefileRunner
