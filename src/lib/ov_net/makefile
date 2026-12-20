# -*- Makefile -*-
L_TEST_SOURCES = $(wildcard **/**/*_test.c **/*_test.c *_test.c)
L_TEST_IF_SRC  = $(wildcard **/**/*_test_interface.c **/*_test_interface.c) \
                 src/ov_mc_test_common.c src/ov_test_event_loop.c src/ov_test_net.c
L_HEADERS      = $(wildcard include/*.h)
L_SOURCES_C    = $(wildcard **/**/*.c **/*.c *.c)
L_SOURCES      = $(filter-out $(L_TEST_SOURCES) $(L_TEST_IF_SRC), $(L_SOURCES_C))

include $(OPENVOCS_ROOT)/makefiles/makefile_const.mk

OV_FLAGS       =

OV_LIBS        = -L$(OV_LIBDIR)
OV_LIBS       += -l ov_value$(OV_EDITION)
OV_LIBS       += -l ov_base$(OV_EDITION)
OV_LIBS       += -l ov_arch$(OV_EDITION)
OV_LIBS       += -l ov_log$(OV_EDITION)
OV_TEST_LIBS  += -l ov_test$(OV_EDITION)
OV_LIBS       += -l m -pthread -ldl

include $(OPENVOCS_ROOT)/makefiles/makefile_targets.mk
