/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_LOG_CONFIG_H
#define OV_LOG_CONFIG_H
/*----------------------------------------------------------------------------*/

#include "ov_value.h"
#include <ov_log/ov_log.h>
#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*----------------------------------------------------------------------------*/

/**
 * For the JSON format accepted, see ov_config_log_from_value.
 *
 * The output is stderr if the log file cannot be opened, the error is logged.
 * The caller owns the filehandle (unless stdout/stderr) and the rotation path.
 */
ov_log_output ov_log_output_from_value(ov_value const *jval);

/*----------------------------------------------------------------------------*/

/**
 * Configures logger from JSON.
 *
 * Beware: Subsequent calls will overwrite what is specified, but the
 * logger will not be reset, meaning that if there are outputs for modules/funcs
 * already defined that are not being overwritten here, they will be
 * kept in place.
 *
 * Config looks like
 *
 * {
 *
 *    "systemd" : true,
 *    "file" : {
 *         "file" : "/tmp/log",
 *         "messages_per_file" : 10000,
 *         "num_files" : 4
 *    },
 *    "level" : warning,
 *
 *    "custom" : {
 *
 *        "ov_config_log.c" : {
 *
 *            "file" : "/tmp/ov_config_log.c",
 *            "systemd" : false,
 *            "level" : debug
 *
 *        },
 *
 *        "ov_ssid_translation_table.c" : {
 *
 *            "sytemd" : true,
 *            "level" : warning,
 *
 *            "functions" : {
 *
 *                "ov_ssid_translation_table_unlock" : {
 *
 *                    "systemd" true,
 *                    "level" : debug,
 *
 *                },
 *
 *                "ov_ssid_translation_table_get_empty" : {
 *
 *                    "systemd" true,
 *                    "level" : debug,
 *                    "file" : {
 *                        "file" : "/var/log/openvocs/tt_get_empty.log",
 *                        "messages_per_file" : 10000,
 *                        "num_files" : 4,
 *                    }
 *
 *                }
 *
 *            }
 *
 *        }
 *
 *    }
 *
 * }
 *
 * "forward" : "info" (global only) limits the messages which are sent to
 * ov_cc to the ones up to this level, see ov_log_forward_set_level. Without all
 * of them are sent, whatever "level" is.
 *
 * A scope with neither "file" nor "systemd" logs to the output of the scope
 * around it: a function to the one of its module, a module to the global one,
 * and this to stdout. To log nothing, set "systemd" : false without a file.
 *
 * "format" : "text" (the default) or "json" is the format of the messages
 * written to a file, stdout or stderr. It stands next to "file", or within the
 * object of "file", which counts then:
 *
 * "format" : "json",
 * "file" : { "file" : "/tmp/log", "format" : "text" }
 *
 * is text. A scope without "file" and "systemd", which logs to the output
 * around it, has the format around it unless it sets its own. A value which is
 * neither is an error (logged), it counts as not set.
 *
 * If logging should be conducted to stderr, set
 *
 * "file" : "stderr"
 *
 * If logging should be written to stdout, set
 *
 * "file" : "stdout"
 *
 * Scopes (global, modules, functions) with the same file, also if its path is
 * spelled differently, share the file and its rotation: each scope counts its
 * own messages, the first one which reaches its "messages_per_file" rotates
 * the file for all, the highest "num_files" of them is kept.
 *
 * A scope whose file cannot be opened logs to stderr instead, and the error
 * is logged. This is no failure: a service does not refuse to start because
 * of its log file.
 *
 * @return  false without a configuration
 */
bool ov_config_log_from_value(ov_value const *jval);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
