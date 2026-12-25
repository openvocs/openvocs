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
        @file           ov_password.h
        @author         Markus Töpfer

        @date           2021-02-20


        ------------------------------------------------------------------------
*/
#ifndef ov_password_h
#define ov_password_h

#include <inttypes.h>
#include <stdint.h>
#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_AUTH_KEY_WORKFACTOR "workfactor" /**< JSON key for PBKDF2 iterations or scrypt cost N. */
#define OV_AUTH_KEY_BLOCKSIZE "blocksize"   /**< JSON key for scrypt block size r. */
#define OV_AUTH_KEY_PARALLEL "parallel"     /**< JSON key for scrypt parallelization factor p. */
#define OV_AUTH_KEY_HASH "hash"             /**< JSON key for the base64-encoded password hash. */
#define OV_AUTH_KEY_SALT "salt"             /**< JSON key for the base64-encoded password salt. */

/** JSON key reserved for the name of the function of a record of a later
 * version, e.g. "argon2id". Records of this version do not contain it: the
 * function is told by the parameters, see ov_password_is_valid. */
#define OV_AUTH_KEY_ALGORITHM "algorithm"

/** Parameter of an event with the password its user has right now, next to
 * the new one (OV_KEY_PASSWORD). As secret as that one, see
 * ov_auth_sanitize_request. */
#define OV_AUTH_KEY_CURRENT_PASSWORD "current_password"

/** Workfactor of a record without one (PBKDF2 iterations, N of scrypt): the
 * default of former versions. Whoever creates hashes for users is not to
 * use less. */
#define OV_PASSWORD_WORKFACTOR_LEGACY 1024

