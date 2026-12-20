/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_source_file_test.c
        @author         Markus Toepfer

        @date           2026-12-10

        @brief          Unit tests for ov_source_file and ov_copyright.

        ------------------------------------------------------------------------
*/
#include "ov_source_file.c"
#include <ov_test/testrun.h>
#include <sys/stat.h>

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

static bool file_exists_nonempty(const char *path) {

    struct stat st = {0};
    if (0 != stat(path, &st))
        return false;

    return S_ISREG(st.st_mode) && (st.st_size > 0);
}

/*----------------------------------------------------------------------------*/

static char *read_entire_file(const char *path) {

    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;

    if (0 != fseek(f, 0, SEEK_END)) {
        fclose(f);
        return NULL;
    }

    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);

    char *buf = calloc((size_t)sz + 1u, 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }

    if (sz > 0 && (size_t)sz != fread(buf, 1, (size_t)sz, f)) {
        free(buf);
        fclose(f);
        return NULL;
    }

    fclose(f);
    return buf;
}

/*----------------------------------------------------------------------------*/

static void remove_project_tree(const char *base_dir, const char *name) {

    char p[PATH_MAX] = {0};

    snprintf(p, sizeof(p), "%s/%s/include/%s.h", base_dir, name, name);
    unlink(p);
    snprintf(p, sizeof(p), "%s/%s/src/%s.c", base_dir, name, name);
    unlink(p);
    snprintf(p, sizeof(p), "%s/%s/src/%s_test.c", base_dir, name, name);
    unlink(p);
    snprintf(p, sizeof(p), "%s/%s/makefile", base_dir, name);
    unlink(p);
    snprintf(p, sizeof(p), "%s/%s/copyright/copyright", base_dir, name);
    unlink(p);
    snprintf(p, sizeof(p), "%s/%s/copyright/license.txt", base_dir, name);
    unlink(p);

    snprintf(p, sizeof(p), "%s/%s/include", base_dir, name);
    rmdir(p);
    snprintf(p, sizeof(p), "%s/%s/src", base_dir, name);
    rmdir(p);
    snprintf(p, sizeof(p), "%s/%s/copyright", base_dir, name);
    rmdir(p);
    snprintf(p, sizeof(p), "%s/%s", base_dir, name);
    rmdir(p);
}

/*----------------------------------------------------------------------------*/

