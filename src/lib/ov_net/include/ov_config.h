/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_config.h
        @author         Markus Töpfer
        @author         Michael Beer

        @date           2020-03-11

        Basic functions for config loading and access.

        ------------------------------------------------------------------------
*/
#ifndef ov_config_h
#define ov_config_h

#include <ov_value/ov_value.h>
#include "ov_socket.h"
#include <ov_base/ov_version.h>

/** Sentinel returned by ov_config_path_from_command_line when -v was passed. */
extern const char *VERSION_REQUEST_ONLY;

/** Returned by ov_config_path_from_command_line for a command line it does
 * not understand - not to be run with any config then. ov_config_load
 * refuses it. */
extern const char *OV_CONFIG_ARGS_INVALID;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Return the default configuration file path for the given application name.
 *
 * The path is in a buffer of the calling thread: valid until the next call
 * of this thread, not to be freed. Copy it to keep it.
 *
 * @return NULL for no name, one longer than 30 bytes, or one which is no name
 *         of a file (empty, ".", "..", with '/')
 */
char const *ov_config_default_config_file_for(char const *app_name);

/*----------------------------------------------------------------------------*/

/**
        Load some config from a path. The ending of the file name (upper or
        lower case) tells the format:

                .json           JSON
                .toml           TOML
                any other       YAML, as well as a name without ending

        @param path     (mandatory) path to the config file

        @returns an object, NULL on error (logged), or if the file contains
                 something else
*/
ov_value *ov_config_load(const char *path);

/*---------------------------------------------------------------------------*/

/**
        Parse -c out of command line args.

        If -v was set, the version will be printed to stderr

        getopt is used internally: its state (optind, ...) is reset first,
        so it may be called more than once, and after getopt was used
        elsewhere. Not thread safe (getopt is not).

        @param argc     number of args
        @param argv     array of args

        @return path set over -c OR NULL without -c,
                VERSION_REQUEST_ONLY for -v,
                OV_CONFIG_ARGS_INVALID for unknown options, -c without
                a path or arguments which are no options (usage printed)
*/
const char *ov_config_path_from_command_line(size_t argc, char **argv);

/*---------------------------------------------------------------------------*/

/**
        Parse for -c for config path and load the config file provided
        (see ov_config_load for its format).
        Prints the version if -v is identified.

        getopt is used internally, see ov_config_path_from_command_line.

        Combination of
        @see ov_config_path_from_command_line and
        @see ov_config_load

        @note other options MAY not be added, but you MAY use some
        custom options within the config loaded

        @param argc     number of args
        @param argv     array of args
*/
ov_value *ov_config_from_command_line(size_t argc, char *argv[]);

/*----------------------------------------------------------------------------*/

/** Read a double config value for key, or return default_val if absent or invalid. */
double ov_config_double_or_default(ov_value const *jval, char const *key,
                                   double default_val);

/** Read a uint32_t config value for key, or return default_val if absent or invalid. */
uint32_t ov_config_u32_or_default(ov_value const *jval, char const *key,
                                  uint32_t default_val);

/** Read a uint64_t config value for key, or return default_val if absent or invalid. */
uint64_t ov_config_u64_or_default(ov_value const *jval, char const *key,
                                  uint64_t default_val);

/** Read a boolean config value for key, or return default_val if absent or invalid. */
bool ov_config_bool_or_default(ov_value const *jval, char const *key,
                               bool default_val);

/*----------------------------------------------------------------------------*/

/** Read an ov_socket_configuration for key, or return default_socket if absent or invalid. */
ov_socket_configuration ov_config_socket_configuration_or_default(
    ov_value const *jcfg, char const *key,
    ov_socket_configuration default_socket);

/*----------------------------------------------------------------------------*/

#endif /* ov_config_h */
