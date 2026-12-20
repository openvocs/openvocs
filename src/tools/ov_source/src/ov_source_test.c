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
        @file           ov_source_test.c
        @author         Markus Töpfer

        @date           2026-12-09

        @brief          Tests of ov_source and ov_source_file: generated
                        modules and projects, refused names, existing files,
                        and a generated project built with the real makefiles.

        ------------------------------------------------------------------------
*/

#define main ov_source_main
#include "ov_source.c"
#undef main

#include <ov_test/testrun.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

static bool make_temp_dir(char *dir, size_t size) {

    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0])
        tmp = "/tmp";

    int n = snprintf(dir, size, "%s/ov_source_test_XXXXXX", tmp);
    if (n < 0 || (size_t)n >= size)
        return false;

    return NULL != mkdtemp(dir);
}

/*----------------------------------------------------------------------------*/

static void remove_dir(const char *dir) {

    char cmd[PATH_MAX + 16];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    if (0 != system(cmd))
        fprintf(stderr, "could not remove %s\n", dir);
}

/*----------------------------------------------------------------------------*/

static bool exists(const char *dir, const char *file) {

    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", dir, file);
    return 0 == access(path, F_OK);
}

/*----------------------------------------------------------------------------*/

static char *read_file(const char *dir, const char *file) {

    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", dir, file);

    FILE *f = fopen(path, "r");
    if (!f)
        return NULL;

    static char content[20000];
    size_t n = fread(content, 1, sizeof(content) - 1, f);
    content[n] = 0;
    fclose(f);
    return content;
}

/*----------------------------------------------------------------------------*/

static ov_source_file_config module_config(const char *path, const char *name,
                                           ov_copyright copyright) {

    ov_source_file_config config = {0};
    config.project.name = name;
    config.project.path = path;
    config.project.url = "https://openvocs.org";
    config.copyright.author = "tester";
    config.copyright.owner = "Spacecomms GmbH";
    config.copyright.note = "This file is part of the openvocs project.";
    config.copyright.copyright = copyright;
    return config;
}

/*----------------------------------------------------------------------------*/