static int test_ov_copyright_headers_and_licenses(void) {

    ov_copyright apache = ov_copyright_apache_version_2();
    ov_copyright mit = ov_copyright_mit();
    ov_copyright bsd3 = ov_copyright_bsd_3clause();
    ov_copyright gpl3 = ov_copyright_gpl_version_3();
    ov_copyright reserved = ov_copyright_reserved();

    testrun(NULL != apache.generate_header_string);
    testrun(NULL != apache.generate_full_text_licence);
    testrun(NULL != mit.generate_header_string);
    testrun(NULL != bsd3.generate_header_string);
    testrun(NULL != gpl3.generate_header_string);
    testrun(NULL != gpl3.generate_full_text_licence);
    testrun(NULL != reserved.generate_header_string);

    char *hdr = apache.generate_header_string("/***\n", NULL, "2026", "DLR",
                                              "note", "*/\n", 4, true, NULL);
    testrun(NULL != hdr);
    testrun(NULL != strstr(hdr, "Apache License, Version 2.0"));
    testrun(NULL != strstr(hdr, "2026"));
    testrun(NULL != strstr(hdr, "DLR"));
    free(hdr);

    char *full = apache.generate_full_text_licence(NULL);
    testrun(NULL != full);
    testrun(NULL != strstr(full, "Apache License"));
    free(full);

    /* GPLv3 requires a valid ov_copyright_gpl_v3_parameter pointer */
    testrun(NULL == gpl3.generate_header_string(NULL, NULL, "2026", "DLR", NULL,
                                                NULL, 0, true, NULL));
    testrun(NULL == gpl3.generate_full_text_licence(NULL));

    ov_source_file_gpl_v3_types types[] = {GENERAL, LESSER, AFFERO};
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        ov_copyright_gpl_v3_parameter param = {.type = types[i],
                                               .program_name = "ov_demo"};
        hdr = gpl3.generate_header_string(NULL, NULL, "2026", "DLR", NULL, NULL,
                                          0, true, &param);
        testrun(NULL != hdr);
        testrun(NULL != strstr(hdr, "ov_demo"));
        free(hdr);

        full = gpl3.generate_full_text_licence(&param);
        testrun(NULL != full);
        testrun(strlen(full) > 100);
        free(full);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_source_file_insert_at_each_line(void) {

    testrun(NULL == ov_source_file_insert_at_each_line(NULL, "> ", "\n"));

    /* A text without newline was refused (NULL), and the line behind the
     * last newline was copied without intro and outro. A line ends with a
     * newline or with the text. */
    char *out = ov_source_file_insert_at_each_line("", "# ", NULL);
    testrun(NULL != out);
    testrun(0 == strcmp(out, ""));
    free(out);

    out = ov_source_file_insert_at_each_line("single", "# ", "!");
    testrun(NULL != out);
    testrun(0 == strcmp(out, "# single!"));
    free(out);

    out = ov_source_file_insert_at_each_line("s", NULL, NULL);
    testrun(NULL != out);
    testrun(0 == strcmp(out, "s"));
    free(out);

    out = ov_source_file_insert_at_each_line("\n", "# ", "!");
    testrun(NULL != out);
    testrun(0 == strcmp(out, "\n"));
    free(out);

    /* Intro only */
    out = ov_source_file_insert_at_each_line("line1\nline2\n", "# ", NULL);
    testrun(NULL != out);
    testrun(0 == strcmp(out, "# line1\n# line2\n"));
    free(out);

    /* Intro + outro + empty line + trailing text after last newline */
    out = ov_source_file_insert_at_each_line("a\n\nb\ntail", "[", "]");
    testrun(NULL != out);
    testrun(0 == strcmp(out, "[a]\n\n[b]\n[tail]"));
    free(out);

    /* NULL intro and NULL outro keeps text verbatim */
    out = ov_source_file_insert_at_each_line("x\ny\n", NULL, NULL);
    testrun(NULL != out);
    testrun(0 == strcmp(out, "x\ny\n"));
    free(out);

    /* Empty intro and empty outro */
    out = ov_source_file_insert_at_each_line("x\ny\n", "", "");
    testrun(NULL != out);
    testrun(0 == strcmp(out, "x\ny\n"));
    free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_internal_helpers(void) {

    /* fits */
    testrun(fits(10, 0));
    testrun(fits(10, 9));
    testrun(!fits(10, 10));
    testrun(!fits(10, -1));

    /* name_is_valid */
    testrun(name_is_valid("a"));
    testrun(name_is_valid("_private_123"));
    testrun(name_is_valid("ov_demo_module_01"));
    testrun(!name_is_valid(NULL));
    testrun(!name_is_valid(""));
    testrun(!name_is_valid("1abc"));
    testrun(!name_is_valid("a-b"));
    testrun(!name_is_valid("a b"));
    testrun(!name_is_valid("a/b"));
    testrun(!name_is_valid("a.b"));

    char long_name[210] = {0};
    memset(long_name, 'a', 200);
    testrun(name_is_valid(long_name));
    long_name[200] = 'a';
    testrun(!name_is_valid(long_name));

    /* makefile_comment */
    char *mc = makefile_comment("line1\n\nline2");
    testrun(NULL != mc);
    testrun(0 == strcmp(mc, "#       line1\n#\n#       line2\n"));
    free(mc);

    /* file_path */
    char buf[32] = {0};
    testrun(file_path(buf, sizeof(buf), "/r", "src", "foo", ".c"));
    testrun(0 == strcmp(buf, "/r/src/foo.c"));
    testrun(file_path(buf, sizeof(buf), "/r", NULL, "makefile", NULL));
    testrun(0 == strcmp(buf, "/r/makefile"));
    testrun(!file_path(buf, 5, "/root", "src", "long_name", ".c"));

    /* generate_project_root_path */
    ov_source_file_config cfg = {.project = {.path = "/tmp", .name = "demo"}};
    testrun(!generate_project_root_path(NULL, buf, sizeof(buf)));
    testrun(!generate_project_root_path(&cfg, NULL, sizeof(buf)));
    ov_source_file_config no_path = {.project = {.path = NULL, .name = "demo"}};
    testrun(!generate_project_root_path(&no_path, buf, sizeof(buf)));
    ov_source_file_config no_name = {.project = {.path = "/tmp", .name = NULL}};
    testrun(!generate_project_root_path(&no_name, buf, sizeof(buf)));
    testrun(!generate_project_root_path(&cfg, buf, 5));
    testrun(generate_project_root_path(&cfg, buf, sizeof(buf)));
    testrun(0 == strcmp(buf, "/tmp/demo"));

    /* create_path edge cases */
    testrun(!create_path(NULL, NULL));
    char huge[PATH_MAX + 8];
    memset(huge, 'a', sizeof(huge) - 1);
    huge[sizeof(huge) - 1] = '\0';
    testrun(!create_path(huge, NULL));

    char dir_tmpl[] = "/tmp/ov_src_helpers_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    /* Nested directory creation and idempotent existing check */
    char nested[PATH_MAX] = {0};
    snprintf(nested, sizeof(nested), "%s/a/b/c", tmpdir);
    testrun(create_path(nested, NULL));
    testrun(create_path(nested, NULL));

    /* Blocking file prevents creating subdirectory under it */
    char blocker[PATH_MAX] = {0};
    snprintf(blocker, sizeof(blocker), "%s/file_blocker", tmpdir);
    FILE *bf = fopen(blocker, "w");
    testrun(NULL != bf);
    fputs("x", bf);
    fclose(bf);

    char under_blocker[PATH_MAX] = {0};
    snprintf(under_blocker, sizeof(under_blocker), "%s/child", blocker);
    testrun(!create_path(under_blocker, NULL));

    /* NULL argument guards on internal creators */
    testrun(!create_file(NULL, ".c", "x", tmpdir, NULL, NULL));
    testrun(!create_file("x", ".c", NULL, tmpdir, NULL, NULL));
    testrun(!create_file("x", ".c", "x", NULL, NULL, NULL));
    testrun(!create_c_header_file(NULL, &cfg, "h", "d", NULL));
    testrun(!create_c_header_file(tmpdir, NULL, "h", "d", NULL));
    testrun(!create_c_header_file(tmpdir, &cfg, NULL, "d", NULL));
    testrun(!create_c_header_file(tmpdir, &cfg, "h", NULL, NULL));
    testrun(!create_c_source_file(NULL, &cfg, "h", "d", NULL));
    testrun(!create_c_source_file(tmpdir, NULL, "h", "d", NULL));
    testrun(!create_c_source_file(tmpdir, &cfg, NULL, "d", NULL));
    testrun(!create_c_source_file(tmpdir, &cfg, "h", NULL, NULL));
    testrun(!create_c_test_file(NULL, &cfg, "h", "d", NULL));
    testrun(!create_c_test_file(tmpdir, NULL, "h", "d", NULL));
    testrun(!create_c_test_file(tmpdir, &cfg, NULL, "d", NULL));
    testrun(!create_c_test_file(tmpdir, &cfg, "h", NULL, NULL));
    testrun(!create_makefile(NULL, &cfg, "c", NULL));
    testrun(!create_makefile(tmpdir, NULL, "c", NULL));
    testrun(!create_makefile(tmpdir, &cfg, NULL, NULL));

    /* Cleanup */
    unlink(blocker);
    rmdir(nested);
    snprintf(nested, sizeof(nested), "%s/a/b", tmpdir);
    rmdir(nested);
    snprintf(nested, sizeof(nested), "%s/a", tmpdir);
    rmdir(nested);
    rmdir(tmpdir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_path_search_and_git_author(void) {

    char dir_tmpl[] = "/tmp/ov_src_search_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    /* path_is_project_top_dir */
    testrun(!path_is_project_top_dir(NULL));
    testrun(!path_is_project_top_dir(tmpdir));

    char inc_dir[PATH_MAX] = {0};
    char src_dir[PATH_MAX] = {0};
    char deep_dir[PATH_MAX] = {0};
    snprintf(inc_dir, sizeof(inc_dir), "%s/include", tmpdir);
    snprintf(src_dir, sizeof(src_dir), "%s/src", tmpdir);
    snprintf(deep_dir, sizeof(deep_dir), "%s/src/sub", tmpdir);

    /* Only include/ present -> not a project top dir */
    testrun(0 == mkdir(inc_dir, 0755));
    testrun(!path_is_project_top_dir(tmpdir));

    /* src as regular file -> not a project top dir */
    FILE *f = fopen(src_dir, "w");
    testrun(NULL != f);
    fclose(f);
    testrun(!path_is_project_top_dir(tmpdir));
    unlink(src_dir);

    /* Both include/ and src/ directories present */
    testrun(0 == mkdir(src_dir, 0755));
    testrun(0 == mkdir(deep_dir, 0755));
    testrun(path_is_project_top_dir(tmpdir));

    /* ov_source_file_search_project_path */
    testrun(NULL == ov_source_file_search_project_path(NULL));
    testrun(NULL == ov_source_file_search_project_path(
                        "/tmp/nonexistent_ov_source_file_dir_99999"));
    testrun(NULL == ov_source_file_search_project_path("/"));

    char *expected_root = realpath(tmpdir, NULL);
    testrun(NULL != expected_root);

    /* Found directly at root and by walking up from src/sub */
    char *found_root = ov_source_file_search_project_path(tmpdir);
    testrun(NULL != found_root);
    testrun(0 == strcmp(expected_root, found_root));
    free(found_root);

    char *found_from_sub = ov_source_file_search_project_path(deep_dir);
    testrun(NULL != found_from_sub);
    testrun(0 == strcmp(expected_root, found_from_sub));
    free(found_from_sub);
    free(expected_root);

    /* ov_source_file_get_git_author */
    char author[128] = {0};
    testrun(!ov_source_file_get_git_author(NULL, sizeof(author)));
    testrun(!ov_source_file_get_git_author(author, 0));
    testrun(ov_source_file_get_git_author(author, sizeof(author)));
    testrun(strlen(author) > 0);

    rmdir(deep_dir);
    rmdir(src_dir);
    rmdir(inc_dir);
    rmdir(tmpdir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_source_file_create_source_files(void) {

    char dir_tmpl[] = "/tmp/ov_src_mod_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    char inc_dir[PATH_MAX] = {0};
    char src_dir[PATH_MAX] = {0};
    char sub_dir[PATH_MAX] = {0};
    snprintf(inc_dir, sizeof(inc_dir), "%s/include", tmpdir);
    snprintf(src_dir, sizeof(src_dir), "%s/src", tmpdir);
    snprintf(sub_dir, sizeof(sub_dir), "%s/src/nested", tmpdir);

    /* Validation failures */
    testrun(!ov_source_file_create_source_files(NULL));

    ov_source_file_config bad_name = {
        .project = {.name = "../bad", .path = tmpdir},
        .copyright = {.author = "Tester",
                      .owner = "Spacecomms GmbH",
                      .copyright = ov_copyright_apache_version_2()},
    };
    testrun(!ov_source_file_create_source_files(&bad_name));

    /* Directory without include/ and src/ fails project-root discovery */
    ov_source_file_config cfg = {
        .project = {.name = "ov_unit_mod", .path = tmpdir},
        .copyright = {.author = "Tester",
                      .owner = "Spacecomms GmbH",
                      .note = "Module note",
                      .copyright = ov_copyright_apache_version_2()},
    };
    testrun(!ov_source_file_create_source_files(&cfg));

    /* Create project structure and invoke from nested subdirectory */
    testrun(0 == mkdir(inc_dir, 0755));
    testrun(0 == mkdir(src_dir, 0755));
    testrun(0 == mkdir(sub_dir, 0755));

    cfg.project.path = sub_dir;
    testrun(ov_source_file_create_source_files(&cfg));
    /* Caller's path pointer must be restored */
    testrun(cfg.project.path == sub_dir);

    char p_h[PATH_MAX] = {0};
    char p_c[PATH_MAX] = {0};
    char p_t[PATH_MAX] = {0};
    char p_m[PATH_MAX] = {0};
    snprintf(p_h, sizeof(p_h), "%s/include/ov_unit_mod.h", tmpdir);
    snprintf(p_c, sizeof(p_c), "%s/src/ov_unit_mod.c", tmpdir);
    snprintf(p_t, sizeof(p_t), "%s/src/ov_unit_mod_test.c", tmpdir);
    snprintf(p_m, sizeof(p_m), "%s/makefile", tmpdir);

    testrun(file_exists_nonempty(p_h));
    testrun(file_exists_nonempty(p_c));
    testrun(file_exists_nonempty(p_t));
    /* Module mode does NOT create makefile */
    testrun(0 != access(p_m, F_OK));

    /* Verify generated file contents */
    char *hdr = read_entire_file(p_h);
    testrun(NULL != hdr);
    testrun(NULL != strstr(hdr, "#ifndef ov_unit_mod_h"));
    testrun(NULL != strstr(hdr, "#define ov_unit_mod_h"));
    testrun(NULL != strstr(hdr, "Spacecomms GmbH"));
    testrun(NULL != strstr(hdr, "Tester"));
    free(hdr);

    char *src = read_entire_file(p_c);
    testrun(NULL != src);
    testrun(NULL != strstr(src, "#include \"../include/ov_unit_mod.h\""));
    free(src);

    char *tst = read_entire_file(p_t);
    testrun(NULL != tst);
    testrun(NULL != strstr(tst, "#include \"ov_unit_mod.c\""));
    testrun(NULL != strstr(tst, "testrun_run(all_tests);"));
    free(tst);

    /* Calling again must refuse to overwrite existing module files */
    testrun(!ov_source_file_create_source_files(&cfg));

    /* Partial collision: if only src/other.c exists, header is NOT created */
    char p_other_h[PATH_MAX] = {0};
    char p_other_c[PATH_MAX] = {0};
    snprintf(p_other_h, sizeof(p_other_h), "%s/include/ov_other.h", tmpdir);
    snprintf(p_other_c, sizeof(p_other_c), "%s/src/ov_other.c", tmpdir);
    FILE *existing = fopen(p_other_c, "w");
    testrun(NULL != existing);
    fputs("// pre-existing\n", existing);
    fclose(existing);

    cfg.project.name = "ov_other";
    testrun(!ov_source_file_create_source_files(&cfg));
    testrun(0 != access(p_other_h, F_OK));

    unlink(p_other_c);
    unlink(p_h);
    unlink(p_c);
    unlink(p_t);
    rmdir(sub_dir);
    rmdir(src_dir);
    rmdir(inc_dir);
    rmdir(tmpdir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_comment_breaking_texts_refused(void) {

    /* author, owner and note were written into C comments as they are: a
     * "*\/" in one of them ended the comment, the rest of the text was
     * code, the file did not compile. */

    char dir_tmpl[] = "/tmp/ov_src_cmt_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    char inc_dir[PATH_MAX] = {0};
    char src_dir[PATH_MAX] = {0};
    snprintf(inc_dir, sizeof(inc_dir), "%s/include", tmpdir);
    snprintf(src_dir, sizeof(src_dir), "%s/src", tmpdir);
    testrun(0 == mkdir(inc_dir, 0755));
    testrun(0 == mkdir(src_dir, 0755));

    char p_h[PATH_MAX] = {0};
    char p_c[PATH_MAX] = {0};
    char p_t[PATH_MAX] = {0};
    snprintf(p_h, sizeof(p_h), "%s/include/ov_cmt.h", tmpdir);
    snprintf(p_c, sizeof(p_c), "%s/src/ov_cmt.c", tmpdir);
    snprintf(p_t, sizeof(p_t), "%s/src/ov_cmt_test.c", tmpdir);

    static const char *const bad[] = {"a */ int x;", "*/", "a /* b", "x*/"};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        for (size_t field = 0; field < 4; field++) {

            ov_source_file_config cfg = {
                .project = {.name = "ov_cmt", .path = tmpdir},
                .copyright = {.author = "Tester",
                              .owner = "Owner",
                              .note = "Note",
                              .copyright = ov_copyright_apache_version_2()},
            };

            if (0 == field)
                cfg.copyright.author = bad[i];
            if (1 == field)
                cfg.copyright.owner = bad[i];
            if (2 == field)
                cfg.copyright.note = bad[i];
            if (3 == field)
                cfg.project.url = bad[i];

            testrun(!ov_source_file_create_source_files(&cfg));
            testrun(0 != access(p_h, F_OK));
            testrun(0 != access(p_c, F_OK));
            testrun(0 != access(p_t, F_OK));
        }
    }

    testrun(is_one_comment("/* a */"));
    testrun(is_one_comment("/***\n a\n*/\n"));
    testrun(!is_one_comment(NULL));
    testrun(!is_one_comment(""));
    testrun(!is_one_comment("/*"));
    testrun(!is_one_comment("/*/"));
    testrun(!is_one_comment("a /* b */"));
    testrun(!is_one_comment("/* a */ b */"));
    testrun(!is_one_comment("/* a */ x"));
    testrun(!is_one_comment("/* a /* b */"));

    // a "*" or a "/" alone is fine
    ov_source_file_config cfg = {
        .project = {.name = "ov_cmt", .path = tmpdir},
        .copyright = {.author = "A * B / C",
                      .owner = "Owner/*nothing",
                      .copyright = ov_copyright_apache_version_2()},
    };
    testrun(!ov_source_file_create_source_files(&cfg));
    cfg.copyright.owner = "O * / *";
    testrun(ov_source_file_create_source_files(&cfg));
    testrun(file_exists_nonempty(p_h));

    unlink(p_h);
    unlink(p_c);
    unlink(p_t);
    rmdir(src_dir);
    rmdir(inc_dir);
    rmdir(tmpdir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_source_file_create_project_validation(void) {

    char dir_tmpl[] = "/tmp/ov_source_file_test_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    /* NULL config */
    testrun(!ov_source_file_create_project(NULL));

    /* Missing generate_header_string function pointer must fail safely */
    ov_source_file_config missing_cb = {
        .project = {.name = "ov_demo_nullcb", .path = tmpdir, .create = true},
        .copyright = {.author = "Tester", .owner = "DLR"},
    };
    testrun(!ov_source_file_create_project(&missing_cb));
    remove_project_tree(tmpdir, "ov_demo_nullcb");

    /* Invalid / path-traversal names must be rejected */
    const char *bad_names[] = {NULL, "", "../escape", "a/b", "1invalid",
                               "bad-name"};
    for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); i++) {
        ov_source_file_config bad = {
            .project = {.name = bad_names[i], .path = tmpdir, .create = true},
            .copyright = {.author = "Tester",
                          .owner = "DLR",
                          .copyright = ov_copyright_apache_version_2()},
        };
        testrun(!ov_source_file_create_project(&bad));
    }

    rmdir(tmpdir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_source_file_create_project_gpl_and_apache(void) {

    char dir_tmpl[] = "/tmp/ov_source_file_proj_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    /* 1. Apache 2.0 project generation + collision detection */
    ov_source_file_config apache_cfg = {
        .project = {.name = "ov_demo_apache",
                    .path = tmpdir,
                    .url = "https://openvocs.org",
                    .create = true},
        .copyright = {.author = "Tester",
                      .owner = "DLR",
                      .note = "Test note",
                      .copyright = ov_copyright_apache_version_2()},
    };

    testrun(ov_source_file_create_project(&apache_cfg));
    testrun(apache_cfg.project.path == tmpdir);

    char p[PATH_MAX] = {0};
    snprintf(p, sizeof(p), "%s/ov_demo_apache/include/ov_demo_apache.h",
             tmpdir);
    testrun(file_exists_nonempty(p));
    snprintf(p, sizeof(p), "%s/ov_demo_apache/src/ov_demo_apache.c", tmpdir);
    testrun(file_exists_nonempty(p));
    snprintf(p, sizeof(p), "%s/ov_demo_apache/src/ov_demo_apache_test.c",
             tmpdir);
    testrun(file_exists_nonempty(p));
    snprintf(p, sizeof(p), "%s/ov_demo_apache/makefile", tmpdir);
    testrun(file_exists_nonempty(p));
    char *mk = read_entire_file(p);
    testrun(NULL != mk);
    testrun(NULL != strstr(mk, "# -*- Makefile -*-"));
    testrun(NULL != strstr(mk, "makefile_targets.mk"));
    free(mk);
    snprintf(p, sizeof(p), "%s/ov_demo_apache/copyright/copyright", tmpdir);
    testrun(file_exists_nonempty(p));
    snprintf(p, sizeof(p), "%s/ov_demo_apache/copyright/license.txt", tmpdir);
    testrun(file_exists_nonempty(p));

    /* Second creation on existing files must refuse to overwrite */
    testrun(!ov_source_file_create_project(&apache_cfg));

    remove_project_tree(tmpdir, "ov_demo_apache");

    /* 2. GPLv3 project generation (regression for gpl_parameter pointer bug) */
    ov_copyright_gpl_v3_parameter gpl_param = {.type = GENERAL,
                                               .program_name = "ov_demo_gpl"};
    ov_source_file_config gpl_cfg = {
        .project = {.name = "ov_demo_gpl",
                    .path = tmpdir,
                    .url = "https://openvocs.org",
                    .create = true},
        .copyright = {.author = "Tester",
                      .owner = "DLR",
                      .note = "Test note",
                      .copyright = ov_copyright_gpl_version_3(),
                      .gpl_parameter = &gpl_param},
    };

    testrun(ov_source_file_create_project(&gpl_cfg));
    snprintf(p, sizeof(p), "%s/ov_demo_gpl/copyright/license.txt", tmpdir);
    testrun(file_exists_nonempty(p));

    remove_project_tree(tmpdir, "ov_demo_gpl");

    /* 3. MIT project (no full-text licence callback -> no license.txt) */
    ov_source_file_config mit_cfg = {
        .project = {.name = "ov_demo_mit", .path = tmpdir, .create = true},
        .copyright = {.author = "Tester",
                      .owner = "Spacecomms GmbH",
                      .copyright = ov_copyright_mit()},
    };
    testrun(ov_source_file_create_project(&mit_cfg));
    snprintf(p, sizeof(p), "%s/ov_demo_mit/copyright/copyright", tmpdir);
    testrun(file_exists_nonempty(p));
    snprintf(p, sizeof(p), "%s/ov_demo_mit/copyright/license.txt", tmpdir);
    testrun(0 != access(p, F_OK));

    remove_project_tree(tmpdir, "ov_demo_mit");
    rmdir(tmpdir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_source_file_read_user_input(void) {

    ov_source_file_config cfg = {0};

    /* Invalid / missing arguments */
    char *only_prog[] = {"app"};
    testrun(!ov_source_file_read_user_input(1, only_prog, &cfg, "app"));
    testrun(!ov_source_file_read_user_input(2, NULL, &cfg, "app"));
    char *simple[] = {"app", "ov_mod"};
    testrun(!ov_source_file_read_user_input(2, simple, NULL, "app"));

    /* Positional name, default module mode, default Apache license, NULL app */
    testrun(ov_source_file_read_user_input(2, simple, &cfg, NULL));
    testrun(0 == strcmp("ov_mod", cfg.project.name));
    testrun(!cfg.project.create);
    testrun(NULL != cfg.copyright.copyright.generate_header_string);
    testrun(NULL != cfg.copyright.copyright.generate_full_text_licence);
    testrun(NULL == cfg.copyright.gpl_parameter);

    /* Short flags: project + all metadata + BSD3 */
    char *short_args[] = {"app",  "-p",      "-b",       "-n",      "ov_short",
                          "-o",   "OwnerX",  "-u",       "AuthorX", "-x",
                          "NoteX", "-w",     "https://x", "-d",     "/tmp"};
    testrun(ov_source_file_read_user_input(
        (int)(sizeof(short_args) / sizeof(short_args[0])), short_args, &cfg,
        "ov_tool"));
    testrun(cfg.project.create);
    testrun(0 == strcmp("ov_short", cfg.project.name));
    testrun(0 == strcmp("OwnerX", cfg.copyright.owner));
    testrun(0 == strcmp("AuthorX", cfg.copyright.author));
    testrun(0 == strcmp("NoteX", cfg.copyright.note));
    testrun(0 == strcmp("https://x", cfg.project.url));
    testrun(0 == strcmp("/tmp", cfg.project.path));
    testrun(NULL == cfg.copyright.copyright.generate_full_text_licence);

    /* Repeated call must NOT inherit flag_project from previous call */
    char *mod_mit[] = {"app", "-m", "ov_mit_mod"};
    testrun(ov_source_file_read_user_input(3, mod_mit, &cfg, "ov_tool"));
    testrun(!cfg.project.create);
    testrun(0 == strcmp("ov_mit_mod", cfg.project.name));

    /* Reserved copyright short flag */
    char *res_args[] = {"app", "-r", "ov_res_mod"};
    testrun(ov_source_file_read_user_input(3, res_args, &cfg, "ov_tool"));
    testrun(!cfg.project.create);
    testrun(0 == strcmp("ov_res_mod", cfg.project.name));
    testrun(NULL == cfg.copyright.copyright.generate_full_text_licence);

    /* Explicit Apache short flag */
    char *ap_args[] = {"app", "-a", "ov_ap_mod"};
    testrun(ov_source_file_read_user_input(3, ap_args, &cfg, "ov_tool"));
    testrun(NULL != cfg.copyright.copyright.generate_full_text_licence);

    /* GPL flag allocates gpl_parameter */
    char *gpl_args[] = {"app", "-g", "-p", "ov_gpl_proj"};
    testrun(ov_source_file_read_user_input(4, gpl_args, &cfg, "ov_tool"));
    testrun(cfg.project.create);
    testrun(NULL != cfg.copyright.gpl_parameter);
    testrun(GENERAL == cfg.copyright.gpl_parameter->type);
    testrun(0 == strcmp("ov_gpl_proj", cfg.copyright.gpl_parameter->program_name));
    free(cfg.copyright.gpl_parameter);
    cfg.copyright.gpl_parameter = NULL;

    /* Long options: --project, --module, --apache, --owner, --author, --note,
     * --webpage, --name, --dir */
    char *long_args[] = {"app",
                         "--project",
                         "--module",
                         "--apache",
                         "--name=ov_long",
                         "--owner=LongOwner",
                         "--author=LongAuthor",
                         "--note=LongNote",
                         "--webpage=https://long",
                         "--dir=/var/tmp"};
    testrun(ov_source_file_read_user_input(
        (int)(sizeof(long_args) / sizeof(long_args[0])), long_args, &cfg,
        "ov_tool"));
    testrun(!cfg.project.create);
    testrun(0 == strcmp("ov_long", cfg.project.name));
    testrun(0 == strcmp("LongOwner", cfg.copyright.owner));
    testrun(0 == strcmp("LongAuthor", cfg.copyright.author));
    testrun(0 == strcmp("LongNote", cfg.copyright.note));
    testrun(0 == strcmp("https://long", cfg.project.url));
    testrun(0 == strcmp("/var/tmp", cfg.project.path));

    /* Owner, author and note of the call before are not the ones of a call
     * without them (they pointed to the argv of that call, too) */
    testrun(ov_source_file_read_user_input(2, simple, &cfg, "ov_tool"));
    testrun(0 == strcmp("ov_mod", cfg.project.name));
    testrun(NULL == cfg.copyright.owner);
    testrun(NULL == cfg.copyright.author);
    testrun(NULL == cfg.copyright.note);
    testrun(NULL == cfg.project.url);
    testrun(NULL == cfg.project.path);

    /* Multiple copyright flags -> error and cleared config */
    char *multi_lic[] = {"app", "-g", "-m", "ov_bad"};
    testrun(!ov_source_file_read_user_input(4, multi_lic, &cfg, "ov_tool"));
    testrun(NULL == cfg.project.name);

    /* No name given -> error */
    char *no_name[] = {"app", "-p", "-a"};
    testrun(!ov_source_file_read_user_input(3, no_name, &cfg, "ov_tool"));
    testrun(NULL == cfg.project.name);

    /* -h, -v, and unknown option -> return false */
    char *help_args[] = {"app", "-h"};
    testrun(!ov_source_file_read_user_input(2, help_args, &cfg, "ov_tool"));

    char *ver_args[] = {"app", "-v"};
    testrun(!ov_source_file_read_user_input(2, ver_args, &cfg, "ov_tool"));

    char *unk_args[] = {"app", "-Z"};
    testrun(!ov_source_file_read_user_input(2, unk_args, &cfg, "ov_tool"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_source_file_config_dump(void) {

    ov_source_file_config cfg = {
        .project = {.name = "ov_dump",
                    .path = "/tmp/p",
                    .url = "https://openvocs.org",
                    .create = true},
        .copyright = {.author = "Alice",
                      .owner = "Spacecomms GmbH",
                      .note = "Dump note"},
    };

    FILE *f = tmpfile();
    testrun(NULL != f);

    testrun(!ov_source_file_config_dump(NULL, &cfg));
    testrun(!ov_source_file_config_dump(f, NULL));
    testrun(ov_source_file_config_dump(f, &cfg));

    rewind(f);
    char out[512] = {0};
    size_t n = fread(out, 1, sizeof(out) - 1, f);
    fclose(f);

    testrun(n > 0);
    testrun(NULL != strstr(out, "name:ov_dump"));
    testrun(NULL != strstr(out, "path:/tmp/p"));
    testrun(NULL != strstr(out, "url:https://openvocs.org"));
    testrun(NULL != strstr(out, "create:1"));
    testrun(NULL != strstr(out, "author:Alice"));
    testrun(NULL != strstr(out, "owner:Spacecomms GmbH"));
    testrun(NULL != strstr(out, "note:Dump note"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

/* Copyright generators which fail on demand */

static bool g_fail_header = false;
static bool g_fail_plain_header = false;
static size_t g_header_length = 0;
static size_t g_header_calls = 0;

static char *test_header_string(const char *prefix, const char *intro,
                                const char *year, const char *owner,
                                const char *end_note, const char *suffix,
                                uint16_t line_indent, bool indent_using_spaces,
                                void *custom_data) {

    (void)intro;
    (void)year;
    (void)owner;
    (void)end_note;
    (void)suffix;
    (void)line_indent;
    (void)indent_using_spaces;
    (void)custom_data;

    g_header_calls++;

    if (g_fail_header)
        return NULL;

    /* The makefile asks for a header without prefix */
    if (g_fail_plain_header && !prefix)
        return NULL;

    if (0 == g_header_length)
        return strdup("/* test header */\n");

    char *header = calloc(g_header_length + 1, 1);
    if (header)
        memset(header, 'h', g_header_length);

    return header;
}

/*----------------------------------------------------------------------------*/

static char *test_no_licence(void *custom_data) {

    (void)custom_data;
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool path_exists(const char *base, const char *rest) {

    char p[PATH_MAX] = {0};
    snprintf(p, sizeof(p), "%s/%s", base, rest);
    return 0 == access(p, F_OK);
}

/*----------------------------------------------------------------------------*/

static int test_create_file_failures(void) {

    char dir_tmpl[] = "/tmp/ov_src_files_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    char p[PATH_MAX] = {0};

    /* Written as given, extension appended, directory created */
    testrun(create_file("one", ".txt", "content 1\n", tmpdir, "sub", NULL));
    snprintf(p, sizeof(p), "%s/sub/one.txt", tmpdir);
    char *content = read_entire_file(p);
    testrun(NULL != content);
    testrun(0 == strcmp("content 1\n", content));
    free(content);

    /* An existing file is never overwritten */
    testrun(!create_file("one", ".txt", "content 2\n", tmpdir, "sub", NULL));
    content = read_entire_file(p);
    testrun(NULL != content);
    testrun(0 == strcmp("content 1\n", content));
    free(content);

    /* Without relative path and extension */
    testrun(create_file("two", NULL, "2", tmpdir, NULL, NULL));
    snprintf(p, sizeof(p), "%s/two", tmpdir);
    testrun(file_exists_nonempty(p));

    /* Paths which do not fit */
    char too_long[PATH_MAX + 10] = {0};
    memset(too_long, 'l', PATH_MAX + 5);

    testrun(!create_file("x", ".c", "x", tmpdir, too_long, NULL));
    testrun(!create_file("x", ".c", "x", too_long, NULL, NULL));

    /* The directory fits, with the file name it does not */
    too_long[PATH_MAX - strlen(tmpdir) - 6] = 0;
    testrun(!create_file(too_long, ".c", "x", tmpdir, "sub", NULL));
    too_long[PATH_MAX - strlen(tmpdir) - 2] = 0;
    testrun(!create_file(too_long, NULL, "x", tmpdir, NULL, NULL));

    /* A file where a directory is required */
    testrun(!create_file("x", ".c", "x", p, NULL, NULL));
    testrun(!create_file("x", ".c", "x", tmpdir, "two", NULL));
    testrun(!create_path("", NULL));

    /* A directory which cannot be written to */
    char locked[PATH_MAX] = {0};
    snprintf(locked, sizeof(locked), "%s/locked", tmpdir);
    testrun(0 == mkdir(locked, 0500));

    if (0 != geteuid()) {

        char below[PATH_MAX] = {0};
        snprintf(below, sizeof(below), "%s/new/deeper", locked);
        testrun(!create_path(below, NULL));
        testrun(!path_exists(locked, "new"));
        testrun(!create_file("x", ".c", "x", locked, NULL, NULL));
        testrun(!path_exists(locked, "x.c"));
    }

    testrun(0 == chmod(locked, 0700));
    testrun(0 == rmdir(locked));

    /* targets_are_free */
    testrun(targets_are_free(tmpdir, "mod", false, NULL));
    testrun(targets_are_free(tmpdir, "mod", true, NULL));

    memset(too_long, 'l', PATH_MAX + 5);
    testrun(!targets_are_free(too_long, "mod", false, NULL));
    testrun(!targets_are_free(tmpdir, too_long, true, NULL));

    testrun(create_file("mod", "_test.c", "x", tmpdir, "src", NULL));
    testrun(!targets_are_free(tmpdir, "mod", false, NULL));
    testrun(!targets_are_free(tmpdir, "mod", true, NULL));
    testrun(targets_are_free(tmpdir, "other", false, NULL));

    snprintf(p, sizeof(p), "%s/src/mod_test.c", tmpdir);
    testrun(0 == unlink(p));

    /* Only a project has makefile and copyright */
    testrun(create_file("makefile", NULL, "x", tmpdir, NULL, NULL));
    testrun(targets_are_free(tmpdir, "mod", false, NULL));
    testrun(!targets_are_free(tmpdir, "mod", true, NULL));
    snprintf(p, sizeof(p), "%s/makefile", tmpdir);
    testrun(0 == unlink(p));

    testrun(create_file("license.txt", NULL, "x", tmpdir, "copyright", NULL));
    testrun(targets_are_free(tmpdir, "mod", false, NULL));
    testrun(!targets_are_free(tmpdir, "mod", true, NULL));
    snprintf(p, sizeof(p), "%s/copyright/license.txt", tmpdir);
    testrun(0 == unlink(p));

    /* Content which does not fit the buffers of the generators: nothing
     * is written */
    ov_source_file_config cfg = {
        .project = {.name = "big", .path = tmpdir},
        .copyright = {.author = "Tester", .owner = "Owner"},
    };

    char *huge = calloc(12000, 1);
    testrun(NULL != huge);
    memset(huge, 'c', 11999);

    testrun(!create_c_header_file(tmpdir, &cfg, huge, "2026-12-11", NULL));
    testrun(!create_c_source_file(tmpdir, &cfg, huge, "2026-12-11", NULL));
    testrun(!create_c_test_file(tmpdir, &cfg, huge, "2026-12-11", NULL));
    testrun(!create_makefile(tmpdir, &cfg, huge, NULL));
    testrun(!path_exists(tmpdir, "include/big.h"));
    testrun(!path_exists(tmpdir, "src/big.c"));
    testrun(!path_exists(tmpdir, "src/big_test.c"));
    testrun(!path_exists(tmpdir, "makefile"));

    free(huge);

    /* What fits is written - once */
    testrun(create_c_header_file(tmpdir, &cfg, "/* hdr */\n", "2026-12-11",
                                 NULL));
    testrun(path_exists(tmpdir, "include/big.h"));
    testrun(!create_c_header_file(tmpdir, &cfg, "/* hdr */\n", "2026-12-11",
                                  NULL));

    snprintf(p, sizeof(p), "%s/include/big.h", tmpdir);
    content = read_entire_file(p);
    testrun(NULL != content);
    testrun(0 == strncmp("/* hdr */\n", content, 10));
    testrun(NULL != strstr(content, "@file           big.h"));
    testrun(NULL != strstr(content, "@author         Tester"));
    testrun(NULL != strstr(content, "@date           2026-12-11"));
    free(content);

    testrun(create_makefile(tmpdir, &cfg, "line 1\n\nline 2", NULL));
    snprintf(p, sizeof(p), "%s/makefile", tmpdir);
    content = read_entire_file(p);
    testrun(NULL != content);
    testrun(0 == strncmp("# -*- Makefile -*-\n", content, 19));
    testrun(NULL != strstr(content, "\n#       line 1\n#\n#       line 2\n"));
    free(content);
    testrun(!create_makefile(tmpdir, &cfg, "line 1\n\nline 2", NULL));

    /* Cleanup */
    unlink(p);
    snprintf(p, sizeof(p), "%s/include/big.h", tmpdir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/sub/one.txt", tmpdir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/two", tmpdir);
    unlink(p);

    char const *dirs[] = {"include", "src", "sub", "copyright"};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", tmpdir, dirs[i]);
        rmdir(p);
    }

    testrun(0 == rmdir(tmpdir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_create_module_files_failures(void) {

    char dir_tmpl[] = "/tmp/ov_src_modfail_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    char p[PATH_MAX] = {0};

    g_fail_header = false;
    g_fail_plain_header = false;
    g_header_length = 0;
    g_header_calls = 0;

    ov_source_file_config cfg = {
        .project = {.name = "ov_fail", .path = tmpdir, .create = true},
        .copyright = {.author = "Tester",
                      .owner = "Owner",
                      .copyright.generate_header_string = test_header_string,
                      .copyright.generate_full_text_licence = test_no_licence},
    };

    testrun(!create_module_files(NULL, true));
    testrun(0 == g_header_calls);

    /* No copyright header: Nothing is created within the project */
    g_fail_header = true;
    testrun(!ov_source_file_create_project(&cfg));
    testrun(1 == g_header_calls);
    testrun(tmpdir == cfg.project.path);
    // not even the directory of the project, which this call created
    testrun(!path_exists(tmpdir, "ov_fail"));
    g_fail_header = false;

    /* A header too large for the sources: nothing, the directories
     * created for them are removed again */
    g_header_length = 12000;
    testrun(!ov_source_file_create_project(&cfg));
    testrun(!path_exists(tmpdir, "ov_fail"));
    g_header_length = 0;

    /* No header for the makefile: the sources written before it are
     * removed again */
    g_fail_plain_header = true;
    testrun(!ov_source_file_create_project(&cfg));
    testrun(!path_exists(tmpdir, "ov_fail/include/ov_fail.h"));
    testrun(!path_exists(tmpdir, "ov_fail/src/ov_fail.c"));
    testrun(!path_exists(tmpdir, "ov_fail/src/ov_fail_test.c"));
    testrun(!path_exists(tmpdir, "ov_fail/makefile"));
    testrun(!path_exists(tmpdir, "ov_fail/copyright"));
    testrun(!path_exists(tmpdir, "ov_fail"));
    g_fail_plain_header = false;

    /* A source exists: nothing is written, and it is not removed */
    snprintf(p, sizeof(p), "%s/ov_fail", tmpdir);
    testrun(0 == mkdir(p, 0755));
    snprintf(p, sizeof(p), "%s/ov_fail/src", tmpdir);
    testrun(0 == mkdir(p, 0755));
    snprintf(p, sizeof(p), "%s/ov_fail/src/ov_fail.c", tmpdir);
    FILE *f = fopen(p, "w");
    testrun(NULL != f);
    fclose(f);

    testrun(!ov_source_file_create_project(&cfg));
    testrun(path_exists(tmpdir, "ov_fail/src/ov_fail.c"));
    testrun(!path_exists(tmpdir, "ov_fail/include/ov_fail.h"));
    testrun(!path_exists(tmpdir, "ov_fail/makefile"));
    remove_project_tree(tmpdir, "ov_fail");

    /* No licence text: nothing of the project is left */
    testrun(!ov_source_file_create_project(&cfg));
    testrun(!path_exists(tmpdir, "ov_fail/include/ov_fail.h"));
    testrun(!path_exists(tmpdir, "ov_fail/makefile"));
    testrun(!path_exists(tmpdir, "ov_fail/copyright/copyright"));
    testrun(!path_exists(tmpdir, "ov_fail/copyright/license.txt"));
    testrun(!path_exists(tmpdir, "ov_fail"));

    /* 'copyright' is a file: the makefile was the last one written. The
     * file is not ours and stays. */
    snprintf(p, sizeof(p), "%s/ov_fail", tmpdir);
    testrun(0 == mkdir(p, 0755));
    snprintf(p, sizeof(p), "%s/ov_fail/copyright", tmpdir);
    f = fopen(p, "w");
    testrun(NULL != f);
    fclose(f);

    testrun(!ov_source_file_create_project(&cfg));
    testrun(!path_exists(tmpdir, "ov_fail/makefile"));
    testrun(!path_exists(tmpdir, "ov_fail/src/ov_fail.c"));

    // the directories of the call are gone, the one which was there stays
    testrun(!path_exists(tmpdir, "ov_fail/src"));
    testrun(!path_exists(tmpdir, "ov_fail/include"));
    testrun(path_exists(tmpdir, "ov_fail"));
    testrun(0 == unlink(p));
    remove_project_tree(tmpdir, "ov_fail");

    /* Without licence generator: a project without license.txt */
    cfg.copyright.copyright.generate_full_text_licence = NULL;
    testrun(ov_source_file_create_project(&cfg));
    testrun(path_exists(tmpdir, "ov_fail/makefile"));
    testrun(path_exists(tmpdir, "ov_fail/copyright/copyright"));
    testrun(!path_exists(tmpdir, "ov_fail/copyright/license.txt"));
    testrun(tmpdir == cfg.project.path);
    remove_project_tree(tmpdir, "ov_fail");

    /* Project path which is missing, or below a file */
    cfg.project.path = NULL;
    testrun(!ov_source_file_create_project(&cfg));
    testrun(!ov_source_file_create_source_files(&cfg));
    testrun(NULL == cfg.project.path);

    snprintf(p, sizeof(p), "%s/blocker", tmpdir);
    f = fopen(p, "w");
    testrun(NULL != f);
    fclose(f);

    cfg.project.path = p;
    testrun(!ov_source_file_create_project(&cfg));
    testrun(!ov_source_file_create_source_files(&cfg));
    testrun(p == cfg.project.path);
    testrun(0 == unlink(p));

    /* 'include' is a file: no project top dir */
    char inc[PATH_MAX] = {0};
    char src[PATH_MAX] = {0};
    snprintf(inc, sizeof(inc), "%s/include", tmpdir);
    snprintf(src, sizeof(src), "%s/src", tmpdir);

    f = fopen(inc, "w");
    testrun(NULL != f);
    fclose(f);
    testrun(0 == mkdir(src, 0755));
    testrun(!path_is_project_top_dir(tmpdir));
    testrun(0 == unlink(inc));

    char too_long[PATH_MAX + 10] = {0};
    memset(too_long, 'l', PATH_MAX - 2);
    testrun(!path_is_project_top_dir(too_long));

    /* A module within a project: header failure leaves nothing */
    testrun(0 == mkdir(inc, 0755));
    testrun(path_is_project_top_dir(tmpdir));

    cfg.project.path = tmpdir;
    g_fail_header = true;
    testrun(!ov_source_file_create_source_files(&cfg));
    testrun(!path_exists(tmpdir, "include/ov_fail.h"));
    testrun(tmpdir == cfg.project.path);
    g_fail_header = false;

    /* A module has neither makefile nor copyright */
    g_header_calls = 0;
    testrun(ov_source_file_create_source_files(&cfg));
    testrun(1 == g_header_calls);
    testrun(path_exists(tmpdir, "include/ov_fail.h"));
    testrun(path_exists(tmpdir, "src/ov_fail.c"));
    testrun(path_exists(tmpdir, "src/ov_fail_test.c"));
    testrun(!path_exists(tmpdir, "makefile"));
    testrun(!path_exists(tmpdir, "copyright"));
    testrun(tmpdir == cfg.project.path);

    snprintf(p, sizeof(p), "%s/include/ov_fail.h", tmpdir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/src/ov_fail.c", tmpdir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/src/ov_fail_test.c", tmpdir);
    unlink(p);
    rmdir(inc);
    rmdir(src);
    testrun(0 == rmdir(tmpdir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_git_author_from_environment(void) {

    char author[128] = {0};

    /* The fallback tag does not fit */
    char const *old_path = getenv("PATH");
    char *saved_path = old_path ? strdup(old_path) : NULL;

    /* No git to be found at all: the default tag is used */
    testrun(0 == setenv("PATH", "/nonexistent_ov_source_file_test", 1));

    memset(author, 'x', sizeof(author) - 1);
    testrun(ov_source_file_get_git_author(author, sizeof(author)));
    testrun(0 == strcmp(OV_SOURCE_FILE_TAG_AUTHOR, author));

    /* ... if it fits */
    testrun(ov_source_file_get_git_author(author,
                                          sizeof(OV_SOURCE_FILE_TAG_AUTHOR)));
    testrun(0 == strcmp(OV_SOURCE_FILE_TAG_AUTHOR, author));
    testrun(!ov_source_file_get_git_author(
        author, sizeof(OV_SOURCE_FILE_TAG_AUTHOR) - 1));
    testrun(!ov_source_file_get_git_author(author, 1));

    if (saved_path) {
        testrun(0 == setenv("PATH", saved_path, 1));
        free(saved_path);
    } else {
        unsetenv("PATH");
    }

    if (0 != system("git --version > /dev/null 2>&1")) {
        return testrun_log_success();
    }

    /* The name git is configured with - from the environment here */
    testrun(0 == setenv("GIT_CONFIG_COUNT", "1", 1));
    testrun(0 == setenv("GIT_CONFIG_KEY_0", "user.name", 1));
    testrun(0 == setenv("GIT_CONFIG_VALUE_0", "Test Author", 1));

    bool ok = ov_source_file_get_git_author(author, sizeof(author));
    bool named = (0 == strcmp("Test Author", author));

    /* Cut to the buffer */
    char small[5] = {0};
    bool ok_small = ov_source_file_get_git_author(small, sizeof(small));
    bool named_small = (0 == strcmp("Test", small));

    unsetenv("GIT_CONFIG_COUNT");
    unsetenv("GIT_CONFIG_KEY_0");
    unsetenv("GIT_CONFIG_VALUE_0");

    testrun(ok);
    testrun(named);
    testrun(ok_small);
    testrun(named_small);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_config_dump_and_clear(void) {

    /* Whatever is not set is printed as such */
    ov_source_file_config cfg = {0};

    FILE *f = tmpfile();
    testrun(NULL != f);
    testrun(ov_source_file_config_dump(f, &cfg));

    rewind(f);
    char out[512] = {0};
    testrun(0 < fread(out, 1, sizeof(out) - 1, f));
    fclose(f);

    testrun(0 == strcmp("\nCONFIG\n\nProject\n   name:(null)\n   path:(null)\n"
                        "    url:(null)\n create:0\n\nCopyright\n"
                        "   author:(null)\n    owner:(null)\n"
                        "     note:(null)\n\n",
                        out));

    /* A stream which cannot be written to */
    f = fopen("/dev/null", "r");
    testrun(NULL != f);
    testrun(!ov_source_file_config_dump(f, &cfg));
    fclose(f);

    /* Clearing frees the GPL parameter and resets all */
    ov_source_file_config_clear(NULL);

    cfg.project.name = "name";
    cfg.project.create = true;
    cfg.copyright.owner = "owner";
    cfg.copyright.copyright = ov_copyright_apache_version_2();
    cfg.copyright.gpl_parameter = calloc(1, sizeof(*cfg.copyright.gpl_parameter));
    testrun(NULL != cfg.copyright.gpl_parameter);

    ov_source_file_config_clear(&cfg);

    ov_source_file_config empty = {0};
    testrun(NULL == cfg.project.name);
    testrun(!cfg.project.create);
    testrun(NULL == cfg.copyright.owner);
    testrun(NULL == cfg.copyright.gpl_parameter);
    testrun(NULL == cfg.copyright.copyright.generate_header_string);
    testrun(empty.copyright.copyright.generate_full_text_licence ==
            cfg.copyright.copyright.generate_full_text_licence);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *test_licence_text(void *custom_data) {

    (void)custom_data;
    return strdup("test licence\n");
}

/*----------------------------------------------------------------------------*/

static int test_create_path_and_file_edge_cases(void) {

    char dir_tmpl[] = "/tmp/ov_src_edge_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    char p[PATH_MAX] = {0};
    char target[PATH_MAX] = {0};
    struct stat st = {0};

    /* A path which ends with a slash: all of its directories are created */
    snprintf(p, sizeof(p), "%s/a/b/", tmpdir);
    testrun(create_path(p, NULL));
    testrun(0 == stat(p, &st));
    testrun(S_ISDIR(st.st_mode));

    // ... and found the next time
    testrun(create_path(p, NULL));

    /* A link to nowhere within the path: neither a directory nor to be
     * created as one, and nothing is created where it points to */
    snprintf(target, sizeof(target), "%s/nowhere", tmpdir);
    snprintf(p, sizeof(p), "%s/dangling", tmpdir);
    testrun(0 == symlink(target, p));

    testrun(!create_path(p, NULL));
    snprintf(p, sizeof(p), "%s/dangling/below", tmpdir);
    testrun(!create_path(p, NULL));
    testrun(!create_file("x", ".c", "x", tmpdir, "dangling", NULL));
    testrun(!path_exists(tmpdir, "nowhere"));

    /* A link to nowhere in place of the file: looks free, but is neither
     * followed nor replaced */
    snprintf(p, sizeof(p), "%s/a/link.c", tmpdir);
    testrun(0 == symlink(target, p));
    testrun(!path_exists(tmpdir, "a/link.c"));
    testrun(!create_file("link", ".c", "data", tmpdir, "a", NULL));
    testrun(!path_exists(tmpdir, "nowhere"));
    testrun(0 == lstat(p, &st));
    testrun(S_ISLNK(st.st_mode));
    testrun(0 == unlink(p));

    /* The content cannot be written (no file is allowed to grow): the
     * empty file is not left behind */
    struct rlimit fsize = {0};
    testrun(0 == getrlimit(RLIMIT_FSIZE, &fsize));
    const rlim_t fsize_soft = fsize.rlim_cur;

    struct sigaction ignore = {0};
    struct sigaction old_action = {0};
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    testrun(0 == sigaction(SIGXFSZ, &ignore, &old_action));

    fflush(stdout);
    fflush(stderr);

    fsize.rlim_cur = 0;
    bool limited = (0 == setrlimit(RLIMIT_FSIZE, &fsize));
    bool created = create_file("full", ".txt", "content\n", tmpdir, "a", NULL);
    fsize.rlim_cur = fsize_soft;
    testrun(0 == setrlimit(RLIMIT_FSIZE, &fsize));
    testrun(0 == sigaction(SIGXFSZ, &old_action, NULL));
    clearerr(stdout);
    clearerr(stderr);

    if (limited) {
        testrun(!created);
        testrun(!path_exists(tmpdir, "a/full.txt"));
    }

    // with the limit gone it is written
    if (limited) {
        testrun(create_file("full", ".txt", "content\n", tmpdir, "a", NULL));
    }

    snprintf(p, sizeof(p), "%s/a/full.txt", tmpdir);
    char *content = read_entire_file(p);
    testrun(NULL != content);
    testrun(0 == strcmp("content\n", content));
    free(content);
    testrun(0 == unlink(p));

    /* Without author: the sources are written with an empty author */
    ov_source_file_config cfg = {
        .project = {.name = "anon", .path = tmpdir},
        .copyright = {.owner = "Owner"},
    };

    testrun(create_c_header_file(tmpdir, &cfg, "/* hdr */\n", "2026-12-11",
                                 NULL));
    testrun(create_c_source_file(tmpdir, &cfg, "/* hdr */\n", "2026-12-11",
                                 NULL));
    testrun(create_c_test_file(tmpdir, &cfg, "/* hdr */\n", "2026-12-11",
                               NULL));

    char const *files[] = {"include/anon.h", "src/anon.c", "src/anon_test.c"};

    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {

        snprintf(p, sizeof(p), "%s/%s", tmpdir, files[i]);
        content = read_entire_file(p);
        testrun(NULL != content);
        testrun(0 == strncmp("/* hdr */\n", content, 10));
        testrun(NULL != strstr(content, "@author         \n"));
        testrun(NULL != strstr(content, "@date           2026-12-11\n"));
        testrun(NULL == strstr(content, "@see"));
        free(content);
    }

    /* The webpage of the project, if there is one, is in the header */
    cfg.project.name = "page";
    cfg.project.url = "https://openvocs.org";
    testrun(create_c_header_file(tmpdir, &cfg, "/* hdr */\n", "2026-12-11",
                                 NULL));
    snprintf(p, sizeof(p), "%s/include/page.h", tmpdir);
    content = read_entire_file(p);
    testrun(NULL != content);
    testrun(NULL != strstr(content, "@see            https://openvocs.org\n"));
    free(content);
    testrun(0 == unlink(p));
    cfg.project.name = "anon";
    cfg.project.url = NULL;

    snprintf(p, sizeof(p), "%s/src/anon.c", tmpdir);
    content = read_entire_file(p);
    testrun(NULL != content);
    testrun(NULL != strstr(content, "#include \"../include/anon.h\"\n"));
    free(content);

    snprintf(p, sizeof(p), "%s/src/anon_test.c", tmpdir);
    content = read_entire_file(p);
    testrun(NULL != content);
    testrun(NULL != strstr(content, "#include \"anon.c\"\n"));
    testrun(NULL != strstr(content, "testrun_run(all_tests);\n"));
    free(content);

    /* Each of them is written once only, and kept as it is */
    testrun(!create_c_source_file(tmpdir, &cfg, "/* new */\n", "2027-01-01",
                                  NULL));
    testrun(!create_c_test_file(tmpdir, &cfg, "/* new */\n", "2027-01-01",
                                NULL));

    content = read_entire_file(p);
    testrun(NULL != content);
    testrun(0 == strncmp("/* hdr */\n", content, 10));
    free(content);

    /* Cleanup */
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", tmpdir, files[i]);
        testrun(0 == unlink(p));
    }

    char const *dirs[] = {"include", "src", "a/b", "a"};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", tmpdir, dirs[i]);
        testrun(0 == rmdir(p));
    }

    snprintf(p, sizeof(p), "%s/dangling", tmpdir);
    testrun(0 == unlink(p));
    testrun(0 == rmdir(tmpdir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_create_module_files_partial(void) {

    char dir_tmpl[] = "/tmp/ov_src_partial_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    char p[PATH_MAX] = {0};
    char target[PATH_MAX] = {0};
    snprintf(target, sizeof(target), "%s/nowhere", tmpdir);

    g_fail_header = false;
    g_fail_plain_header = false;
    g_header_calls = 0;

    ov_source_file_config cfg = {
        .project = {.name = "ov_part", .path = tmpdir},
        .copyright = {.author = "Tester",
                      .owner = "Owner",
                      .copyright.generate_header_string = test_header_string,
                      .copyright.generate_full_text_licence =
                          test_licence_text},
    };

    char const *files[] = {"include/ov_part.h", "src/ov_part.c",
                           "src/ov_part_test.c", "makefile",
                           "copyright/copyright", "copyright/license.txt"};

    /* A header which fits header and source, but not the (longer) test:
     * the module stops there. What was written is removed again, header
     * and source of a module which was not generated were left. */
    g_header_length = 4000;
    testrun(!create_module_files(&cfg, false));
    testrun(1 == g_header_calls);
    testrun(!path_exists(tmpdir, "include/ov_part.h"));
    testrun(!path_exists(tmpdir, "src/ov_part.c"));
    testrun(!path_exists(tmpdir, "src/ov_part_test.c"));
    g_header_length = 0;

    /* The copyright of a project cannot be written (a link to nowhere is in
     * its place): nothing of the project is left. The link is not ours, it
     * stays. */
    snprintf(p, sizeof(p), "%s/copyright", tmpdir);
    testrun(0 == mkdir(p, 0755));
    snprintf(p, sizeof(p), "%s/copyright/copyright", tmpdir);
    testrun(0 == symlink(target, p));

    testrun(!create_module_files(&cfg, true));
    testrun(!path_exists(tmpdir, "include/ov_part.h"));
    testrun(!path_exists(tmpdir, "src/ov_part.c"));
    testrun(!path_exists(tmpdir, "src/ov_part_test.c"));
    testrun(!path_exists(tmpdir, "makefile"));
    testrun(!path_exists(tmpdir, "copyright/license.txt"));
    testrun(!path_exists(tmpdir, "nowhere"));

    struct stat st = {0};
    testrun(0 == lstat(p, &st));
    testrun(S_ISLNK(st.st_mode));
    testrun(0 == unlink(p));

    /* The same for the licence: the copyright written before it is removed
     * as well */
    snprintf(p, sizeof(p), "%s/copyright/license.txt", tmpdir);
    testrun(0 == symlink(target, p));

    testrun(!create_module_files(&cfg, true));

    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        testrun(!path_exists(tmpdir, files[i]));
    }

    testrun(!path_exists(tmpdir, "nowhere"));
    testrun(0 == lstat(p, &st));
    testrun(S_ISLNK(st.st_mode));
    testrun(0 == unlink(p));

    /* Nothing in the way: all of the project, the licence as generated */
    testrun(create_module_files(&cfg, true));

    snprintf(p, sizeof(p), "%s/include/ov_part.h", tmpdir);
    char *content = read_entire_file(p);
    testrun(NULL != content);
    testrun(NULL != strstr(content, "#ifndef ov_part_h\n"));
    free(content);

    snprintf(p, sizeof(p), "%s/copyright/copyright", tmpdir);
    content = read_entire_file(p);
    testrun(NULL != content);
    testrun(0 == strcmp("/* test header */\n", content));
    free(content);

    snprintf(p, sizeof(p), "%s/copyright/license.txt", tmpdir);
    content = read_entire_file(p);
    testrun(NULL != content);
    testrun(0 == strcmp("test licence\n", content));
    free(content);

    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", tmpdir, files[i]);
        testrun(0 == unlink(p));
    }

    char const *dirs[] = {"include", "src", "copyright"};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", tmpdir, dirs[i]);
        testrun(0 == rmdir(p));
    }

    testrun(0 == rmdir(tmpdir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Generators which do what another process may do while a module is
 * written: create a file of the module. */

static char g_foreign_file[PATH_MAX] = {0};
static bool g_foreign_fails = false;

static bool write_foreign_file(void) {

    FILE *f = fopen(g_foreign_file, "w");
    if (!f)
        return false;

    fputs("foreign\n", f);
    return 0 == fclose(f);
}

static char *test_licence_with_foreign_file(void *custom_data) {

    (void)custom_data;

    if (!write_foreign_file() || g_foreign_fails)
        return NULL;

    return strdup("test licence\n");
}

static char *test_header_with_foreign_file(
    const char *prefix, const char *intro, const char *year, const char *owner,
    const char *end_note, const char *suffix, uint16_t line_indent,
    bool indent_using_spaces, void *custom_data) {

    (void)intro;
    (void)year;
    (void)owner;
    (void)end_note;
    (void)suffix;
    (void)line_indent;
    (void)indent_using_spaces;
    (void)custom_data;

    // the header of the makefile, asked for once the sources are written
    if (!prefix && !write_foreign_file())
        return NULL;

    return strdup("/* test header */\n");
}

/*----------------------------------------------------------------------------*/

static bool file_is_foreign(const char *path) {

    char *content = read_entire_file(path);
    bool foreign = content && (0 == strcmp("foreign\n", content));
    free(content);
    return foreign;
}

/*----------------------------------------------------------------------------*/

static int test_create_module_files_rollback(void) {

    /* What a failed call removes again is what it created. It was what
     * was absent when the call checked: a file somebody else created
     * since was removed, and the directories of the call were left. */

    char dir_tmpl[] = "/tmp/ov_src_rollback_XXXXXX";
    char *tmpdir = mkdtemp(dir_tmpl);
    testrun(NULL != tmpdir);

    char p[PATH_MAX] = {0};

    ov_source_file_config cfg = {
        .project = {.name = "ov_roll", .path = tmpdir, .create = true},
        .copyright = {.author = "Tester",
                      .owner = "Owner",
                      .copyright.generate_header_string = test_header_string,
                      .copyright.generate_full_text_licence =
                          test_licence_with_foreign_file},
    };

    g_fail_header = false;
    g_fail_plain_header = false;
    g_header_length = 0;

    char const *ours[] = {"ov_roll/include/ov_roll.h", "ov_roll/src/ov_roll.c",
                          "ov_roll/src/ov_roll_test.c", "ov_roll/makefile",
                          "ov_roll/copyright/copyright", "ov_roll/include",
                          "ov_roll/src"};

    /* (1) The licence appears while its text is generated, which fails,
     *     (2) or which works: the file cannot be created then. */
    for (size_t round = 0; round < 2; round++) {

        g_foreign_fails = (0 == round);
        snprintf(g_foreign_file, sizeof(g_foreign_file),
                 "%s/ov_roll/copyright/license.txt", tmpdir);

        testrun(!ov_source_file_create_project(&cfg));

        // not ours: it stays as it is, with the directories it is in
        testrun(file_is_foreign(g_foreign_file));

        for (size_t i = 0; i < sizeof(ours) / sizeof(ours[0]); i++)
            testrun(!path_exists(tmpdir, ours[i]));

        testrun(0 == unlink(g_foreign_file));
        snprintf(p, sizeof(p), "%s/ov_roll/copyright", tmpdir);
        testrun(0 == rmdir(p));
        snprintf(p, sizeof(p), "%s/ov_roll", tmpdir);
        testrun(0 == rmdir(p));
    }

    g_foreign_fails = false;

    // (3) the makefile appears once the sources are written
    cfg.copyright.copyright.generate_header_string =
        test_header_with_foreign_file;
    cfg.copyright.copyright.generate_full_text_licence = test_licence_text;
    snprintf(g_foreign_file, sizeof(g_foreign_file), "%s/ov_roll/makefile",
             tmpdir);

    testrun(!ov_source_file_create_project(&cfg));
    testrun(file_is_foreign(g_foreign_file));

    for (size_t i = 0; i < sizeof(ours) / sizeof(ours[0]); i++) {

        if (0 != strcmp(ours[i], "ov_roll/makefile"))
            testrun(!path_exists(tmpdir, ours[i]));
    }

    testrun(!path_exists(tmpdir, "ov_roll/copyright"));
    testrun(0 == unlink(g_foreign_file));
    snprintf(p, sizeof(p), "%s/ov_roll", tmpdir);
    testrun(0 == rmdir(p));

    /* (4) All directories of a project path are removed again, the ones
     *     which were there stay */
    char deep[PATH_MAX] = {0};
    snprintf(deep, sizeof(deep), "%s/there/x/y", tmpdir);
    snprintf(p, sizeof(p), "%s/there", tmpdir);
    testrun(0 == mkdir(p, 0755));

    cfg.project.path = deep;
    cfg.copyright.copyright.generate_header_string = test_header_string;
    g_fail_plain_header = true;
    testrun(!ov_source_file_create_project(&cfg));
    g_fail_plain_header = false;
    testrun(deep == cfg.project.path);
    testrun(path_exists(tmpdir, "there"));
    testrun(!path_exists(tmpdir, "there/x"));

    // and all of them are kept by a call which works
    testrun(ov_source_file_create_project(&cfg));
    testrun(path_exists(tmpdir, "there/x/y/ov_roll/copyright/license.txt"));
    testrun(path_exists(tmpdir, "there/x/y/ov_roll/src/ov_roll.c"));
    remove_project_tree(deep, "ov_roll");
    snprintf(p, sizeof(p), "%s/there/x/y", tmpdir);
    testrun(0 == rmdir(p));
    snprintf(p, sizeof(p), "%s/there/x", tmpdir);
    testrun(0 == rmdir(p));

    /* (5) The directories which are noted: limit - 1, limit, limit + 1 */
    const size_t counts[] = {CREATED_DIRS_MAX - 1, CREATED_DIRS_MAX,
                             CREATED_DIRS_MAX + 1};

    struct created_dirs *dirs = calloc(1, sizeof(struct created_dirs));
    testrun(NULL != dirs);

    for (size_t c = 0; c < sizeof(counts) / sizeof(counts[0]); c++) {

        int used = snprintf(deep, sizeof(deep), "%s/there", tmpdir);

        for (size_t i = 0; i < counts[c]; i++) {
            testrun(used + 3 < (int)sizeof(deep));
            used += snprintf(deep + used, sizeof(deep) - (size_t)used, "/d");
        }

        dirs->count = 0;
        testrun(create_path(deep, dirs));

        const bool all = (counts[c] <= CREATED_DIRS_MAX);
        testrun(dirs->count == (all ? counts[c] : CREATED_DIRS_MAX));

        // not noted while nobody asks for it
        testrun(create_path(deep, NULL));
        testrun(dirs->count == (all ? counts[c] : CREATED_DIRS_MAX));

        remove_created_dirs(dirs);
        testrun(0 == dirs->count);
        testrun(path_exists(tmpdir, "there"));

        /* One more than fits: the deepest one is not noted, so none of
         * them is empty, and all of them stay */
        testrun(all == !path_exists(tmpdir, "there/d"));

        while (!all && (strlen(deep) > strlen(tmpdir) + strlen("/there"))) {
            testrun(0 == rmdir(deep));
            *strrchr(deep, '/') = 0;
        }
    }

    // nothing noted, nothing removed
    remove_created_dirs(dirs);
    remove_created_dirs(NULL);
    note_created_dir(NULL, NULL);
    note_created_dir(NULL, "/tmp");
    note_created_dir(dirs, NULL);
    testrun(0 == dirs->count);
    free(dirs);

    snprintf(p, sizeof(p), "%s/there", tmpdir);
    testrun(0 == rmdir(p));
    testrun(0 == rmdir(tmpdir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_git_author_without_files(void) {

    /* No file can be opened, so git cannot be asked: the default tag */
    char author[128] = {0};
    memset(author, 'x', sizeof(author) - 1);

    struct rlimit files = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &files));
    const rlim_t soft = files.rlim_cur;

    fflush(stdout);
    fflush(stderr);

    files.rlim_cur = 0;
    testrun(0 == setrlimit(RLIMIT_NOFILE, &files));

    bool ok = ov_source_file_get_git_author(author, sizeof(author));
    bool fits_not = ov_source_file_get_git_author(author, 3);

    files.rlim_cur = soft;
    testrun(0 == setrlimit(RLIMIT_NOFILE, &files));

    testrun(ok);
    testrun(!fits_not);

    // (the second call left what fits of the tag)
    testrun(0 == strncmp(OV_SOURCE_FILE_TAG_AUTHOR, author, 2));
    testrun(0 == author[2]);

    testrun(ov_source_file_get_git_author(author, sizeof(author)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_copyright_headers_and_licenses);
    testrun_test(test_ov_source_file_insert_at_each_line);
    testrun_test(check_comment_breaking_texts_refused);
    testrun_test(test_internal_helpers);
    testrun_test(test_path_search_and_git_author);
    testrun_test(test_ov_source_file_create_source_files);
    testrun_test(test_ov_source_file_create_project_validation);
    testrun_test(test_ov_source_file_create_project_gpl_and_apache);
    testrun_test(test_ov_source_file_read_user_input);
    testrun_test(test_ov_source_file_config_dump);
    testrun_test(test_create_file_failures);
    testrun_test(test_create_module_files_failures);
    testrun_test(test_git_author_from_environment);
    testrun_test(test_config_dump_and_clear);
    testrun_test(test_create_path_and_file_edge_cases);
    testrun_test(test_create_module_files_partial);
    testrun_test(test_create_module_files_rollback);
    testrun_test(test_git_author_without_files);

    return testrun_counter;
}

testrun_run(all_tests);
