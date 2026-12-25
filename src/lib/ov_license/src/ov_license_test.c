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
        @file           ov_license_test.c
        @author         Markus Töpfer
        @date           2026-12-16

        Unit tests for ov_license (Ed25519 signing/verification, embedded
        public key support, core vs. licensed module classification, CRL,
        local rejection, time bounds, and persistent store).

        ------------------------------------------------------------------------
*/
/* The tests have keys of their own, also if one is embedded by the makefile */
#undef OV_LICENSE_HAS_EMBEDDED_KEY_HEADER

#include "ov_license.c"

#include <ov_base/ov_dir.h>
#include <ov_log/ov_log_forward.h>
#include <ov_test/testrun.h>

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static ov_license make_sample_license(const char *id, int64_t nb, int64_t exp) {

    ov_license lic = {0};
    lic.version = OV_LICENSE_FORMAT_VERSION;
    snprintf(lic.id, sizeof(lic.id), "%s", id);
    snprintf(lic.customer, sizeof(lic.customer), "Test Org");
    lic.issued_at = 1765843200;
    lic.not_before = nb;
    lic.expires_at = exp;
    snprintf(lic.features[0], OV_LICENSE_FEATURE_MAX, "pro");
    snprintf(lic.features[1], OV_LICENSE_FEATURE_MAX, "siem");
    snprintf(lic.features[2], OV_LICENSE_FEATURE_MAX, "sip_gateway");
    lic.feature_count = 3;
    return lic;
}

static int test_iso8601(void) {

    int64_t t = 0;
    testrun(ov_license_time_parse_iso8601("2026-12-16T12:34:56Z", &t));
    char buf[32] = {0};
    testrun(ov_license_time_format_iso8601(t, buf, sizeof(buf)));
    testrun(0 == strcmp(buf, "2026-12-16T12:34:56Z"));

    testrun(ov_license_time_parse_iso8601("2026-01-01", &t));
    testrun(ov_license_time_format_iso8601(t, buf, sizeof(buf)));
    testrun(0 == strcmp(buf, "2026-01-01T00:00:00Z"));

    testrun(!ov_license_time_parse_iso8601("2026-02-30T00:00:00Z", &t));
    testrun(!ov_license_time_parse_iso8601("not-a-date", &t));
    testrun(!ov_license_time_parse_iso8601("", &t));
    testrun(!ov_license_time_parse_iso8601(NULL, &t));

    return testrun_log_success();
}

static int test_classification(void) {

    /* All ov_core community modules are always free */
    testrun(ov_license_daemon_is_core("vocs"));
    testrun(ov_license_daemon_is_core("mixer"));
    testrun(ov_license_daemon_is_core("ice_proxy"));
    testrun(ov_license_daemon_is_core("vad"));
    testrun(ov_license_daemon_is_core("merge"));
    testrun(ov_license_daemon_is_core("interconnect"));
    testrun(NULL == ov_license_feature_for_daemon("vocs"));
    testrun(NULL == ov_license_feature_for_daemon("mixer"));
    testrun(NULL == ov_license_feature_for_daemon("ice_proxy"));
    testrun(NULL == ov_license_feature_for_daemon("vad"));
    testrun(NULL == ov_license_feature_for_daemon("interconnect"));

    /* Non-core daemons require a license (default-deny) */
    testrun(!ov_license_daemon_is_core("sip_gateway"));
    testrun(0 == strcmp("sip_gateway", ov_license_feature_for_daemon("sip_gateway")));
    testrun(0 == strcmp("sip_gateway", ov_license_feature_for_daemon("sip")));
    testrun(0 == strcmp("ed137", ov_license_feature_for_daemon("ed137")));
    testrun(!ov_license_daemon_is_core("alsa_gateway"));
    testrun(0 == strcmp("alsa_gateway",
                        ov_license_feature_for_daemon("alsa_gateway")));
    testrun(0 == strcmp("pbx", ov_license_feature_for_daemon("pbx")));
    testrun(0 == strcmp("recorder", ov_license_feature_for_daemon("recorder")));
    testrun(0 == strcmp("turn", ov_license_feature_for_daemon("turn_server")));
    testrun(0 == strcmp("custom_svc", ov_license_feature_for_daemon("custom_svc")));

    /* All loadable .so plugins require a license (default-deny) */
    testrun(0 == strcmp("siem", ov_license_feature_for_plugin("ov_siem_plugin")));
    testrun(0 == strcmp("overview", ov_license_feature_for_plugin("ov_overview_plugin")));
    testrun(0 == strcmp("fail2ban", ov_license_feature_for_plugin("ov_fail2ban_plugin")));
    testrun(0 == strcmp("sip_gateway", ov_license_feature_for_plugin("ov_sip_plugin")));
    testrun(0 == strcmp("recorder", ov_license_feature_for_plugin("ov_recorder_plugin")));
    testrun(0 == strcmp("ed137", ov_license_feature_for_plugin("ov_ed137_plugin")));
    testrun(0 == strcmp("alsa_gateway",
                        ov_license_feature_for_plugin("ov_alsa_gateway_plugin")));
    testrun(0 == strcmp("recorder", ov_license_feature_for_plugin("ov_recorder_request_plugin")));
    testrun(0 == strcmp("my_plugin", ov_license_feature_for_plugin("my_plugin")));

    return testrun_log_success();
}

static int test_sign_verify_and_tamper(void) {

    char *priv1 = NULL, *pub1 = NULL;
    char *priv2 = NULL, *pub2 = NULL;
    testrun(ov_license_keygen_pem(&priv1, &pub1));
    testrun(ov_license_keygen_pem(&priv2, &pub2));

    int64_t nb = 0, exp = 0, mid = 0, before = 0, after = 0;
    testrun(ov_license_time_parse_iso8601("2026-01-01T00:00:00Z", &nb));
    testrun(ov_license_time_parse_iso8601("2027-01-01T00:00:00Z", &exp));
    testrun(ov_license_time_parse_iso8601("2026-06-01T00:00:00Z", &mid));
    testrun(ov_license_time_parse_iso8601("2025-12-31T23:59:59Z", &before));
    testrun(ov_license_time_parse_iso8601("2027-01-01T00:00:01Z", &after));

    ov_license lic = make_sample_license("LIC-2026-0001", nb, exp);
    char *signed_json = NULL;
    testrun(ov_license_sign(&lic, priv1, &signed_json));
    testrun(signed_json != NULL);

    ov_license *decoded = NULL;
    testrun(OV_LICENSE_OK ==
            ov_license_verify(signed_json, pub1, mid, NULL, &decoded));
    testrun(decoded != NULL);
    testrun(0 == strcmp(decoded->id, "LIC-2026-0001"));
    testrun(0 == strcmp(decoded->customer, "Test Org"));
    testrun(ov_license_has_feature(decoded, "siem"));
    testrun(ov_license_has_feature(decoded, "sip_gateway"));
    testrun(!ov_license_has_feature(decoded, "ed137"));
    decoded = ov_license_free(decoded);

    testrun(OV_LICENSE_NOT_YET_VALID ==
            ov_license_verify(signed_json, pub1, before, NULL, NULL));
    testrun(OV_LICENSE_EXPIRED ==
            ov_license_verify(signed_json, pub1, after, NULL, NULL));
    testrun(OV_LICENSE_INVALID_SIGNATURE ==
            ov_license_verify(signed_json, pub2, mid, NULL, NULL));

    char *tampered = strdup(signed_json);
    char *p = strstr(tampered, "\"payload\"");
    testrun(p != NULL);
    p = strchr(p + 10, '"');
    testrun(p != NULL);
    p[5] = (p[5] == 'A') ? 'B' : 'A';
    testrun(OV_LICENSE_INVALID_SIGNATURE ==
            ov_license_verify(tampered, pub1, mid, NULL, NULL));
    free(tampered);

    ov_license_crl *crl = ov_license_crl_create();
    testrun(crl);
    testrun(ov_license_crl_add(crl, "LIC-2026-0001", mid, "compromised key"));

    char *signed_crl = NULL;
    testrun(ov_license_crl_sign(crl, priv1, &signed_crl));
    crl = ov_license_crl_free(crl);

    ov_license_crl *verified_crl = NULL;
    testrun(!ov_license_crl_verify(signed_crl, pub2, &verified_crl));
    testrun(ov_license_crl_verify(signed_crl, pub1, &verified_crl));
    testrun(verified_crl != NULL);
    testrun(OV_LICENSE_REVOKED ==
            ov_license_verify(signed_json, pub1, mid, verified_crl, NULL));

    verified_crl = ov_license_crl_free(verified_crl);
    free(signed_crl);
    free(signed_json);
    free(priv1);
    free(pub1);
    free(priv2);
    free(pub2);
    return testrun_log_success();
}

