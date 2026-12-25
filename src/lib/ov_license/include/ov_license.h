/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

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
        @file           ov_license.h
        @author         Markus Töpfer
        @date           2026-12-16

        Offline Ed25519-signed license verification, revocation list (CRL)
        management, and persistent thread-safe license store for OPENVOCS.

        All core community services managed by ov_core (vocs, mixer, ice_proxy,
        vad, merge, interconnect) are always free and never require a
        license. Add-on / external services and all loadable .so plugins are
        gated by default-deny against the active license when licensing is
        enabled (via a compile-time embedded Ed25519 public key or runtime
        "license" configuration).

        Signed license envelope (JSON):

            {
                "version"   : 1,
                "payload"   : "<base64 of UTF-8 JSON payload>",
                "signature" : "<base64 of 64-byte Ed25519 signature over payload bytes>"
            }

        Decoded license payload (JSON):

            {
                "version"    : 1,
                "id"         : "LIC-2026-0001",
                "customer"   : "Example Org",
                "issued_at"  : "2026-12-16T00:00:00Z",
                "not_before" : "2026-12-16T00:00:00Z",
                "expires_at" : "2027-12-16T23:59:59Z",
                "features"   : ["siem", "overview", "fail2ban", "sip_gateway"]
            }

        Signed revocation list (CRL) uses the same envelope structure over:

            {
                "version"    : 1,
                "updated_at" : "2026-12-16T12:00:00Z",
                "revoked"    : [
                    { "id": "LIC-2026-0001", "revoked_at": "2026-12-16T12:00:00Z",
                      "reason": "compromised" }
                ]
            }

        ------------------------------------------------------------------------
*/
#ifndef ov_license_h
#define ov_license_h

#include <ov_value/ov_value.h>

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Version of the envelope and of the payload. */
#define OV_LICENSE_FORMAT_VERSION 1
/** Directory of the store. */
#define OV_LICENSE_DEFAULT_DIR "/var/lib/openvocs/license"
/** Public key of the issuer (PEM). */
#define OV_LICENSE_DEFAULT_PUBLIC_KEY "/etc/openvocs/license/public.pem"
/** Seconds between two reloads of the store. */
#define OV_LICENSE_DEFAULT_RELOAD_SEC 60

/** Bytes of a license ID, with the closing 0. */
#define OV_LICENSE_ID_MAX 128
/** Bytes of a customer, with the closing 0. */
#define OV_LICENSE_CUSTOMER_MAX 256
/** Bytes of a feature name, with the closing 0. */
#define OV_LICENSE_FEATURE_MAX 64
/** Features of a license. */
#define OV_LICENSE_FEATURES_MAX 64
/** Entries of a revocation list (CRL). */
#define OV_LICENSE_CRL_MAX 4096
/** Bytes of a reason, with the closing 0. */
#define OV_LICENSE_REASON_MAX 256
/** Bytes of a file of the store. */
#define OV_LICENSE_FILE_MAX (1024 * 1024)

/*----------------------------------------------------------------------------*/
/* Compile-time embedded Ed25519 public key                                   */
/*----------------------------------------------------------------------------*/

/** Return the compile-time embedded Ed25519 public key PEM, or NULL if none
 *  was compiled in (via OV_LICENSE_PUBLIC_KEY_FILE or
 *  OV_LICENSE_EMBEDDED_PUBLIC_KEY). */
const char *ov_license_embedded_public_key(void);

/** Return true if a compile-time Ed25519 public key is embedded. When true,
 *  ov_license_store always verifies against the embedded key and cannot be
 *  overridden by a file on disk. */
bool ov_license_is_key_embedded(void);

/*----------------------------------------------------------------------------*/
/* Core vs. licensed service / plugin classification                          */
/*----------------------------------------------------------------------------*/

/** Return true if daemon type is a free community core module of ov_core
 *  (vocs, mixer, ice_proxy, vad, merge, interconnect, control). */
bool ov_license_daemon_is_core(const char *type);

/** Return the required license feature name for a daemon type, or NULL if the
 *  daemon type is a free core module of ov_core. Non-core daemon types are
 *  default-deny and map to their canonical feature name (or type itself). */
const char *ov_license_feature_for_daemon(const char *type);

