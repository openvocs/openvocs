/***

Copyright   2017        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     \file               ov_codec_factory.h
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2017-12-06

     @ingroup        ov_codec

     Voice codec factory.
     Codecs might be registered for certain types.
     If a new codec instance is required for a particular codec type,
     it can be requested.

     This implementation uses a default global factory if none is given.
     This global factory must be freed at the end of the program.
     You can rely on ov_teardown for that:

     Just call ov_teardown() at the end of your program.

 **/

#ifndef ov_codec_factory_h
#define ov_codec_factory_h
#include "ov_codec.h"
#include <ov_base/ov_result.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *  BASIC typedefs
 ******************************************************************************/

/**
 * Forward declaration - actual declaration does not matter for users
 */
struct ov_codec_factory_struct;

/** Opaque codec factory handle. */
typedef struct ov_codec_factory_struct ov_codec_factory;

/**
 * Generator callback type that instantiates a codec for stream @p ssid with
 * optional configuration @p parameters.
 */
typedef ov_codec *(*ov_codec_generator)(uint32_t ssid,
                                        const ov_value *parameters);

/******************************************************************************
 *  Create
 ******************************************************************************/

/**
 * Create new empty codec factory
 */
ov_codec_factory *ov_codec_factory_create(void);

/**
 * Get default factory with pre - setup standard codecs (raw, pcm16_signed, opus, G.711,
 * amr_wb, mp3)
 */
ov_codec_factory *ov_codec_factory_create_standard(void);

/******************************************************************************
 *  Access & manipulation
 ******************************************************************************/

/**
 * A codec type loaded from a shared object keeps that object open while
 * the factory holds the type or a codec made by it lives: it is closed
 * when the last of them is gone (the factory freed or the type replaced
 * by ov_codec_factory_install_codec*, and every codec of it freed). Codecs
 * may outlive the factory.
 *
 * A factory must not be freed while one of its generators runs, from any
 * thread:
 * - From the thread the generator runs in (the generator itself, or what
 *   it calls): the free is refused, the factory is returned and stays
 *   usable. It would wait for the generator itself otherwise.
 * - From any other thread: the free is NOT refused, it waits until all
 *   generators of the factory have returned and frees it then. That thread
 *   is blocked as long as a generator runs, and whoever is about to use
 *   the factory afterwards (e.g. the thread of the generator) uses freed
 *   memory. Only the calling thread is looked at: it is up to the caller
 *   that no other thread uses the factory any more.
 *
 * @return 0 if termination successful, pointer to factory otherwise.
 * @param factory The factory to free or 0 if the global factory should be freed
 * (if there is no global factory, nothing happens)
 */
ov_codec_factory *ov_codec_factory_free(ov_codec_factory *factory);

/**
 * Install a new codec type into the factory.
 * new_codec_for() should return a new ov_codec struct suitable to
 * encode/decode a stream with a given ssid from/to codec type.
 *
 * Installing codecs and getting codecs is safe from several threads.
 * Freeing a factory which is still in use is not.
 *
 * @param factory Factory to install codec to or 0 if install to global factory
 * @param codec_name Name under which the codec is registered
 * @param generate_codec Generator callback that creates codec instances
 * @return the generator which was installed under this name before, or 0.
 *         0 as well if that generator came from a shared object: its code
 *         may be unloaded with the replacement.
 */
ov_codec_generator
ov_codec_factory_install_codec(ov_codec_factory *factory,
                               const char *codec_name,
                               ov_codec_generator generate_codec);

/**
 * Get a new codec to decode a particular stream.
 * If the codec operates on a different sample rate than the
 * OV_DEFAULT_SAMPLERATE (i.e. the internally used one), the data is resampled
 * automatically before encoded / after decoded. If resampling cannot be set
 * up, no codec is returned.
 * @param factory factory to get codec from or 0 if global factory should be
 * used
 * @param codec_name Registered name of the codec to instantiate
 * @param ssid Stream identifier (SSRC)
 * @param parameters Optional codec configuration parameters
 * @return pointer to new codec or 0 in case of error.
 */