static int test_store_lifecycle_and_embedded_key(void) {

    char dir[] = "/tmp/ov_license_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char priv_path[PATH_MAX], pub_path[PATH_MAX];
    snprintf(priv_path, sizeof(priv_path), "%s/issuer.key", dir);
    snprintf(pub_path, sizeof(pub_path), "%s/public.pem", dir);
    testrun(ov_license_keygen_files(priv_path, pub_path));

    struct stat st = {0};
    testrun(0 == stat(priv_path, &st));
    testrun((st.st_mode & 0777) == 0600);

    ov_license_store_config cfg = {0};
    snprintf(cfg.dir, sizeof(cfg.dir), "%s/store", dir);
    snprintf(cfg.public_key, sizeof(cfg.public_key), "%s", pub_path);

    ov_license_store *store = ov_license_store_create(cfg);
    testrun(store != NULL);

    char reason[256] = {0};
    int64_t now = (int64_t)time(NULL);
    testrun(OV_LICENSE_MISSING ==
            ov_license_store_check_feature(store, "siem", now, reason,
                                           sizeof(reason)));

    FILE *fp = fopen(priv_path, "r");
    testrun(fp != NULL);
    char priv_pem[4096] = {0};
    size_t n = fread(priv_pem, 1, sizeof(priv_pem) - 1, fp);
    fclose(fp);
    testrun(n > 0);

    ov_license lic =
        make_sample_license("LIC-STORE-1", now - 3600, now + 86400);
    char *signed_json = NULL;
    testrun(ov_license_sign(&lic, priv_pem, &signed_json));

    testrun(OV_LICENSE_OK ==
            ov_license_store_install(store, signed_json, now));
    testrun(OV_LICENSE_OK ==
            ov_license_store_check_feature(store, "siem", now, reason,
                                           sizeof(reason)));
    testrun(OV_LICENSE_FEATURE_DENIED ==
            ov_license_store_check_feature(store, "recorder", now, reason,
                                           sizeof(reason)));

    /* Inline / embedded public key ignores wrong public_key file on disk */
    char *other_priv = NULL, *other_pub = NULL;
    testrun(ov_license_keygen_pem(&other_priv, &other_pub));

    ov_license_store_config emb_cfg = {0};
    snprintf(emb_cfg.dir, sizeof(emb_cfg.dir), "%s/store", dir);
    snprintf(emb_cfg.public_key, sizeof(emb_cfg.public_key),
             "/nonexistent/ignored.pem");
    emb_cfg.public_key_pem = other_pub;

    ov_license_store *emb_store = ov_license_store_create(emb_cfg);
    testrun(emb_store != NULL);
    /* Signed by issuer.key, NOT other_priv -> must fail signature check */
    testrun(OV_LICENSE_INVALID_SIGNATURE ==
            ov_license_store_check_feature(emb_store, "siem", now, reason,
                                           sizeof(reason)));
    ov_value *emb_status = ov_license_store_status_to_value(emb_store, now);
    testrun(emb_status != NULL);
    /* a key given at runtime is no key compiled in */
    testrun(ov_license_is_key_embedded() ==
            ov_value_is_true(
                ov_value_object_get(emb_status, "public_key_embedded")));
    if (!ov_license_is_key_embedded()) {
        testrun(0 == strcmp("inline",
                            ov_value_get_string(ov_value_object_get(
                                emb_status, "public_key_source"))));
        testrun(!ov_value_object_get(emb_status, "public_key_path"));
    }
    ov_value_free(emb_status);
    emb_store = ov_license_store_free(emb_store);
    free(other_priv);
    free(other_pub);

    /* Local admin rejection immediately revokes active license & persists */
    testrun(ov_license_store_reject_id(store, "LIC-STORE-1", "test reject"));
    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_check_feature(store, "siem", now, reason,
                                           sizeof(reason)));
    testrun(NULL != strstr(reason, "test reject"));

    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_install(store, signed_json, now));

    ov_license_store *reloaded = ov_license_store_create(cfg);
    testrun(reloaded != NULL);
    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_check_feature(reloaded, "siem", now, reason,
                                           sizeof(reason)));
    reloaded = ov_license_store_free(reloaded);

    testrun(ov_license_store_unreject_id(store, "LIC-STORE-1"));
    testrun(OV_LICENSE_OK ==
            ov_license_store_check_feature(store, "siem", now, reason,
                                           sizeof(reason)));

    /* Vendor-signed CRL permanently revokes */
    ov_license_crl *crl = ov_license_crl_create();
    testrun(ov_license_crl_add(crl, "LIC-STORE-1", now, "vendor revoked"));
    char *signed_crl = NULL;
    testrun(ov_license_crl_sign(crl, priv_pem, &signed_crl));
    crl = ov_license_crl_free(crl);

    testrun(ov_license_store_apply_crl(store, signed_crl));
    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_check_feature(store, "siem", now, reason,
                                           sizeof(reason)));

    testrun(ov_license_store_remove(store));
    testrun(OV_LICENSE_MISSING ==
            ov_license_store_check_feature(store, "siem", now, reason,
                                           sizeof(reason)));

    free(signed_crl);
    free(signed_json);
    store = ov_license_store_free(store);

    /* A directory which leaves no room for the names of the files */
    ov_license_store_config too_long = {0};
    memset(too_long.dir, 'a', sizeof(too_long.dir) - 1);
    too_long.dir[0] = '/';
    testrun(NULL == ov_license_store_create(too_long));

    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/* revocations.json of dir */
static const char *store_crl_path(const char *dir) {

    static char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/revocations.json", dir);
    return path;
}

static char *sign_crl(const char *priv, const char *id, int64_t updated_at) {

    ov_license_crl *crl = ov_license_crl_create();
    char *out = NULL;

    if (id) ov_license_crl_add(crl, id, updated_at, "revoked");
    crl->updated_at = updated_at;
    ov_license_crl_sign(crl, priv, &out);
    ov_license_crl_free(crl);
    return out;
}

static bool put(const char *path, const char *text) {

    return write_file_atomic(path, (const uint8_t *)text, strlen(text), 0600,
                             true);
}

