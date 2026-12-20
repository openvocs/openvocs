# -*- Makefile -*-


#-----------------------------------------------------------------------------

OV_EDITION            := 2

#-----------------------------------------------------------------------------
OV_VERSION_BUILD_ID_FILE := $(OPENVOCS_ROOT)/.ov_build_id.txt

OV_VERSION_MAJOR      := 4
OV_VERSION_MINOR      := 5
OV_VERSION_PATCH      := 7
OV_VERSION            := $(OV_VERSION_MAJOR).$(OV_VERSION_MINOR).$(OV_VERSION_PATCH)
OV_VERSION_HEX        := $(shell printf "%02i%02i%02i\n" $(OV_VERSION_MAJOR) $(OV_VERSION_MINOR) $(OV_VERSION_PATCH))
OV_VERSION_BUILD_ID   := $(shell [ ! -e $(OV_VERSION_BUILD_ID_FILE) ] && echo 0 > $(OV_VERSION_BUILD_ID_FILE); cat $(OV_VERSION_BUILD_ID_FILE))
# Reproducible builds: the date is the one of SOURCE_DATE_EPOCH
# (https://reproducible-builds.org/specs/source-date-epoch/), else of the last
# commit, in UTC - not the time of the build, which made each build another one
OV_SOURCE_DATE_EPOCH  := $(or $(SOURCE_DATE_EPOCH),$(shell git log -1 --format=%ct 2>/dev/null),$(shell date +%s))
OV_VERSION_BUILD_DATE := $(shell date -u -d @$(OV_SOURCE_DATE_EPOCH) '+%Y.%m.%d_%H:%M:%S' 2>/dev/null || date -u -r $(OV_SOURCE_DATE_EPOCH) '+%Y.%m.%d_%H:%M:%S')
OV_VERSION_COMPILER   := $(shell echo $(CC) && $(CC) -dumpversion)
OV_VERSION_COMMIT_ID  := $(shell git log --format="%H" -n 1)



#-----------------------------------------------------------------------------