/** Return the required license feature name for a loadable .so plugin name.
 *  All .so plugins are default-deny and map to their canonical feature name
 *  (e.g. "ov_siem_plugin" -> "siem", "ov_overview_plugin" -> "overview",
 *  "ov_fail2ban_plugin" -> "fail2ban", "ov_sip_plugin" -> "sip_gateway",
 *  "ov_ed137_plugin" -> "ed137",
 *  "ov_alsa_gateway_plugin" -> "alsa_gateway",
 *  "ov_recorder_plugin" / "ov_recorder_request_plugin" -> "recorder") or the
 *  plugin name itself for unknown/custom plugins. */
const char *ov_license_feature_for_plugin(const char *plugin_name);

/*----------------------------------------------------------------------------*/

/** Verification outcome for a license or feature check. */
typedef enum ov_license_status {

    OV_LICENSE_OK = 0,            /**< Valid, within time window, not revoked. */
    OV_LICENSE_MISSING,           /**< No license installed or file missing. */
    OV_LICENSE_INVALID_FORMAT,    /**< Malformed JSON, base64, or fields. */
    OV_LICENSE_INVALID_SIGNATURE, /**< Ed25519 signature verification failed. */
    OV_LICENSE_NOT_YET_VALID,     /**< Current time is before not_before. */
    OV_LICENSE_EXPIRED,           /**< Current time is after expires_at. */
    OV_LICENSE_REVOKED,           /**< License ID is revoked or rejected. */
    OV_LICENSE_FEATURE_DENIED     /**< Valid license, but feature not granted. */

} ov_license_status;

/** Human-readable status token (e.g. "ok", "expired", "revoked"). */
const char *ov_license_status_to_string(ov_license_status status);

/*----------------------------------------------------------------------------*/

/** Decoded license payload. The layout is frozen for 4.8: no member is added. */
typedef struct ov_license {

    uint32_t version;                       /**< OV_LICENSE_FORMAT_VERSION. */
    char id[OV_LICENSE_ID_MAX];             /**< License ID. */
    char customer[OV_LICENSE_CUSTOMER_MAX]; /**< Licensee. */

    int64_t issued_at;  /**< UTC epoch seconds (0 if unset). */
    int64_t not_before; /**< UTC epoch seconds (0 if unset). */
    int64_t expires_at; /**< UTC epoch seconds (0 = no expiration). */

    /** Names of the features granted. */
    char features[OV_LICENSE_FEATURES_MAX][OV_LICENSE_FEATURE_MAX];
    size_t feature_count; /**< Used entries of features. */

} ov_license;

/** Free an ov_license allocated by verify/decode. Returns NULL. */
ov_license *ov_license_free(ov_license *self);

/** Return true if license grants feature (or wildcard "*" / "all"). */
bool ov_license_has_feature(const ov_license *self, const char *feature);

/** Serialize decoded license fields to an ov_value object. */
ov_value *ov_license_to_value(const ov_license *self);

/*----------------------------------------------------------------------------*/

/** Single entry in a revocation list or local rejection table. The layout is
 * frozen for 4.8: no member is added. */
typedef struct ov_license_revocation {

    char id[OV_LICENSE_ID_MAX];         /**< ID of the revoked license. */
    int64_t revoked_at;                 /**< UTC epoch seconds (0 if unset). */
    char reason[OV_LICENSE_REASON_MAX]; /**< Shown to the admin. */

} ov_license_revocation;

/** Decoded revocation list (CRL). The layout is frozen for 4.8: no member is
 * added. */
typedef struct ov_license_crl {

    uint32_t version;   /**< OV_LICENSE_FORMAT_VERSION. */
    int64_t updated_at; /**< UTC epoch seconds (0 if unset). */

    ov_license_revocation *entries; /**< Revoked licenses. */
    size_t count;                   /**< Used entries. */
    size_t capacity;                /**< Allocated entries. */

} ov_license_crl;

/** Create an empty revocation list. */
ov_license_crl *ov_license_crl_create(void);

/** Free a revocation list. Returns NULL. */
ov_license_crl *ov_license_crl_free(ov_license_crl *self);

/** Add or update a revoked license ID entry. revoked_at 0 is the current
 * time. */
bool ov_license_crl_add(ov_license_crl *self, const char *id,
                        int64_t revoked_at, const char *reason);

/** Remove a license ID from a revocation list. Returns true if removed. */
bool ov_license_crl_remove(ov_license_crl *self, const char *id);