/* A restart forgets neither the newest CRL nor the latest time seen */
static int test_store_restart(void) {

    char dir[] = "/tmp/ov_license_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char *priv = NULL, *pub = NULL;
    testrun(ov_license_keygen_pem(&priv, &pub));

    ov_license_store_config cfg = {0};
    snprintf(cfg.dir, sizeof(cfg.dir), "%s", dir);
    snprintf(cfg.public_key, sizeof(cfg.public_key), "%s/public.pem", dir);
    testrun(put(cfg.public_key, pub));

    ov_license_store *store = ov_license_store_create(cfg);
    testrun(store);

    int64_t now = (int64_t)time(NULL);
    ov_license lic = make_sample_license("LIC-RESTART", now - 60, now + 3600);
    char *signed_json = NULL;
    testrun(ov_license_sign(&lic, priv, &signed_json));
    testrun(OV_LICENSE_OK == ov_license_store_install(store, signed_json, 0));

    char reason[256] = {0};
#define STATUS(time)                                                           \
    ov_license_store_check_feature(store, "siem", time, reason, sizeof(reason))

    char *old_crl = sign_crl(priv, "LIC-OTHER", now - 10);
    char *new_crl = sign_crl(priv, "LIC-OTHER", now);
    testrun(old_crl && new_crl);
    testrun(ov_license_store_apply_crl(store, new_crl));
    testrun(OV_LICENSE_OK == STATUS(0));
    testrun(0 == access(store->state_path, R_OK));

    // an older CRL after a restart
    store = ov_license_store_free(store);
    testrun(put(store_crl_path(cfg.dir), old_crl));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(!store->signed_crl);
    testrun(OV_LICENSE_REVOKED == STATUS(0));
    testrun(strstr(reason, "revocation list"));
    testrun(!ov_license_store_apply_crl(store, old_crl));
    testrun(ov_license_store_apply_crl(store, new_crl));
    testrun(OV_LICENSE_OK == STATUS(0));

    // none at all after a restart
    store = ov_license_store_free(store);
    testrun(0 == unlink(store_crl_path(cfg.dir)));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(OV_LICENSE_REVOKED == STATUS(0));
    testrun(strstr(reason, "revocation list"));

    // missing CRL also blocks install and verify_candidate
    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_verify_candidate(store, signed_json, "siem", now,
                                              NULL));
    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_install(store, signed_json, now));

    // the state is kept: the list there again is fine
    store = ov_license_store_free(store);
    testrun(put(store_crl_path(cfg.dir), new_crl));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(OV_LICENSE_OK == STATUS(0));

    // reload loads persisted state BEFORE CRL reload: if another process
    // advanced crl_updated_at in state.json, an older CRL on disk is rejected
    // and the store treats the CRL as missing
    {
        char state_json[256] = {0};
        snprintf(state_json, sizeof(state_json),
                 "{\"crl_updated_at\":%" PRId64 ",\"crl_seen\":true,"
                 "\"last_seen\":%" PRId64 "}",
                 now + 100, now);
        testrun(put(store->state_path, state_json));
        testrun(put(store->crl_path, old_crl));
        testrun(ov_license_store_reload(store));
        testrun(store->state.crl_updated_at == now + 100);
        testrun(OV_LICENSE_REVOKED == STATUS(now));
        testrun(OV_LICENSE_REVOKED ==
                ov_license_store_verify_candidate(store, signed_json, "siem",
                                                  now, NULL));
        testrun(OV_LICENSE_REVOKED ==
                ov_license_store_install(store, signed_json, now));

        // restore state/CRL for subsequent clock tests
        char *fresh_crl = sign_crl(priv, "LIC-OTHER", now + 100);
        testrun(fresh_crl);
        testrun(ov_license_store_apply_crl(store, fresh_crl));
        free(fresh_crl);
        testrun(OV_LICENSE_OK == STATUS(now));
    }

    // first merge in store_now_locked returns clamped persisted last_seen
    // rather than smaller initial clock time
    {
        char state_json[256] = {0};
        snprintf(state_json, sizeof(state_json),
                 "{\"crl_updated_at\":%" PRId64 ",\"crl_seen\":true,"
                 "\"last_seen\":%" PRId64 "}",
                 now + 100, now + 7200);
        testrun(put(store->state_path, state_json));
        store->state.last_seen = 0;
        store->state.saved_seen = 0;
        store->state.rollback_logged = false;
        // VERY FIRST call must merge state.json and clamp now to now + 7200
        testrun(OV_LICENSE_EXPIRED == STATUS(0));
        testrun(store->state.last_seen >= now + 7200);
    }

    // the clock was later once: it expired, also if the clock is set back
    store->state.last_seen = now + 7200;
    testrun(store_save_state_locked(store));
    store = ov_license_store_free(store);
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(now + 7200 == store->state.last_seen);
    testrun(OV_LICENSE_EXPIRED == STATUS(0));
    // a time asked for is the one used
    testrun(OV_LICENSE_OK == STATUS(now));

#undef STATUS

    free(old_crl);
    free(new_crl);
    free(signed_json);
    free(priv);
    free(pub);
    testrun(!ov_license_store_free(store));
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef enum {
    BUSY_CHECK,
    BUSY_VERIFY,
    BUSY_INSTALL,
    BUSY_REJECT,
    BUSY_STATUS,
    BUSY_RELOAD
} busy_op;

typedef struct {
    ov_license_store *store;
    const char *signed_json;
    int64_t now;
    busy_op op;
    ov_license_status status;
    bool ok;
    char reason[256];
    _Atomic bool started;
} busy_call;

/* One call to the store by another thread, while the test holds its lock */
static void *busy_thread(void *arg) {

    busy_call *call = arg;
    call->started = true;

    switch (call->op) {
    case BUSY_CHECK:
        call->status = ov_license_store_check_feature(
            call->store, "siem", call->now, call->reason,
            sizeof(call->reason));
        break;
    case BUSY_VERIFY:
        call->status = ov_license_store_verify_candidate(
            call->store, call->signed_json, "siem", call->now, NULL);
        break;
    case BUSY_INSTALL:
        call->status = ov_license_store_install(call->store, call->signed_json,
                                                call->now);
        break;
    case BUSY_REJECT:
        call->ok = ov_license_store_reject_id(call->store, "LIC-OTHER", "busy");
        break;
    case BUSY_STATUS: {
        ov_value *status =
            ov_license_store_status_to_value(call->store, call->now);
        call->ok = (NULL != status);
        ov_value_free(status);
        break;
    }
    case BUSY_RELOAD:
        call->ok = ov_license_store_reload(call->store);
        break;
    }

    return NULL;
}

/* Holds the lock of the store for several of its timeouts while op is called
 * by another thread */
static bool busy_run(busy_call *call, busy_op op) {

    pthread_t thread;

    call->op = op;
    call->status = OV_LICENSE_MISSING;
    call->ok = false;
    call->reason[0] = 0;
    call->started = false;

    if (!ov_thread_lock_try_lock(&call->store->lock)) return false;

    if (0 != pthread_create(&thread, NULL, busy_thread, call)) {
        ov_thread_lock_unlock(&call->store->lock);
        return false;
    }

    // (a busy host may start it late: it would find the lock free)
    while (!call->started) usleep(1000);
    usleep(4 * 50 * 1000);

    bool ok = ov_thread_lock_unlock(&call->store->lock);

    return (0 == pthread_join(thread, NULL)) && ok;
}

static int64_t g_wall = 0;
static int64_t g_mono = 0;
static int64_t fake_wall(void) { return g_wall; }
static int64_t fake_mono(void) { return g_mono; }

/* A clock set forward by mistake is used, but not kept: once it is right
 * again, so are the licenses */
