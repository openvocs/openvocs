# -*- Makefile -*-
L_TEST_SOURCES = $(wildcard src/*_test.c)
L_HEADERS      = $(wildcard include/*.h)
L_SOURCES_C    = $(wildcard src/*.c)
L_SOURCES      = $(filter-out $(L_TEST_SOURCES), $(L_SOURCES_C))

include $(OPENVOCS_ROOT)/makefiles/makefile_const.mk

OV_FLAGS       =

# No other library, neither of openvocs nor of somebody else
OV_LIBS        = -L$(OV_LIBDIR)
OV_LIBS       += -l m -pthread

OV_TEST_LIBS  += -l ov_test$(OV_EDITION)
OV_TEST_LIBS  += -l ov_log$(OV_EDITION)
OV_TEST_LIBS  += -l ov_base$(OV_EDITION)
OV_TEST_LIBS  += -l ov_arch$(OV_EDITION)

include $(OPENVOCS_ROOT)/makefiles/makefile_targets.mk