/** Tuning parameters for PBKDF2 or scrypt password hashing. */
typedef struct ov_password_hash_parameter {

    /** Iterations of PBKDF2 (up to 10 million), or N of scrypt (power of 2 up to 2^20).
     *
     * scrypt takes 128 * N * blocksize bytes, and gets 256 MiB at most: with
     * a blocksize of 8 that is N up to 2^17, anything more is refused. */
    uint32_t workfactor;
    uint16_t blocksize; /**< Scrypt block size parameter r (0 selects PBKDF2 if parallel is also 0). */
    uint16_t parallel;  /**< Scrypt parallelization parameter p (0 selects PBKDF2 if blocksize is also 0). */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_password_hash_parameter;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Create some salted password hash and return a JSON representation

    @param password     password to hash
    @param params       (optional) parameter to be used for hash generation
    @param length       (optional) length of the hash to be created,
                        64 if 0, 1024 at most

    If neither blocksize nor parallel are set PDKDF2 is used. Without some
    workfactor 600000 iterations are used and written to the result.

    @returns some json value, which can be used as input to
    @see ov_password_is_valid
*/
ov_value *ov_password_hash(const char *password,
                                ov_password_hash_parameter params,
                                size_t length);

/*----------------------------------------------------------------------------*/

/**
    Validate some password against some salted representation. The json input
    identifies the hash algorithm to use over its representation and structure.

    ov_password hashing supports PDKDS2 as well as scrypt. If some
    blocksize OR parallel is defined within the json structure scrypt will be
    used. If non of them is present PDKDS2 will be used. For PDKDF2 iteration
    count may be specified over workfactor.

    Min valid representation (forces pdkdf2 validation)

    {
        "hash":"<base64 hash>",
        "salt":"<base64 salt>",
        "workfactor":1024           <- (optional) iteration count for PDKDF2
                                       1024 if not contained
    }

    Full representation (forces scrypt validation)

    {
        "hash":"<base64 hash>",
        "salt":"<base64 salt>"
        "workfactor":1024,          <- (optional) workfactor
        "blocksize":4,              <- (optional) blocksize
        "parallel":2,               <- (optional) parallel

    }

    @param password     password to validate
    @param input        salted json representation

    A representation with some parameter out of range (no integer, negative,
    workfactor > 10 million, blocksize > 1024, parallel > 32, scrypt
    workfactor no power of 2 or > 2^20, scrypt workfactor * blocksize *
    parallel > 2^24 or more than 256 MiB of memory) or some hash longer than
    1024 bytes is not valid.

    Nor is one with the key "algorithm", whatever its value is, see
    ov_password_algorithm_known.

    @returns true if the password genereated the hash of the representation,
    using the parameters of the representation
*/
bool ov_password_is_valid(const char *password, const ov_value *input);

/*----------------------------------------------------------------------------*/

/**
    Whether the function of a record is one this version knows. If not, no
    password is valid for it: that is not a wrong password, but a record of a
    later version, which can be used with that version, or replaced by a new
    password.

    @param input    salted json representation
    @returns false if it contains the key "algorithm"
*/
bool ov_password_algorithm_known(const ov_value *input);

/*----------------------------------------------------------------------------*/

/**
    ov_password_is_valid for a login: a password which is not valid takes the
    time of a record ov_password_hash creates with params and length, whatever
    the record is. ov_password_is_valid takes the time of the record: one of
    the 1024 iterations of former versions was refused at once, one of today
    after a second, one which cannot be used (no base64, parameters out of
    range) without any derivation - which told the accounts with a weak hash
    from outside, and with an own derivation only for users which do not exist
    those too.

    Whatever the check of the record costs less than one of today is derived
    in addition (to 1/64 of it), and thrown away. Params and length which
    cannot be used (see ov_password_params_usable) are replaced by the defaults,
    so something is derived in any case. It cannot take less: a
    record stronger than params and length takes longer, one of the other
    function (PBKDF2 with params of scrypt, or the other way round) the time
    of both, one with a zero byte in its salt up to twice the time of the record
    (until it is replaced, see ov_password_needs_rehash). A password which is
    valid takes the time of the record only.

    @param password password to validate
    @param input    salted json representation, NULL for a user which does not
                    exist: false, after the time of one of today
    @param params   parameter new hashes are created with, see ov_password_hash
    @param length   length new hashes are created with, 64 if 0

    @returns ov_password_is_valid(password, input)
*/
bool ov_password_is_valid_padded(const char *password, const ov_value *input,
                                 ov_password_hash_parameter params,
                                 size_t length);

/*----------------------------------------------------------------------------*/

/**
    Whether ov_password_hash can create hashes with params and length: not with
    e.g. a workfactor of scrypt which is no power of 2, a blocksize above 1024,
    or parameters which need too much memory.

    @param params   parameter new hashes are created with, see ov_password_hash
    @param length   length new hashes are created with, 64 if 0
*/
bool ov_password_params_usable(ov_password_hash_parameter params,
                               size_t length);

/*----------------------------------------------------------------------------*/

/**
    Whether a record is weaker than the one ov_password_hash creates with
    params and length today, so a caller who just checked the password with
    ov_password_is_valid (and still has it) replaces the record by a new hash.

    These are records of the other function (PDKDF2 where scrypt is asked
    for, or the other way round), with a lower workfactor, blocksize or
    parallel, or with a shorter hash. A record without workfactor is one of
    the 1024 iterations of former versions.

    A record whose salt contains a zero byte is one as well: former versions
    used the salt up to it only, so a wrong password is derived twice, with
    either salt. ov_password_hash creates salts without zero bytes.

    ov_password_is_valid does not refuse such records, however low their
    workfactor is: a record tells nothing about who wrote it, so the users of
    an installation whose hashes were created with few iterations were locked
    out. A weak record is a risk for its password only, not for the host.

    @param input    salted json representation
    @param params   parameter new hashes are created with, see ov_password_hash
    @param length   length new hashes are created with, 64 if 0

    @returns true if the record is to be replaced, false if it is as strong
    as a new one, or no record ov_password_is_valid accepts
*/
bool ov_password_needs_rehash(const ov_value *input,
                              ov_password_hash_parameter params,
                              size_t length);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_password_h */