static int test_store_clock_jump(void) {

    char dir[] = "/tmp/ov_license_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char *priv = NULL, *pub = NULL;
    testrun(ov_license_keygen_pem(&priv, &pub));

    ov_license_store_config cfg = {0};
    snprintf(cfg.dir, sizeof(cfg.dir), "%s", dir);
    snprintf(cfg.public_key, sizeof(cfg.public_key), "%s/public.pem", dir);
    testrun(put(cfg.public_key, pub));

    ov_license_store *store = ov_license_store_create(cfg);
    testrun(store);

    license_wall_clock = fake_wall;
    license_monotonic_clock = fake_mono;

    const int64_t t = 1800000000;
    const int64_t year = 365 * 24 * 3600;

    // nothing seen before: the clock
    g_wall = t;
    g_mono = 1000;
    testrun(t == store_now_locked(store, 0));
    testrun(t == store->state.last_seen);

    // a clock which goes on with the monotonic one is kept
    g_wall = t + 3600;
    g_mono += 3600;
    testrun(t + 3600 == store_now_locked(store, 0));
    testrun(t + 3600 == store->state.last_seen);

    // a jump forward is used, but kept as far as time went on only
    g_wall = t + 3610 + year;
    g_mono += 10;
    testrun(t + 3610 + year == store_now_locked(store, 0));
    testrun(store->state.last_seen <= t + 3610 + SEEN_SLACK_SECS);

    // set right again: no year in the future, also after a restart
    g_wall = t + 3620;
    g_mono += 10;
    testrun(t + 3620 + SEEN_SLACK_SECS >= store_now_locked(store, 0));
    testrun(store_save_state_locked(store));
    store = ov_license_store_free(store);
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(t + 3610 + SEEN_SLACK_SECS >= store->state.last_seen);
    const int64_t seen = store->state.last_seen;
    testrun(t + 3600 <= seen);

    // set back: the latest time seen is used
    g_wall = t;
    testrun(seen == store_now_locked(store, 0));

    /* After a downtime the latest time seen lags behind, and makes it up
     * with an eighth more than the time going on: the downtime at most */
    g_mono += 1000;
    g_wall = seen + 1000;
    testrun(seen + 1000 == store_now_locked(store, 0));
    testrun(seen + SEEN_SLACK_SECS == store->state.last_seen);

    g_wall += 800;
    g_mono += 800;
    testrun(seen + 1800 == store_now_locked(store, 0));
    testrun(seen + 900 + SEEN_SLACK_SECS == store->state.last_seen);

    g_wall += 80000;
    g_mono += 80000;
    testrun(seen + 81800 == store_now_locked(store, 0));
    testrun(seen + 81800 == store->state.last_seen);

    // made up: a jump now is not kept either
    g_wall += 10 + year;
    g_mono += 10;
    testrun(seen + 81810 + year == store_now_locked(store, 0));
    testrun(seen + 81800 + 1000 + 10 + SEEN_SLACK_SECS >=
            store->state.last_seen);

    /* A restart of the same boot while the clock is ahead: it was down as
     * long as the monotonic clock went on, the rest is not made up */
    g_wall = store->state.last_seen + 5;
    g_mono += 10;
    testrun(g_wall == store_now_locked(store, 0));
    testrun(g_wall == store->state.last_seen);
    testrun(store_save_state_locked(store));
    store = ov_license_store_free(store);
    g_mono += 100;
    store = ov_license_store_create(cfg);
    testrun(store);
    const int64_t before = store->state.last_seen;
    testrun(g_wall == before);

    g_wall = before + 7200;
    testrun(before + 7200 == store_now_locked(store, 0));
    g_wall += 8000;
    g_mono += 8000;
    testrun(before + 15200 == store_now_locked(store, 0));
    testrun(before + 8000 + 100 + SEEN_SLACK_SECS == store->state.last_seen);

    // after a boot the monotonic clock proves nothing: made up as before
    char path[PATH_MAX] = {0};
    char state[256] = {0};
    snprintf(path, sizeof(path), "%s/state.json", dir);
    snprintf(state, sizeof(state),
             "{\"crl_updated_at\":0,\"crl_seen\":false,"
             "\"last_seen\":%" PRId64 ",\"boot_id\":\"another boot\","
             "\"boot_seen\":%" PRId64 "}",
             before, g_mono);
    store = ov_license_store_free(store);
    testrun(put(path, state));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(before == store->state.last_seen);

    g_wall = before + 7200;
    g_mono += 100;
    testrun(before + 7200 == store_now_locked(store, 0));
    g_wall += 8000;
    g_mono += 8000;
    testrun(before + 15200 == store_now_locked(store, 0));
    testrun(before + 8000 + 1000 + SEEN_SLACK_SECS == store->state.last_seen);

    /* Cannot be saved (its directory would be a file): tried again each
     * minute, not with each check */
    char blocked[PATH_MAX] = {0};
    snprintf(blocked, sizeof(blocked), "%s/blocked", dir);
    testrun(put(blocked, "x"));
    char state_path[sizeof(store->state_path)] = {0};
    memcpy(state_path, store->state_path, sizeof(state_path));
    snprintf(store->state_path, sizeof(store->state_path), "%s/blocked/s", dir);
    store->state.saved_seen = 0;
    testrun(0 < store_now_locked(store, 0));
    testrun(store->state.save_failed);
    testrun(0 == store->state.saved_seen);

    // possible again: not before the minute is over
    memcpy(store->state_path, state_path, sizeof(state_path));
    g_wall += STATE_SAVE_RETRY_SECS - 1;
    g_mono += STATE_SAVE_RETRY_SECS - 1;
    testrun(0 < store_now_locked(store, 0));
    testrun(0 == store->state.saved_seen);
    g_wall += 1;
    g_mono += 1;
    testrun(0 < store_now_locked(store, 0));
    testrun(store->state.last_seen == store->state.saved_seen);
    testrun(!store->state.save_failed);

    license_wall_clock = clock_wall;
    license_monotonic_clock = clock_monotonic;

    free(priv);
    free(pub);
    testrun(!ov_license_store_free(store));
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A store in use by another thread is waited for: it neither makes a license
 * invalid nor a feature unlicensed */
static int test_store_busy(void) {

    char dir[] = "/tmp/ov_license_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char *priv = NULL, *pub = NULL;
    testrun(ov_license_keygen_pem(&priv, &pub));

    ov_license_store_config cfg = {0};
    snprintf(cfg.dir, sizeof(cfg.dir), "%s", dir);
    snprintf(cfg.public_key, sizeof(cfg.public_key), "%s/public.pem", dir);
    testrun(put(cfg.public_key, pub));

    ov_license_store *store = ov_license_store_create(cfg);
    testrun(store);

    int64_t now = (int64_t)time(NULL);
    ov_license lic = make_sample_license("LIC-BUSY", now - 60, now + 3600);
    char *signed_json = NULL;
    testrun(ov_license_sign(&lic, priv, &signed_json));
    testrun(OV_LICENSE_OK == ov_license_store_install(store, signed_json, now));

    // (the lock is held for 4 of these timeouts)
    store->lock.timeout = (struct timespec){.tv_nsec = 50 * 1000 * 1000};

    busy_call call = {.store = store, .signed_json = signed_json, .now = now};

    testrun(busy_run(&call, BUSY_CHECK));
    testrun(OV_LICENSE_OK == call.status);
    testrun(!strstr(call.reason, "unavailable"));

    testrun(busy_run(&call, BUSY_VERIFY));
    testrun(OV_LICENSE_OK == call.status);

    testrun(busy_run(&call, BUSY_INSTALL));
    testrun(OV_LICENSE_OK == call.status);

    testrun(busy_run(&call, BUSY_STATUS));
    testrun(call.ok);

    testrun(busy_run(&call, BUSY_REJECT));
    testrun(call.ok);
    testrun(1 == store->local_rejected->count);

    // only the reload is skipped, it comes again
    testrun(busy_run(&call, BUSY_RELOAD));
    testrun(!call.ok);
    testrun(ov_license_store_reload(store));

    // the lock held by the calling thread itself is a misuse, no wait
    char reason[256] = {0};
    testrun(ov_thread_lock_try_lock(&store->lock));
    testrun(OV_LICENSE_MISSING == ov_license_store_check_feature(
                                      store, "siem", now, reason,
                                      sizeof(reason)));
    testrun(0 == strcmp("license store unavailable", reason));
    testrun(ov_thread_lock_unlock(&store->lock));

    free(signed_json);
    free(priv);
    free(pub);
    testrun(!ov_license_store_free(store));
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What was verified is not lost, what was revoked stays revoked */
static int test_store_keeps(void) {

    char dir[] = "/tmp/ov_license_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char *priv = NULL, *pub = NULL, *priv2 = NULL, *pub2 = NULL;
    testrun(ov_license_keygen_pem(&priv, &pub));
    testrun(ov_license_keygen_pem(&priv2, &pub2));

    ov_license_store_config cfg = {0};
    snprintf(cfg.dir, sizeof(cfg.dir), "%s", dir);
    snprintf(cfg.public_key, sizeof(cfg.public_key), "%s/public.pem", dir);
    testrun(put(cfg.public_key, pub));

    ov_license_store *store = ov_license_store_create(cfg);
    testrun(store);

    int64_t now = (int64_t)time(NULL);
    ov_license lic = make_sample_license("LIC-KEEP-1", now - 60, now + 3600);
    char *signed_json = NULL;
    testrun(ov_license_sign(&lic, priv, &signed_json));
    testrun(OV_LICENSE_OK == ov_license_store_install(store, signed_json, now));

#define STATUS(time) ov_license_store_check_feature(store, "siem", time, NULL, 0)

    // written right now, gone
    testrun(put(store->license_path, "{\"versi"));
    testrun(ov_license_store_reload(store));
    testrun(OV_LICENSE_OK == STATUS(now));
    testrun(0 == unlink(store->license_path));
    testrun(ov_license_store_reload(store));
    testrun(OV_LICENSE_OK == STATUS(now));
    testrun(store->kept);

    ov_value *st_kept = ov_license_store_status_to_value(store, now);
    testrun(st_kept != NULL);
    testrun(ov_value_is_true(ov_value_object_get(st_kept, "kept")));
    st_kept = ov_value_free(st_kept);

    // expires as before
    testrun(OV_LICENSE_EXPIRED == STATUS(now + 3601));

    // there again
    testrun(put(store->license_path, signed_json));
    testrun(ov_license_store_reload(store));
    testrun(OV_LICENSE_OK == STATUS(now));
    testrun(!store->kept);

    st_kept = ov_license_store_status_to_value(store, now);
    testrun(st_kept != NULL);
    testrun(ov_value_is_false(ov_value_object_get(st_kept, "kept")));
    st_kept = ov_value_free(st_kept);

    // an older CRL, at the API and as a file, or none at all
    char *old_crl = sign_crl(priv, NULL, now - 10);
    char *new_crl = sign_crl(priv, "LIC-KEEP-1", now);
    testrun(old_crl && new_crl);
    testrun(ov_license_store_apply_crl(store, old_crl));
    testrun(OV_LICENSE_OK == STATUS(now));
    testrun(ov_license_store_apply_crl(store, new_crl));
    testrun(OV_LICENSE_REVOKED == STATUS(now));
    testrun(!ov_license_store_apply_crl(store, old_crl));
    testrun(OV_LICENSE_REVOKED == STATUS(now));

    // a list without a date is not the newest
    char *undated = sign_crl(priv, "LIC-OTHER", 0);
    testrun(undated && !strstr(undated, "updated_at"));
    testrun(!ov_license_store_apply_crl(store, undated));
    testrun(OV_LICENSE_REVOKED == STATUS(now));
    free(undated);
    testrun(put(store->crl_path, old_crl));
    testrun(ov_license_store_reload(store));
    testrun(OV_LICENSE_REVOKED == STATUS(now));
    testrun(0 == unlink(store->crl_path));
    testrun(ov_license_store_reload(store));
    testrun(OV_LICENSE_REVOKED == STATUS(now));

    // signed with the key before
    testrun(put(store->config.public_key, pub2));
    testrun(ov_license_store_reload(store));
    testrun(OV_LICENSE_INVALID_SIGNATURE == STATUS(now));
    testrun(!store->signed_crl);

#undef STATUS

    // not larger than what is read again
    size_t large = OV_LICENSE_FILE_MAX + 1;
    char *text = calloc(1, large + 1);
    testrun(text);
    memset(text, ' ', large);
    testrun(!put(store->license_path, text));
    free(text);

    free(old_crl);
    free(new_crl);
    free(signed_json);
    free(priv);
    free(pub);
    free(priv2);
    free(pub2);
    testrun(!ov_license_store_free(store));
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

static size_t damaged_count(const char *dir) {

    size_t count = 0;
    DIR *d = opendir(dir);
    if (!d) return 0;
    const struct dirent *entry = NULL;
    while (NULL != (entry = readdir(d)))
        if (0 == strncmp(entry->d_name, "rejected.json.damaged-", 22)) count++;
    closedir(d);
    return count;
}

/* A damaged rejected.json was ignored, and replaced by the next ID rejected */
static int test_rejected_damaged(void) {

    char dir[] = "/tmp/ov_license_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    ov_license_store_config cfg = {0};
    snprintf(cfg.dir, sizeof(cfg.dir), "%s", dir);
    snprintf(cfg.public_key, sizeof(cfg.public_key), "%s/public.pem", dir);

    ov_license_store *store = ov_license_store_create(cfg);
    testrun(store);
    testrun(0 == damaged_count(dir));
    testrun(ov_license_store_reject_id(store, "LIC-1", "one"));

    // while in use: they stay, also with the next start
    testrun(put(store->rejected_path, "{\"revo"));
    testrun(ov_license_store_reload(store));
    testrun(1 == damaged_count(dir));
    testrun(ov_license_crl_find(store->local_rejected, "LIC-1"));
    testrun(!ov_license_store_free(store));

    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(1 == damaged_count(dir));
    testrun(ov_license_crl_find(store->local_rejected, "LIC-1"));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s", store->rejected_path);
    testrun(!ov_license_store_free(store));

    // at the start: kept, and not replaced by the next one
    testrun(ov_dir_tree_remove(dir));
    testrun(0 == mkdir(dir, 0700));
    testrun(put(path, "{\"revo"));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(1 == damaged_count(dir));
    testrun(0 != access(path, F_OK));
    testrun(ov_license_store_reject_id(store, "LIC-2", "two"));
    testrun(1 == damaged_count(dir));
    testrun(!ov_license_store_free(store));

    // too large
    testrun(ov_dir_tree_remove(dir));
    testrun(0 == mkdir(dir, 0700));
    testrun(put(path, "{}"));
    testrun(0 == truncate(path, OV_LICENSE_FILE_MAX + 1));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(1 == damaged_count(dir));
    testrun(!ov_license_store_free(store));

    // no file, but something which cannot be read: left there
    testrun(ov_dir_tree_remove(dir));
    testrun(0 == mkdir(dir, 0700));
    testrun(0 == mkdir(path, 0700));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(0 == damaged_count(dir));
    testrun(0 == access(path, F_OK));

    // and not replaced: the IDs within were lost. Until it can be read again
    testrun(!ov_license_store_reject_id(store, "LIC-3", "three"));
    testrun(!ov_license_store_unreject_id(store, "LIC-3"));
    testrun(0 == rmdir(path));
    testrun(put(path, "{\"version\":1,\"updated_at\":\"2026-01-01T00:00:00Z\",\"revoked\":["
                      "{\"id\":\"LIC-1\",\"revoked_at\":\"2026-01-01T00:00:00Z\",\"reason\":\"one\"}]}"));
    testrun(ov_license_store_reject_id(store, "LIC-3", "three"));
    testrun(ov_license_crl_find(store->local_rejected, "LIC-1"));
    testrun(!ov_license_store_free(store));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(ov_license_crl_find(store->local_rejected, "LIC-1"));
    testrun(ov_license_crl_find(store->local_rejected, "LIC-3"));

    // the directory cannot be reached: nobody knows whether there is a file
    testrun(!ov_license_store_free(store));
    char real[PATH_MAX + 8] = {0};
    snprintf(real, sizeof(real), "%s.real", dir);
    testrun(0 == rename(dir, real));
    testrun(0 == symlink(dir, dir));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(!ov_license_store_reject_id(store, "LIC-5", "five"));
    testrun(!store_save_state_locked(store));
    testrun(0 == unlink(dir));
    testrun(0 == rename(real, dir));
    testrun(ov_license_store_reject_id(store, "LIC-5", "five"));
    testrun(ov_license_crl_find(store->local_rejected, "LIC-1"));

    // the same without a state: there is none, once the directory is back
    testrun(!ov_license_store_free(store));
    char state[PATH_MAX + 16] = {0};
    snprintf(state, sizeof(state), "%s/state.json", dir);
    unlink(state);
    testrun(0 == rename(dir, real));
    testrun(0 == symlink(dir, dir));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(!store_save_state_locked(store));
    testrun(0 == unlink(dir));
    testrun(0 == rename(real, dir));
    testrun(store_save_state_locked(store));
    testrun(0 == access(state, F_OK));
    testrun(ov_license_store_reload(store));

    // read once: the list in use is written
    testrun(0 == unlink(path));
    testrun(0 == mkdir(path, 0700));
    testrun(ov_license_store_reload(store));
    testrun(0 == rmdir(path));
    testrun(ov_license_store_reject_id(store, "LIC-4", "four"));
    testrun(ov_license_crl_find(store->local_rejected, "LIC-1"));
    testrun(!ov_license_store_free(store));

    // the state as well: what it has may be newer
    testrun(ov_dir_tree_remove(dir));
    testrun(0 == mkdir(dir, 0700));
    snprintf(path, sizeof(path), "%s/state.json", dir);
    testrun(put(path, "{\"crl_updated_at\":9,\"crl_seen\":true,"
                      "\"last_seen\":5}"));
    char aside[PATH_MAX + 8] = {0};
    snprintf(aside, sizeof(aside), "%s.aside", path);
    testrun(0 == rename(path, aside));
    testrun(0 == mkdir(path, 0700));
    store = ov_license_store_create(cfg);
    testrun(store);
    testrun(0 == strcmp(path, store->state_path));
    testrun(!store_save_state_locked(store));
    testrun(0 == rmdir(path));
    testrun(0 == rename(aside, path));
    testrun(store_save_state_locked(store));
    testrun(9 == store->state.crl_updated_at);
    testrun(!ov_license_store_free(store));

    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/* Neither a key is replaced, nor something signed which is refused later */
static int test_issuer(void) {

    char dir[] = "/tmp/ov_license_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char priv_path[PATH_MAX], pub_path[PATH_MAX];
    snprintf(priv_path, sizeof(priv_path), "%s/issuer.key", dir);
    snprintf(pub_path, sizeof(pub_path), "%s/public.pem", dir);

    testrun(ov_license_keygen_files(priv_path, pub_path));
    char *priv = read_text_file(priv_path);
    testrun(priv);
    testrun(!ov_license_keygen_files(priv_path, pub_path));
    testrun(0 == unlink(pub_path));
    testrun(!ov_license_keygen_files(priv_path, pub_path));
    testrun(0 != access(pub_path, F_OK));
    char *again = read_text_file(priv_path);
    testrun(again && (0 == strcmp(priv, again)));

    char *out = NULL;
    ov_license lic = make_sample_license("LIC-1", 100, 200);
    testrun(ov_license_sign(&lic, priv, &out));
    free(out);
    out = NULL;

    snprintf(lic.features[0], OV_LICENSE_FEATURE_MAX, "sip gateway");
    testrun(!ov_license_sign(&lic, priv, &out));
    lic = make_sample_license("LIC-1", 200, 100);
    testrun(!ov_license_sign(&lic, priv, &out));
    testrun(!out);

    free(priv);
    free(again);
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

static int test_hardening(void) {

    char *priv = NULL, *pub = NULL;
    testrun(ov_license_keygen_pem(&priv, &pub));

    /* 1. Oversized envelope (> OV_LICENSE_FILE_MAX) rejected cleanly */
    size_t big_len = OV_LICENSE_FILE_MAX + 2;
    char *big = malloc(big_len + 1);
    testrun(big != NULL);
    memset(big, ' ', big_len);
    big[0] = '{';
    big[big_len - 1] = '}';
    big[big_len] = '\0';
    testrun(OV_LICENSE_INVALID_FORMAT ==
            ov_license_verify(big, pub, 0, NULL, NULL));
    ov_license *dec = NULL;
    testrun(!ov_license_decode_unverified(big, &dec));
    testrun(NULL == dec);
    free(big);

    /* 2. Embedded NUL in signed payload rejected */
    const uint8_t nul_payload[] =
        "{\"version\":1,\"id\":\"LIC-NUL\",\"customer\":\"Org\","
        "\"features\":[\"siem\"]}\0trailing";
    size_t nul_len = sizeof(nul_payload) - 1;
    uint8_t sig[ED25519_SIG_LEN] = {0};
    testrun(ed25519_sign_bytes(nul_payload, nul_len, priv, sig));
    uint8_t *b64_p = NULL, *b64_s = NULL;
    size_t b64_p_len = 0, b64_s_len = 0;
    testrun(ov_base64_encode(nul_payload, nul_len, &b64_p, &b64_p_len));
    testrun(ov_base64_encode(sig, sizeof(sig), &b64_s, &b64_s_len));
    char nul_env[2048] = {0};
    snprintf(nul_env, sizeof(nul_env),
             "{\"version\":1,\"payload\":\"%s\",\"signature\":\"%s\"}",
             (char *)b64_p, (char *)b64_s);
    free(b64_p);
    free(b64_s);
    testrun(OV_LICENSE_INVALID_FORMAT ==
            ov_license_verify(nul_env, pub, 0, NULL, &dec));
    testrun(NULL == dec);
    testrun(!ov_license_decode_unverified(nul_env, &dec));

    /* 3. Structural domain separation: license vs CRL and hybrid objects */
    ov_license lic = make_sample_license("LIC-SEP-1", 100, 2000000000);
    char *signed_lic = NULL;
    testrun(ov_license_sign(&lic, priv, &signed_lic));
    ov_license_crl *crl_out = NULL;
    testrun(!ov_license_crl_verify(signed_lic, pub, &crl_out));
    testrun(NULL == crl_out);
    free(signed_lic);

    ov_license_crl *crl = ov_license_crl_create();
    testrun(crl);
    testrun(ov_license_crl_add(crl, "LIC-SEP-1", 100, "test"));
    char *signed_crl = NULL;
    testrun(ov_license_crl_sign(crl, priv, &signed_crl));
    testrun(OV_LICENSE_INVALID_FORMAT ==
            ov_license_verify(signed_crl, pub, 200, NULL, &dec));
    testrun(NULL == dec);
    free(signed_crl);
    crl = ov_license_crl_free(crl);

    ov_value *hybrid = ov_value_json_decode(
        "{\"version\":1,\"id\":\"LIC-HYB\",\"customer\":\"Org\","
        "\"features\":[\"siem\"],\"revoked\":[]}");
    testrun(hybrid != NULL);
    testrun(NULL == license_from_value(hybrid));
    testrun(NULL == crl_from_value(hybrid));
    ov_value_free(hybrid);

    // an entry without a date has none, and is written without
    ov_value *undated = ov_value_json_decode(
        "{\"version\":1,\"revoked\":[{\"id\":\"LIC-1\"},"
        "{\"id\":\"LIC-2\",\"revoked_at\":\"1970-01-01T00:01:40Z\"}]}");
    testrun(undated);
    crl = crl_from_value(undated);
    testrun(crl);
    ov_value_free(undated);
    testrun(0 == ov_license_crl_find(crl, "LIC-1")->revoked_at);
    testrun(100 == ov_license_crl_find(crl, "LIC-2")->revoked_at);
    undated = ov_license_crl_to_value(crl);
    testrun(!ov_value_pointer_get(undated, "/revoked/0/revoked_at"));
    testrun(ov_value_pointer_get(undated, "/revoked/1/revoked_at"));
    ov_value_free(undated);
    // added without one: now
    testrun(ov_license_crl_add(crl, "LIC-1", 0, NULL));
    testrun(100 < ov_license_crl_find(crl, "LIC-1")->revoked_at);
    crl = ov_license_crl_free(crl);

    /* 4. CRL cap enforced in ov_license_crl_add and crl_from_value */
    crl = ov_license_crl_create();
    testrun(crl != NULL);
    char idbuf[32] = {0};
    for (size_t i = 0; i < OV_LICENSE_CRL_MAX; i++) {
        snprintf(idbuf, sizeof(idbuf), "LIC-%zu", i);
        testrun(ov_license_crl_add(crl, idbuf, 100, "r"));
    }
    testrun(OV_LICENSE_CRL_MAX == crl->count);
    /* Updating existing entry at capacity still works; new entry is rejected */
    testrun(ov_license_crl_add(crl, "LIC-0", 101, "updated"));
    testrun(!ov_license_crl_add(crl, "LIC-OVERFLOW", 102, "too many"));

    ov_value *oversized_crl = ov_license_crl_to_value(crl);
    testrun(oversized_crl != NULL);
    ov_value *rev_arr = ov_value_object_get(oversized_crl, "revoked");
    ov_value *extra = ov_value_json_decode("{\"id\":\"LIC-OVER\",\"reason\":\"x\"}");
    testrun(ov_value_array_push(rev_arr, extra));
    testrun(NULL == crl_from_value(oversized_crl));
    ov_value_free(oversized_crl);
    crl = ov_license_crl_free(crl);

    /* 5. feature_count > OV_LICENSE_FEATURES_MAX handled safely */
    ov_license corrupt = make_sample_license("LIC-BAD", 100, 200);
    corrupt.feature_count = OV_LICENSE_FEATURES_MAX + 50;
    testrun(ov_license_has_feature(&corrupt, "siem"));
    testrun(!ov_license_has_feature(&corrupt, "nonexistent_feature"));
    testrun(NULL == ov_license_to_value(&corrupt));

    /* 6. Control chars rejected in customer and reason; sec > 59 rejected */
    int64_t ep = 0;
    testrun(!ov_license_time_parse_iso8601("2026-06-15T12:00:60Z", &ep));
    testrun(!ov_license_time_parse_iso8601("2026-12-31T23:59:60Z", &ep));

    ov_value *bad_cust = ov_value_json_decode(
        "{\"version\":1,\"id\":\"LIC-CTRL\",\"customer\":\"Bad\\nOrg\","
        "\"features\":[\"siem\"]}");
    testrun(bad_cust != NULL);
    testrun(NULL == license_from_value(bad_cust));
    ov_value_free(bad_cust);

    crl = ov_license_crl_create();
    testrun(crl != NULL);
    testrun(!ov_license_crl_add(crl, "LIC-1", 100, "bad\nreason"));
    testrun(!ov_license_crl_add(crl, "LIC-1", 100, "bad\x7freason"));
    crl = ov_license_crl_free(crl);

    /* 7. config_from_value: NaN, Inf, overflow, negative, zero, valid */
    const uint64_t def_usec =
        (uint64_t)OV_LICENSE_DEFAULT_RELOAD_SEC * 1000000ULL;
    bool configured = false;
    uint64_t reload_usec = 0;

    ov_value *cfg_val = ov_value_object();
    ov_value *lic_obj = ov_value_object();
    testrun(ov_value_object_set(cfg_val, "license", lic_obj));

    /* NaN -> keeps default */
    testrun(ov_value_object_set(lic_obj, "reload_interval_sec",
                                ov_value_number(NAN)));
    (void)ov_license_store_config_from_value(cfg_val, &configured, &reload_usec);
    testrun(configured);
    testrun(def_usec == reload_usec);

    /* +Inf / -Inf -> keeps default */
    testrun(ov_value_object_set(lic_obj, "reload_interval_sec",
                                ov_value_number(INFINITY)));
    (void)ov_license_store_config_from_value(cfg_val, &configured, &reload_usec);
    testrun(def_usec == reload_usec);

    testrun(ov_value_object_set(lic_obj, "reload_interval_sec",
                                ov_value_number(-INFINITY)));
    (void)ov_license_store_config_from_value(cfg_val, &configured, &reload_usec);
    testrun(def_usec == reload_usec);

    /* Double overflow (> UINT64_MAX / 1e6) -> keeps default */
    testrun(ov_value_object_set(lic_obj, "reload_interval_sec",
                                ov_value_number(1e30)));
    (void)ov_license_store_config_from_value(cfg_val, &configured, &reload_usec);
    testrun(def_usec == reload_usec);

    /* Int64 overflow (> UINT64_MAX / 1e6) -> keeps default */
    testrun(ov_value_object_set(lic_obj, "reload_interval_sec",
                                ov_value_int(INT64_MAX)));
    (void)ov_license_store_config_from_value(cfg_val, &configured, &reload_usec);
    testrun(def_usec == reload_usec);

    /* Negative / zero -> 0 (disabled) */
    testrun(ov_value_object_set(lic_obj, "reload_interval_sec",
                                ov_value_number(-5.0)));
    (void)ov_license_store_config_from_value(cfg_val, &configured, &reload_usec);
    testrun(0 == reload_usec);

    testrun(ov_value_object_set(lic_obj, "reload_interval_sec",
                                ov_value_int(0)));
    (void)ov_license_store_config_from_value(cfg_val, &configured, &reload_usec);
    testrun(0 == reload_usec);

    /* Valid positive double & int */
    testrun(ov_value_object_set(lic_obj, "reload_interval_sec",
                                ov_value_number(42.0)));
    (void)ov_license_store_config_from_value(cfg_val, &configured, &reload_usec);
    testrun(42000000ULL == reload_usec);

    testrun(ov_value_object_set(lic_obj, "reload_interval_sec",
                                ov_value_int(15)));
    (void)ov_license_store_config_from_value(cfg_val, &configured, &reload_usec);
    testrun(15000000ULL == reload_usec);

    // a path which is too long: the default, and told
    char too_long[PATH_MAX + 1] = {0};
    memset(too_long, 'x', PATH_MAX);
    testrun(ov_value_object_set(lic_obj, "path", ov_value_string(too_long)));
    testrun(ov_value_object_set(lic_obj, "crl", ov_value_string("/crl")));
    testrun(ov_log_forward_start("test"));
    ov_license_store_config paths =
        ov_license_store_config_from_value(cfg_val, &configured, &reload_usec);
    ov_log_entry *told = ov_log_forward_take(10, SIZE_MAX);
    ov_log_forward_stop();
    testrun(configured);
    testrun(0 == paths.dir[0]);
    testrun(0 == strcmp("/crl", paths.crl_file));
    testrun(told && strstr(told->message, "license/path") && !told->next);
    ov_log_entry_free(told);
    ov_value_free(cfg_val);

    /* 8. verify_candidate, remove, explicit target parent dirs, and
     *    reject/unreject persistence-failure rollback */
    char dir[] = "/tmp/ov_license_hard_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    ov_license_store_config scfg = {0};
    scfg.public_key_pem = pub;
    snprintf(scfg.dir, sizeof(scfg.dir), "%s/store", dir);
    snprintf(scfg.license_file, sizeof(scfg.license_file),
             "%s/nested_lic/sub/custom_license.json", dir);
    snprintf(scfg.crl_file, sizeof(scfg.crl_file),
             "%s/nested_crl/sub/custom_crl.json", dir);

    ov_license_store *store = ov_license_store_create(scfg);
    testrun(store != NULL);

    int64_t now = (int64_t)time(NULL);
    ov_license vlic = make_sample_license("LIC-CAND-1", now - 60, now + 3600);
    char *signed_vlic = NULL;
    testrun(ov_license_sign(&vlic, priv, &signed_vlic));

    /* verify_candidate: valid, feature denied, tampered */
    ov_license *cand_out = NULL;
    testrun(OV_LICENSE_OK ==
            ov_license_store_verify_candidate(store, signed_vlic, "siem", now,
                                              &cand_out));
    testrun(cand_out != NULL && 0 == strcmp(cand_out->id, "LIC-CAND-1"));
    cand_out = ov_license_free(cand_out);

    testrun(OV_LICENSE_FEATURE_DENIED ==
            ov_license_store_verify_candidate(store, signed_vlic, "turn", now,
                                              &cand_out));
    cand_out = ov_license_free(cand_out);

    testrun(OV_LICENSE_INVALID_FORMAT ==
            ov_license_store_verify_candidate(store, "{bad", "siem", now,
                                              &cand_out));
    testrun(NULL == cand_out);

    /* install & apply_crl create nested parent dirs for explicit file paths */
    testrun(OV_LICENSE_OK == ov_license_store_install(store, signed_vlic, now));
    testrun(0 == access(scfg.license_file, F_OK));

    char *empty_crl = sign_crl(priv, NULL, now);
    testrun(empty_crl && ov_license_store_apply_crl(store, empty_crl));
    testrun(0 == access(scfg.crl_file, F_OK));
    free(empty_crl);

    /* remove removes active license & is idempotent when already missing */
    testrun(ov_license_store_remove(store));
    testrun(OV_LICENSE_MISSING ==
            ov_license_store_check_feature(store, "siem", now, NULL, 0));
    testrun(ov_license_store_remove(store));

    /* Reinstall to test reject/unreject persistence-failure rollback */
    testrun(OV_LICENSE_OK == ov_license_store_install(store, signed_vlic, now));

    /* Make rejected_path unwritable by creating a non-empty directory at its
     * path so rename() fails with EISDIR/ENOTEMPTY */
    testrun(ensure_dir(scfg.dir));
    testrun(0 == mkdir(store->rejected_path, 0700));
    char blocker[PATH_MAX] = {0};
    snprintf(blocker, sizeof(blocker), "%s/keep", store->rejected_path);
    testrun(put(blocker, "x"));

    /* reject_id must fail AND rollback in-memory local_rejected */
    testrun(!ov_license_store_reject_id(store, "LIC-CAND-1", "fail persist"));
    testrun(NULL == ov_license_crl_find(store->local_rejected, "LIC-CAND-1"));
    testrun(OV_LICENSE_OK ==
            ov_license_store_check_feature(store, "siem", now, NULL, 0));

    /* Remove blocker dir, reject successfully, then re-introduce blocker and
     * verify unreject_id fails AND rolls back! */
    testrun(0 == unlink(blocker));
    testrun(0 == rmdir(store->rejected_path));
    testrun(ov_license_store_reject_id(store, "LIC-CAND-1", "persisted"));
    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_check_feature(store, "siem", now, NULL, 0));
    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_verify_candidate(store, signed_vlic, "siem", now,
                                              NULL));

    /* Also verify updating an existing rejection rolls back on persist fail */
    testrun(0 == unlink(store->rejected_path));
    testrun(0 == mkdir(store->rejected_path, 0700));
    testrun(put(blocker, "x"));

    testrun(!ov_license_store_reject_id(store, "LIC-CAND-1", "new reason"));
    const ov_license_revocation *rev =
        ov_license_crl_find(store->local_rejected, "LIC-CAND-1");
    testrun(rev != NULL && 0 == strcmp(rev->reason, "persisted"));

    testrun(!ov_license_store_unreject_id(store, "LIC-CAND-1"));
    rev = ov_license_crl_find(store->local_rejected, "LIC-CAND-1");
    testrun(rev != NULL && 0 == strcmp(rev->reason, "persisted"));
    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_check_feature(store, "siem", now, NULL, 0));

    free(signed_vlic);
    store = ov_license_store_free(store);
    testrun(ov_dir_tree_remove(dir));

    /* 9. store_seen_bound_locked saturates against INT64_MAX overflow, and
     *    install/verify_candidate observe state.json updates written externally */
    char dir2[] = "/tmp/ov_license_state_XXXXXX";
    testrun(NULL != mkdtemp(dir2));

    ov_license_store_config scfg2 = {0};
    scfg2.public_key_pem = pub;
    snprintf(scfg2.dir, sizeof(scfg2.dir), "%s/store", dir2);

    ov_license_store *store2 = ov_license_store_create(scfg2);
    testrun(store2 != NULL);

    /* Saturating bound: anchor_seen near INT64_MAX must not overflow negative */
    store2->state.anchored = false;
    store2->state.last_seen = INT64_MAX - 10;
    int64_t bound = store_seen_bound_locked(store2, INT64_MAX, 1000);
    testrun(INT64_MAX == bound);
    bound = store_seen_bound_locked(store2, INT64_MAX, 5000);
    testrun(INT64_MAX == bound);
    store2 = ov_license_store_free(store2);

    /* External state.json update (crl_seen=true without CRL on disk) must be
     * picked up by verify_candidate and install without explicit reload */
    store2 = ov_license_store_create(scfg2);
    testrun(store2 != NULL);
    ov_license elic = make_sample_license("LIC-EXT-1", now - 60, now + 3600);
    char *signed_elic = NULL;
    testrun(ov_license_sign(&elic, priv, &signed_elic));
    testrun(OV_LICENSE_OK ==
            ov_license_store_verify_candidate(store2, signed_elic, "siem", now,
                                              NULL));

    testrun(ensure_dir(scfg2.dir));
    testrun(put(store2->state_path,
                "{\"crl_updated_at\":1,\"crl_seen\":true,\"last_seen\":1}"));
    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_verify_candidate(store2, signed_elic, "siem", now,
                                              NULL));
    testrun(OV_LICENSE_REVOKED ==
            ov_license_store_install(store2, signed_elic, now));

    /* External state.json advancing last_seen past license expiry must cause
     * verify_candidate and install (with now_utc==0) to return EXPIRED */
    char state_file[PATH_MAX] = {0};
    snprintf(state_file, sizeof(state_file), "%s", store2->state_path);
    store2 = ov_license_store_free(store2);
    testrun(0 == unlink(state_file));

    store2 = ov_license_store_create(scfg2);
    testrun(store2 != NULL);
    char future_state[256] = {0};
    snprintf(future_state, sizeof(future_state),
             "{\"crl_updated_at\":0,\"crl_seen\":false,\"last_seen\":%" PRId64
             "}",
             now + 7200);
    testrun(put(store2->state_path, future_state));
    testrun(OV_LICENSE_EXPIRED ==
            ov_license_store_verify_candidate(store2, signed_elic, "siem", 0,
                                              NULL));
    testrun(OV_LICENSE_EXPIRED ==
            ov_license_store_install(store2, signed_elic, 0));

    free(signed_elic);
    store2 = ov_license_store_free(store2);
    testrun(ov_dir_tree_remove(dir2));

    free(priv);
    free(pub);
    return testrun_log_success();
}

int all_tests(void) {

    testrun_init();
    testrun_test(test_iso8601);
    testrun_test(test_classification);
    testrun_test(test_sign_verify_and_tamper);
    testrun_test(test_store_lifecycle_and_embedded_key);
    testrun_test(test_store_keeps);
    testrun_test(test_rejected_damaged);
    testrun_test(test_store_restart);
    testrun_test(test_store_busy);
    testrun_test(test_store_clock_jump);
    testrun_test(test_issuer);
    testrun_test(test_hardening);
    return testrun_counter;
}

testrun_run(all_tests);