/** Find a revoked entry by ID, or NULL if not revoked. */
const ov_license_revocation *ov_license_crl_find(const ov_license_crl *self,
                                                 const char *id);

/** Serialize a revocation list to an ov_value object. */
ov_value *ov_license_crl_to_value(const ov_license_crl *self);

/*----------------------------------------------------------------------------*/
/* ISO-8601 UTC time helpers                                                  */
/*----------------------------------------------------------------------------*/

/** Parse "YYYY-MM-DDTHH:MM:SSZ" (or "YYYY-MM-DD") into UTC epoch seconds. */
bool ov_license_time_parse_iso8601(const char *str, int64_t *out_epoch);

/** Format UTC epoch seconds as "YYYY-MM-DDTHH:MM:SSZ". */
bool ov_license_time_format_iso8601(int64_t epoch, char *buf, size_t size);

/*----------------------------------------------------------------------------*/
/* Ed25519 key generation, signing & verification                             */
/*----------------------------------------------------------------------------*/

/** Generate a new Ed25519 keypair as PEM strings (caller frees with free()). */
bool ov_license_keygen_pem(char **priv_pem, char **pub_pem);

/** Generate a new Ed25519 keypair and write to files (private key mode 0600).
 *  Fails if one of the files exists. */
bool ov_license_keygen_files(const char *priv_path, const char *pub_path);

/** Sign a license with an Ed25519 private key PEM; writes envelope JSON string
 *  to *out_json (caller frees with free()). Fails for a license which would be
 *  refused by ov_license_verify, e.g. because of the name of a feature. */
bool ov_license_sign(const ov_license *license, const char *priv_pem,
                     char **out_json);

/** Decode a license envelope WITHOUT verifying its signature (for inspection). */
bool ov_license_decode_unverified(const char *signed_json,
                                  ov_license **out_license);

/** Verify signature, validity period (at now_utc, or current time if 0), and
 *  optional CRL. On OV_LICENSE_OK (or expired/not-yet-valid/revoked after valid
 *  signature), *out_license is populated if non-NULL. */
ov_license_status ov_license_verify(const char *signed_json,
                                    const char *pub_pem, int64_t now_utc,
                                    const ov_license_crl *crl,
                                    ov_license **out_license);

/** Sign a revocation list (CRL) with an Ed25519 private key PEM. */
bool ov_license_crl_sign(const ov_license_crl *crl, const char *priv_pem,
                         char **out_json);

/** Verify a signed CRL against an Ed25519 public key PEM. */
bool ov_license_crl_verify(const char *signed_json, const char *pub_pem,
                           ov_license_crl **out_crl);

/*----------------------------------------------------------------------------*/
/* Persistent thread-safe license store                                       */
/*----------------------------------------------------------------------------*/

/** License, revocation list and local rejections, kept in files. */
typedef struct ov_license_store ov_license_store;