ov_codec *ov_codec_factory_get_codec(ov_codec_factory *factory,
                                     const char *codec_name, uint32_t ssid,
                                     const ov_value *parameters);

/**
 * The number of codecs which got lost in ov_codec_factory_get_codec since
 * the process started, over all factories: codecs which were generated, could
 * not be handed out (no resampling possible, out of memory) and whose free()
 * refused to free them. Nobody holds a pointer to such a codec any more, its
 * memory (and, for a plugin, its shared object) stays until the process ends.
 *
 * ov_codec does not log: who wants to know asks here, e.g. after an
 * ov_codec_factory_get_codec which returned 0.
 *
 * Safe from several threads.
 */
size_t ov_codec_factory_refused_codecs(void);

/**
 * Same as get_codec, but gets all information out of json
 */
ov_codec *ov_codec_factory_get_codec_from_value(ov_codec_factory *factory,
                                               const ov_value *json,
                                               uint32_t ssid);

/*****************************************************************************
                                 PLUGIN SUPPORT
 ****************************************************************************/

/** Symbol name of the codec generator function exported by codec plugins. */
#define OV_CODEC_CREATE_FUNCNAME "openvocs_plugin_codec_create"
/** Symbol name of the codec ID accessor function exported by codec plugins. */
#define OV_CODEC_ID_FUNCNAME "openvocs_plugin_codec_id"
/** Symbol name of the (optional) function of the version of a codec plugin. */
#define OV_CODEC_VERSION_FUNCNAME "openvocs_plugin_codec_version"

/**
 * Version of the interface of codec plugins of this header: what
 * `uint32_t openvocs_plugin_codec_version(void)` of a plugin returns. It is
 * increased if a plugin built with a former header could not be used any more.
 * A plugin SHOULD export this function:
 *
 *     uint32_t openvocs_plugin_codec_version(void) {
 *         return OV_CODEC_PLUGIN_VERSION;
 *     }
 *
 * A plugin without it is one of openvocs up to 4.7.0, whose ov_codec had no
 * `reserved`: it is loaded, and nothing behind `get_channels` of its codecs is
 * ever looked at. One of another version is refused.
 */
#define OV_CODEC_PLUGIN_VERSION 1

/**
 * Load and install a codec from a shared object file
 * The shared object needs to provide an
 * `ov_codec_generator openvocs_plugin_codec_create`
 * as well as
 * `char const *openvocs_plugin_codec_id()`
 * The codec will then be installed under the id `openvocs_plugin_codec_id()`
 * in the given factory, or - if factory is 0, in the default factory.
 * It should provide `uint32_t openvocs_plugin_codec_version(void)` as well, see
 * OV_CODEC_PLUGIN_VERSION.
 *
 * Only a regular file which is neither group- nor world-writable and is
 * owned by root or the effective user of the process is loaded. On macOS an
 * ACL which lets anybody else change it is refused as well.
 *
 * @param self      the factory, 0 for the default one
 * @param so_path   path of the shared object
 * @param res       (optional) with false the message tells why the plugin was
 *                  refused, to be cleared by ov_result_clear
 *
 * The shared object stays open as long as the factory holds the codec
 * type (until the factory is freed or the type is installed again) or a
 * codec made by it lives, see ov_codec_factory_free.
 */
bool ov_codec_factory_install_codec_from_so(ov_codec_factory *self,
                                            char const *so_path,
                                            ov_result *res);

/**
 * Load and install all codecs found in shared objects within a certain
 * directory.
 * It iterates over all files below `path` (including sub directories),
 * loads every file whose name ends in `.so` (on macOS also `.dylib`) and
 * installs it like
 * `ov_codec_factory_install_codec_from_so` does. Why one of them was not
 * installed is logged as a warning.
 *
 * @return number of codecs installed or negative in case of error
 */
ssize_t ov_codec_factory_install_codec_from_so_dir(ov_codec_factory *self,
                                                   char const *so_path,
                                                   ov_result *res);

/*----------------------------------------------------------------------------*/


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_codec_factory_h */