static int test_module_files(void) {

    char dir[PATH_MAX];
    testrun(make_temp_dir(dir, sizeof(dir)));

    char sub[PATH_MAX];
    snprintf(sub, sizeof(sub), "%s/include", dir);
    testrun(0 == mkdir(sub, 0700));
    snprintf(sub, sizeof(sub), "%s/src", dir);
    testrun(0 == mkdir(sub, 0700));

    /* found from a sub directory of the project */
    ov_source_file_config config =
        module_config(sub, "ov_gen", ov_copyright_apache_version_2());
    testrun(ov_source_file_create_source_files(&config));
    testrun(config.project.path == sub);

    testrun(exists(dir, "include/ov_gen.h"));
    testrun(exists(dir, "src/ov_gen.c"));
    testrun(exists(dir, "src/ov_gen_test.c"));

    testrun(strstr(read_file(dir, "include/ov_gen.h"), "#ifndef ov_gen_h"));
    testrun(strstr(read_file(dir, "src/ov_gen.c"),
                   "#include \"../include/ov_gen.h\""));

    /* prototypes: the generated test builds with -Wstrict-prototypes */
    char *test = read_file(dir, "src/ov_gen_test.c");
    testrun(strstr(test, "int test_case(void) {"));
    testrun(strstr(test, "int all_tests(void) {"));
    testrun(!strstr(test, "test_case()"));
    testrun(!strstr(test, "all_tests()"));

    /* a second run refuses to overwrite */
    testrun(!ov_source_file_create_source_files(&config));

    remove_dir(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_invalid_names(void) {

    char dir[PATH_MAX];
    testrun(make_temp_dir(dir, sizeof(dir)));

    char lib[PATH_MAX];
    snprintf(lib, sizeof(lib), "%s/lib", dir);
    testrun(0 == mkdir(lib, 0700));

    const char *names[] = {"a b",        "../escaped", "x/y", "9lives",
                           "ov-dash",    "",           "a.b", "name;rm",
                           "ov_ok\nbad", NULL};

    for (size_t i = 0; names[i]; i++) {

        ov_source_file_config config =
            module_config(lib, names[i], ov_copyright_apache_version_2());
        testrun(!ov_source_file_create_project(&config));
        testrun(!ov_source_file_create_source_files(&config));
    }

    ov_source_file_config config =
        module_config(lib, NULL, ov_copyright_apache_version_2());
    testrun(!ov_source_file_create_project(&config));

    /* nothing was written, not even outside of lib */
    testrun(!exists(dir, "escaped.h"));
    testrun(!exists(dir, "escaped"));
    char cmd[PATH_MAX + 64];
    snprintf(cmd, sizeof(cmd), "test -z \"$(ls -A '%s')\"", lib);
    testrun(0 == system(cmd));

    remove_dir(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_existing_file_writes_nothing(void) {

    char dir[PATH_MAX];
    testrun(make_temp_dir(dir, sizeof(dir)));

    char sub[PATH_MAX];
    snprintf(sub, sizeof(sub), "%s/include", dir);
    testrun(0 == mkdir(sub, 0700));
    snprintf(sub, sizeof(sub), "%s/src", dir);
    testrun(0 == mkdir(sub, 0700));

    /* only the source exists: the header must not be written either */
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/src/ov_old.c", dir);
    FILE *f = fopen(path, "w");
    testrun(f);
    fputs("keep\n", f);
    fclose(f);

    ov_source_file_config config =
        module_config(dir, "ov_old", ov_copyright_apache_version_2());
    testrun(!ov_source_file_create_source_files(&config));

    testrun(!exists(dir, "include/ov_old.h"));
    testrun(!exists(dir, "src/ov_old_test.c"));
    testrun(0 == strcmp("keep\n", read_file(dir, "src/ov_old.c")));

    /* the same for a project with an existing makefile */
    char lib[PATH_MAX];
    snprintf(lib, sizeof(lib), "%s/lib", dir);
    snprintf(path, sizeof(path), "%s/lib/ov_proj", dir);
    testrun(0 == mkdir(lib, 0700));
    testrun(0 == mkdir(path, 0700));
    snprintf(path, sizeof(path), "%s/lib/ov_proj/makefile", dir);
    f = fopen(path, "w");
    testrun(f);
    fclose(f);

    config = module_config(lib, "ov_proj", ov_copyright_apache_version_2());
    testrun(!ov_source_file_create_project(&config));
    testrun(!exists(lib, "ov_proj/include/ov_proj.h"));
    testrun(!exists(lib, "ov_proj/src/ov_proj.c"));

    remove_dir(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_project_license(void) {

    char dir[PATH_MAX];
    testrun(make_temp_dir(dir, sizeof(dir)));

    struct {
        const char *name;
        ov_copyright copyright;
        const char *expect;
        const char *not;
    } cases[] = {
        {"ov_apache", ov_copyright_apache_version_2(), "Apache License",
         "All rights reserved"},
        {"ov_reserved", ov_copyright_reserved(), "All rights reserved",
         "Apache"},
        {"ov_mit", ov_copyright_mit(), "MIT", "Apache"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        ov_source_file_config config =
            module_config(dir, cases[i].name, cases[i].copyright);
        testrun(ov_source_file_create_project(&config));

        char file[PATH_MAX];
        snprintf(file, sizeof(file), "%s/makefile", cases[i].name);
        char *makefile = read_file(dir, file);
        testrun(makefile);

        /* the license of the sources, not a fixed one */
        testrun(strstr(makefile, cases[i].expect));
        testrun(!strstr(makefile, cases[i].not));
        testrun(strstr(makefile, "Spacecomms GmbH"));
        testrun(!strstr(makefile, "German Aerospace Center"));

        /* the current makefile layout of a library */
        testrun(strstr(makefile, "include "
                                 "$(OPENVOCS_ROOT)/makefiles/makefile_const.mk"));
        testrun(strstr(makefile,
                       "include $(OPENVOCS_ROOT)/makefiles/makefile_targets.mk"));
        testrun(strstr(makefile, "-l ov_base$(OV_EDITION)"));
        testrun(!strstr(makefile, "OV_EXECUTABLE"));

        /* every line before the first rule is a comment or empty */
        char *line = makefile;
        while (line && 0 != strncmp(line, "L_TEST_SOURCES", 14)) {
            testrun('#' == line[0] || '\n' == line[0]);
            line = strchr(line, '\n');
            if (line)
                line++;
        }
        testrun(line);

        snprintf(file, sizeof(file), "%s/copyright/copyright", cases[i].name);
        testrun(exists(dir, file));

        /* the full text only for licenses which have one */
        snprintf(file, sizeof(file), "%s/copyright/license.txt",
                 cases[i].name);
        testrun(exists(dir, file) ==
                (NULL != cases[i].copyright.generate_full_text_licence));
    }

    remove_dir(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_read_user_input(void) {

    ov_source_file_config config = {0};

    char *project[] = {"ov_source", "-p", "-r", "ov_first", NULL};
    testrun(ov_source_file_read_user_input(4, project, &config, "ov_source"));
    testrun(config.project.create);
    testrun(0 == strcmp("ov_first", config.project.name));

    /* a second call does not inherit -p and -r of the first */
    char *module[] = {"ov_source", "ov_second", NULL};
    config = (ov_source_file_config){0};
    testrun(ov_source_file_read_user_input(2, module, &config, "ov_source"));
    testrun(!config.project.create);
    testrun(0 == strcmp("ov_second", config.project.name));
    testrun(config.copyright.copyright.generate_header_string ==
            ov_copyright_apache_version_2().generate_header_string);

    /* -v is the version, not an unknown option */
    char *version[] = {"ov_source", "-v", NULL};
    testrun(!ov_source_file_read_user_input(2, version, &config, "ov_source"));
    testrun(help_or_version_requested(2, version));

    char *unknown[] = {"ov_source", "-q", NULL};
    testrun(!ov_source_file_read_user_input(2, unknown, &config, "ov_source"));
    testrun(!help_or_version_requested(2, unknown));

    char *two_licenses[] = {"ov_source", "-r", "-m", "ov_x", NULL};
    testrun(
        !ov_source_file_read_user_input(4, two_licenses, &config, "ov_source"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_generated_project_builds(void) {

    /* A generated project is built with the real makefiles and its generated
     * test is run. The build goes to a temporary build directory, which
     * links to the libraries and headers built already. */

    const char *root = getenv("OPENVOCS_ROOT");
    char base_lib[PATH_MAX];
    snprintf(base_lib, sizeof(base_lib), "%s/build/include/ov_base",
             root ? root : "");

    if (!root || 0 != access(base_lib, F_OK) ||
        0 != system("command -v make > /dev/null 2>&1")) {
        fprintf(stderr, "OPENVOCS_ROOT build or make not available, "
                        "build of a generated project skipped\n");
        return testrun_log_success();
    }

    char dir[PATH_MAX];
    testrun(make_temp_dir(dir, sizeof(dir)));

    char lib[PATH_MAX];
    snprintf(lib, sizeof(lib), "%s/lib", dir);
    testrun(0 == mkdir(lib, 0700));

    ov_source_file_config config =
        module_config(lib, "ov_srcgen", ov_copyright_apache_version_2());
    testrun(ov_source_file_create_project(&config));

    char cmd[4 * PATH_MAX];
    snprintf(cmd, sizeof(cmd),
             "mkdir -p '%s/build/include' '%s/build/lib' && "
             "ln -s '%s'/build/include/* '%s/build/include/' && "
             "ln -s '%s'/build/lib/* '%s/build/lib/'",
             dir, dir, root, dir, root, dir);
    testrun(0 == system(cmd));

    /* Not part of the make running this test (jobserver, make level) */
    snprintf(cmd, sizeof(cmd),
             "cd '%s/ov_srcgen' && "
             "env -u MAKEFLAGS -u MFLAGS -u MAKELEVEL "
             "make OV_BUILDDIR='%s/build' test > '%s/build.log' 2>&1",
             lib, dir, dir);

    int built = system(cmd);
    if (0 != built) {
        snprintf(cmd, sizeof(cmd), "cat '%s/build.log' >&2", dir);
        if (0 != system(cmd))
            fprintf(stderr, "no build log\n");
    }
    testrun(0 == built);

    snprintf(cmd, sizeof(cmd),
             "cd '%s/ov_srcgen' && "
             "DYLD_LIBRARY_PATH='%s/build/lib' LD_LIBRARY_PATH='%s/build/lib' "
             "'%s/build/test/ov_srcgen/ov_srcgen_test.run' > '%s/test.log' "
             "2>&1 && grep -q 'ALL TESTS RUN SUCCESSFUL' '%s/test.log'",
             lib, dir, dir, dir, dir, dir);
    testrun(0 == system(cmd));

    remove_dir(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int all_tests(void) {

    testrun_init();

    testrun_test(test_module_files);
    testrun_test(test_invalid_names);
    testrun_test(test_existing_file_writes_nothing);
    testrun_test(test_project_license);
    testrun_test(test_read_user_input);
    testrun_test(test_generated_project_builds);

    return testrun_counter;
}

testrun_run(all_tests);