/** Files used by a store. */
typedef struct ov_license_store_config {

    /** Directory holding license.json, revocations.json, rejected.json and
     *  state.json (the newest CRL accepted and the latest time seen, kept
     *  over restarts). Defaults to OV_LICENSE_DEFAULT_DIR when empty. */
    char dir[PATH_MAX];

    /** Path to Ed25519 public key PEM (defaults to OV_LICENSE_DEFAULT_PUBLIC_KEY).
     *  Ignored when a compile-time embedded public key is compiled in. */
    char public_key[PATH_MAX];

    /** Optional explicit license file path (overrides license.json of dir). */
    char license_file[PATH_MAX];

    /** Optional explicit signed CRL file path (overrides revocations.json of
     *  dir). */
    char crl_file[PATH_MAX];

    /** Optional in-memory PEM public key (used when no compile-time embedded
     *  key is compiled in; useful for tests or programmatic embedding). */
    const char *public_key_pem;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_license_store_config;

/**
    Parse the optional "license" section of a service configuration object:

        {
            "license" : {
                "path"                : "/var/lib/openvocs/license",
                "public_key"          : "/etc/openvocs/license/public.pem",
                "file"                : "/optional/explicit/license.json",
                "crl"                 : "/optional/explicit/revocations.json",
                "reload_interval_sec" : 60
            }
        }

    Sets *configured to true if "license" was explicitly present (object or
    true). When a compile-time embedded key is present, callers should enable
    the license store regardless of *configured.
*/
ov_license_store_config ov_license_store_config_from_value(
    const ov_value *input, bool *configured, uint64_t *reload_usec);

/** Create and load a license store from disk. Returns NULL only on invalid
 *  config or allocation failure; a missing license file is valid (status MISSING). */
ov_license_store *ov_license_store_create(ov_license_store_config config);

/** Free a license store. Returns NULL. */
ov_license_store *ov_license_store_free(ov_license_store *self);

/** Reload public key, active license, signed CRL, and local rejections from
 *  disk. What was loaded before is kept if its file is gone or invalid, and a
 *  CRL is not replaced by an older one: use ov_license_store_remove to remove
 *  a license. With another public key everything signed is loaded anew.
 *  Skipped (false) if the store is busy: call it again later. */
bool ov_license_store_reload(ov_license_store *self);

/** Verify and atomically install a signed license JSON into the store.
 *  Rejects invalid, expired, not-yet-valid, or revoked licenses without
 *  overwriting the existing license. */
ov_license_status ov_license_store_install(ov_license_store *self,
                                           const char *signed_json,
                                           int64_t now_utc);

/** Remove the currently installed license from memory and disk. */
bool ov_license_store_remove(ov_license_store *self);

/** Verify and atomically install a vendor-signed CRL JSON into the store.
 *  Fails if it is older than the one in use, or than the newest one ever
 *  accepted (state.json). */
bool ov_license_store_apply_crl(ov_license_store *self,
                                const char *signed_crl_json);

/** Admin-reject (revoke) a license ID locally and persist rejected.json.
 *  The file is written from the list of this store: one store only, of one
 *  process, may change it. */
bool ov_license_store_reject_id(ov_license_store *self, const char *id,
                                const char *reason);

/** Remove a local admin rejection (cannot override a vendor-signed CRL). */
bool ov_license_store_unreject_id(ov_license_store *self, const char *id);

/** Dry-run verify a candidate license JSON against the store's public key and
 *  revocation lists (plus optional feature check if feature != NULL). */
ov_license_status ov_license_store_verify_candidate(
    ov_license_store *self, const char *signed_json, const char *feature,
    int64_t now_utc, ov_license **out_license);

/** Check whether the currently installed license is valid (and grants feature
 *  if feature != NULL). Writes a descriptive reason into reason if non-NULL.
 *  Waits while another thread uses the store: a busy store is never reported
 *  as a status (the same holds for install, verify_candidate and all which
 *  changes the store; only ov_license_store_reload is skipped then).

    now_utc 0 is the clock, but never before the latest time of the clock
    seen (kept in state.json): a clock set back does not make an expired
    license valid again. The latest time seen advances with the monotonic
    clock only (plus a minute, plus an eighth to make up for a downtime, at
    most the downtime): a clock set forward by mistake is used while it is
    wrong, but not kept, so licenses are valid again once it is right. The
    downtime is the time the clock is ahead of the latest time seen at the
    start, but within one boot at most the time the monotonic clock went on
    since (state.json keeps "boot_id" and "boot_seen" for this): a clock
    ahead at a restart of the services is not made up, one ahead after a
    boot may be. The trade-off of this: a downtime D is made up over 8 * D
    of run time after the boot (e.g. 30 days down, 240 days to catch up).
    Until then the latest time seen is behind the clock by what is not made
    up yet (D at the boot, less 1/8 of the run time since), and a clock set
    back by up to that much is not detected: a license which expired during
    that span is valid again. A clock set back further than that is
    detected. To reset the latest time seen (e.g. after a clock which was
    far ahead before a boot), stop the services and set "last_seen" in
    state.json to 0, keeping "crl_updated_at" and "crl_seen". Once a CRL was
    accepted, a license is OV_LICENSE_REVOKED while there is none at least
    as new (e.g. its file was removed or replaced by an older one before a
    restart). */
ov_license_status ov_license_store_check_feature(ov_license_store *self,
                                                 const char *feature,
                                                 int64_t now_utc, char *reason,
                                                 size_t reason_size);

/** Build a JSON status summary object for API / Web UI reporting.
 *  public_key_source is "embedded" (compiled in), "inline" (public_key_pem)
 *  or "file" (public_key_path). NULL on error. */
ov_value *ov_license_store_status_to_value(ov_license_store *self,
                                           int64_t now_utc);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_license_h */
