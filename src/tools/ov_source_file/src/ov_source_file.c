/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_source_file.c
        @author         Markus Toepfer

        @date           2019-02-10

        ------------------------------------------------------------------------
*/

#include "../include/ov_source_file.h"
#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_time.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include <ctype.h>
#include <string.h>

#include <dirent.h>
#include <libgen.h>
#include <limits.h>
#include <unistd.h>

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <ov_arch/ov_getopt.h>
#include <signal.h>
#include <spawn.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

extern char **environ;

#define COPYRIGHT_PREFIX                                                       \
    "/***\n"                                                                   \
    "        "                                                                 \
    "--------------------------------------------------------------------"     \
    "----\n"                                                                   \
    "\n"

#define COPYRIGHT_SUFFIX                                                       \
    "\n"                                                                       \
    "        "                                                                 \
    "--------------------------------------------------------------------"     \
    "----\n"                                                                   \
    "*/"
#define DOCUMENTATION_PREFIX "/**\n"

#define DOCUMENTATION_SUFFIX                                                   \
    "\n"                                                                       \
    "        "                                                                 \
    "--------------------------------------------------------------------"     \
    "----\n"                                                                   \
    "*/"

/*----------------------------------------------------------------------------*/

/* snprintf result: written completely, not truncated */
static bool fits(size_t size, int written) {

    if (written >= 0 && (size_t)written < size)
        return true;

    fprintf(stderr, "ERROR a path, or the texts of a file (copyright, author, "
                    "note ...) are too long: %i of at most %zu bytes\n",
            written, size - 1);
    return false;
}

/*----------------------------------------------------------------------------*/

/* The name becomes the file names, the include guard and the test include:
 * it must be a C identifier (no path separators, no spaces) */
static bool name_is_valid(const char *name) {

    if (!name || !name[0] || strlen(name) > 200)
        return false;

    if (!isalpha((unsigned char)name[0]) && name[0] != '_')
        return false;

    for (const char *c = name; *c; c++) {
        if (!isalnum((unsigned char)*c) && *c != '_')
            return false;
    }
    return true;
}

/*----------------------------------------------------------------------------*/

static bool path_is_project_top_dir(char const *const path) {

    if (!path)
        goto error;

    char include[PATH_MAX] = {0};
    char source[PATH_MAX] = {0};

    ssize_t bytes = snprintf(include, PATH_MAX, "%s/%s", path,
                             OV_SOURCE_FILE_FOLDER_INCLUDE);

    if (bytes < 0 || (size_t)bytes >= PATH_MAX)
        goto error;

    bytes =
        snprintf(source, PATH_MAX, "%s/%s", path, OV_SOURCE_FILE_FOLDER_SOURCE);

    if (bytes < 0 || (size_t)bytes >= PATH_MAX)
        goto error;

    struct stat stat_include = {0};
    struct stat stat_source = {0};

    if (0 != stat(include, &stat_include))
        goto error;

    if (0 != stat(source, &stat_source))
        goto error;

    return (S_ISDIR(stat_include.st_mode) && S_ISDIR(stat_source.st_mode));
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static char *ov_source_file_search_project_path(const char *input) {

    if (!input)
        return NULL;

    char *current = realpath(input, NULL);
    if (!current)
        return NULL;

    char path[PATH_MAX];

    while (!path_is_project_top_dir(current)) {

        if (!fits(sizeof(path), snprintf(path, sizeof(path), "%s/..", current))) {
            free(current);
            return NULL;
        }

        char *parent = realpath(path, NULL);
        if (!parent || (0 == strcmp(current, parent))) {
            free(parent);
            free(current);
            return NULL;
        }

        free(current);
        current = parent;
    }

    return current;
}

/*----------------------------------------------------------------------------*/

char *ov_source_file_insert_at_each_line(const char *text, const char *intro,
                                         const char *outro) {

    if (!text)
        return NULL;

    char *result = NULL;
    char *ptr = NULL;
    char *nxt = NULL;
    char *cur = NULL;

    size_t len = 0;
    size_t tlen = 0;
    size_t ilen = 0;
    size_t olen = 0;
    size_t lines = 0;
    size_t size = 0;

    if (text)
        tlen = strlen(text);

    if (intro)
        ilen = strlen(intro);

    if (outro)
        olen = strlen(outro);

    /* A line ends with a newline or with the text: a text without
     * newline was refused, and the line behind the last newline was
     * copied without intro and outro. */

    cur = (char *)text;
    nxt = memchr(cur, '\n', tlen);
    while (nxt) {

        lines++;
        cur = nxt + 1;
        nxt = memchr(cur, '\n', tlen - ((size_t)(cur - text)));
    }

    // the line behind the last newline (lines < tlen: no overflow)
    if ((size_t)(cur - text) < tlen)
        lines++;

    if ((ilen > 0 && lines > SIZE_MAX / ilen) ||
        (olen > 0 && lines > SIZE_MAX / olen))
        goto error;

    size_t intro_total = lines * ilen;
    size_t outro_total = lines * olen;
    if (intro_total > SIZE_MAX - outro_total ||
        intro_total + outro_total > SIZE_MAX - tlen ||
        intro_total + outro_total + tlen >= SIZE_MAX)
        goto error;

    size = intro_total + outro_total + tlen + 1;
    result = calloc(size, sizeof(char));
    if (!result)
        goto error;

    ptr = result;
    cur = (char *)text;
    nxt = memchr(cur, '\n', tlen);

    while (nxt) {

        len = (size_t)(nxt - cur);

        if (len > 0) {

            if (intro && (ilen > 0)) {
                memcpy(ptr, intro, ilen);
                ptr += ilen;
            }

            memcpy(ptr, cur, len);
            ptr += len;

            if (outro && (olen > 0)) {
                memcpy(ptr, outro, olen);
                ptr += olen;
            }
        }

        *ptr++ = '\n';
        *ptr = '\0';

        cur = nxt + 1;
        nxt = memchr(cur, '\n', tlen - ((size_t)(cur - text)));
    }

    // the line after the last linebreak, if any
    len = tlen - ((size_t)(cur - text));
    if (len > 0) {

        if (intro && (ilen > 0)) {
            memcpy(ptr, intro, ilen);
            ptr += ilen;
        }

        memcpy(ptr, cur, len);
        ptr += len;

        if (outro && (olen > 0)) {
            memcpy(ptr, outro, olen);
            ptr += olen;
        }

        *ptr = '\0';
    }

    return result;

error:
    if (result)
        free(result);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool read_git_user_name(char *buffer, size_t size) {

    if (!buffer || size <= 1)
        return false;

    int pipefd[2] = {-1, -1};
    if (0 != pipe(pipefd))
        return false;

    if ((-1 == fcntl(pipefd[0], F_SETFD, FD_CLOEXEC)) ||
        (-1 == fcntl(pipefd[1], F_SETFD, FD_CLOEXEC))) {
        close(pipefd[0]);
        close(pipefd[1]);
        return false;
    }

    posix_spawn_file_actions_t actions;
    if (0 != posix_spawn_file_actions_init(&actions)) {
        close(pipefd[0]);
        close(pipefd[1]);
        return false;
    }

    bool actions_ok =
        (0 == posix_spawn_file_actions_adddup2(&actions, pipefd[1],
                                               STDOUT_FILENO)) &&
        (0 == posix_spawn_file_actions_addclose(&actions, pipefd[0])) &&
        (0 == posix_spawn_file_actions_addclose(&actions, pipefd[1])) &&
        (0 == posix_spawn_file_actions_addopen(&actions, STDIN_FILENO,
                                               "/dev/null", O_RDONLY, 0)) &&
        (0 == posix_spawn_file_actions_addopen(&actions, STDERR_FILENO,
                                               "/dev/null", O_WRONLY, 0));

    char arg0[] = "git";
    char arg1[] = "config";
    char arg2[] = "user.name";
    char *argv[] = {arg0, arg1, arg2, NULL};

    pid_t pid = -1;
    int rc = actions_ok
                 ? posix_spawnp(&pid, arg0, &actions, NULL, argv, environ)
                 : -1;
    posix_spawn_file_actions_destroy(&actions);

    close(pipefd[1]);
    pipefd[1] = -1;

    if (0 != rc) {
        close(pipefd[0]);
        return false;
    }

    size_t max_read = size - 1;
    size_t len = 0;
    bool closed_early = false;
    bool read_error = false;

    while (len < max_read) {
        ssize_t n = read(pipefd[0], buffer + len, max_read - len);
        if (n > 0) {
            char *nl = memchr(buffer + len, '\n', (size_t)n);
            char *nul = memchr(buffer + len, '\0', (size_t)n);
            if (nul && (!nl || nul < nl)) {
                len = (size_t)(nul - buffer);
                closed_early = true;
                break;
            }
            if (nl) {
                len = (size_t)(nl - buffer);
                closed_early = true;
                break;
            }
            len += (size_t)n;
            if (len == max_read) {
                closed_early = true;
                break;
            }
        } else if (0 == n) {
            break;
        } else if (EINTR != errno) {
            read_error = true;
            break;
        }
    }

    close(pipefd[0]);

    int status = 0;
    pid_t waited = -1;
    do {
        waited = waitpid(pid, &status, 0);
    } while ((-1 == waited) && (EINTR == errno));

    if (read_error || (waited != pid))
        return false;

    bool status_ok =
        (WIFEXITED(status) && (0 == WEXITSTATUS(status))) ||
        (closed_early && WIFSIGNALED(status) && (SIGPIPE == WTERMSIG(status)));

    if (!status_ok)
        return false;

    buffer[len] = '\0';
    while (len > 0 && (buffer[len - 1] == '\n' || buffer[len - 1] == '\r')) {
        buffer[--len] = '\0';
    }

    return len > 0;
}

/*----------------------------------------------------------------------------*/

bool ov_source_file_get_git_author(char *buffer, size_t size) {

    if (!buffer || size < 1)
        return false;

    bool set = false;

    if (read_git_user_name(buffer, size)) {
        fprintf(stdout, "... using git username %s as AUTHOR\n", buffer);
        set = true;
    }

    if (!set) {

        // FALLBACK default AUTHOR TAG
        int n = snprintf(buffer, size, "%s", OV_SOURCE_FILE_TAG_AUTHOR);
        if ((n < 0) || ((size_t)n >= size)) {
            goto error;
        }
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* The directories a call created, to remove them if it fails. As many as
 * a project needs (its path, include, src, copyright) and some more for a
 * path of several new directories: the ones which do not fit are not
 * noted, and stay. */
#define CREATED_DIRS_MAX 16

struct created_dirs {

    size_t count;
    char path[CREATED_DIRS_MAX][PATH_MAX];
};

/*----------------------------------------------------------------------------*/

/* Where create_path notes what it creates is a parameter of all the
 * functions which create something (NULL: nowhere). It was a variable of
 * the file, set and restored around the calls. */
static void note_created_dir(struct created_dirs *dirs, const char *path) {

    if (!dirs || !path || (dirs->count >= CREATED_DIRS_MAX))
        return;

    size_t length = strlen(path);
    if (length >= PATH_MAX)
        return;

    memcpy(dirs->path[dirs->count], path, length + 1);
    dirs->count++;
}

/*----------------------------------------------------------------------------*/

/* The deepest one first. rmdir removes an empty directory only: one in
 * which somebody else created something stays, with the ones above it. */
static void remove_created_dirs(struct created_dirs *dirs) {

    if (!dirs)
        return;

    if (dirs->count > CREATED_DIRS_MAX)
        dirs->count = CREATED_DIRS_MAX;

    for (size_t i = dirs->count; i > 0; i--)
        rmdir(dirs->path[i - 1]);

    dirs->count = 0;
}

/*----------------------------------------------------------------------------*/

static bool create_path(const char *path, struct created_dirs *dirs) {

    if (!path || (0 == path[0]))
        return false;

    size_t size = strlen(path);
    if (size >= PATH_MAX)
        return false;

    bool created = false;

    char *slash = NULL;
    char *pointer = NULL;
    char new_path[PATH_MAX] = {0};

    pointer = (char *)path;
    while (size > (size_t)(pointer - path)) {

        slash = memchr(pointer, '/', size - ((size_t)(pointer - path)));
        if (slash == path) {
            // creating absolute path
            pointer++;
            continue;
        }

        if (slash >= path + size)
            break;

        if (!slash) {

            if (0 > snprintf(new_path, size + 1, "%s", path))
                goto error;

        } else {

            if (0 > snprintf(new_path, (slash - path) + 1, "%s", path))
                goto error;
        }

        struct stat st = {0};
        if (0 == stat(new_path, &st)) {
            if (!S_ISDIR(st.st_mode)) {
                fprintf(stderr, "NO ACCESS TO PATH %s\n", new_path);
                goto error;
            }

        } else if (mkdir(new_path, S_IRUSR | S_IWUSR | S_IXUSR | S_IRGRP |
                                       S_IXGRP | S_IROTH | S_IXOTH) != 0) {

            if (EEXIST != errno || 0 != stat(new_path, &st) ||
                !S_ISDIR(st.st_mode)) {
                fprintf(stderr, "NO ACCESS TO PATH %s\n", new_path);
                goto error;
            }

        } else {
            created = true;
            note_created_dir(dirs, new_path);
        }

        if (slash) {
            pointer = slash + 1;
        } else {
            break;
        }
    }

    fprintf(stdout, "PATH OK %s (%s)\n", new_path,
            created ? "created" : "existing");
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool file_path(char *path, size_t size, const char *root_path,
                      const char *relative_path, const char *filename,
                      const char *ext) {

    if (!ext)
        ext = "";

    if (relative_path)
        return fits(size, snprintf(path, size, "%s/%s/%s%s", root_path,
                                   relative_path, filename, ext));

    return fits(size, snprintf(path, size, "%s/%s%s", root_path, filename, ext));
}

/*----------------------------------------------------------------------------*/

static bool create_file(const char *filename, const char *ext,
                        const char *content, const char *root_path,
                        const char *relative_path, struct created_dirs *dirs) {

    if (!filename || !content || !root_path)
        return false;

    char path[PATH_MAX] = {0};

    if (relative_path) {
        if (!fits(PATH_MAX, snprintf(path, PATH_MAX, "%s/%s", root_path,
                                     relative_path)))
            return false;
    } else {
        if (!fits(PATH_MAX, snprintf(path, PATH_MAX, "%s", root_path)))
            return false;
    }

    // ensure create path
    if (!create_path(path, dirs))
        return false;

    if (!file_path(path, PATH_MAX, root_path, relative_path, filename, ext))
        return false;

    /* "x": fails if the file exists, no window between check and create */
    FILE *file = fopen(path, "wx");
    if (!file) {
        char errbuf[128] = {0};
        fprintf(stderr, "Could not create file %s: %s\n", path,
                ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    bool written = (fputs(content, file) >= 0);

    if (0 != fclose(file))
        written = false;

    if (!written) {
        fprintf(stderr, "Could not write file %s\n", path);
        remove(path);
        return false;
    }

    fprintf(stdout, "Wrote file %s\n", path);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool create_c_header_file(const char *project_root_path,
                                 const ov_source_file_config *config,
                                 const char *copyright_header,
                                 const char *date,
                                 struct created_dirs *dirs) {

    if (!project_root_path || !config || !copyright_header || !date)
        return false;

    char content[5000];
    memset(content, 0, 5000);

    if (!fits(5000, snprintf(content, 5000,
                  "%s%s"
                  "        @file           %s.h\n"
                  "        @author         %s\n"
                  "        @date           %s\n"
                  "%s%s%s"
                  "\n"
                  "%s\n"
                  "#ifndef %s_h\n"
                  "#define %s_h\n"
                  "\n"
                  "\n"
                  "/*\n"
                  " *      "
                  "--------------------------------------------------------"
                  "----------------\n"
                  " *\n"
                  " *      GENERIC FUNCTIONS\n"
                  " *\n"
                  " *      "
                  "--------------------------------------------------------"
                  "----------------\n"
                  " */\n"
                  "\n"
                  "\n"
                  "#endif /* %s_h */\n",
                  copyright_header, DOCUMENTATION_PREFIX, config->project.name,
                  config->copyright.author ? config->copyright.author : "",
                  date, config->project.url ? "        @see            " : "",
                  config->project.url ? config->project.url : "",
                  config->project.url ? "\n" : "", DOCUMENTATION_SUFFIX,
                  config->project.name, config->project.name,
                  config->project.name)))
        goto error;

    if (!create_file(config->project.name, ".h", content, project_root_path,
                     OV_SOURCE_FILE_FOLDER_INCLUDE, dirs))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool create_c_source_file(const char *project_root_path,
                                 const ov_source_file_config *config,
                                 const char *copyright_header,
                                 const char *date,
                                 struct created_dirs *dirs) {

    if (!project_root_path || !config || !copyright_header || !date)
        return false;

    char content[5000];
    memset(content, 0, 5000);

    if (!fits(5000, snprintf(content, 5000,
                  "%s%s"
                  "        @file           %s.c\n"
                  "        @author         %s\n"
                  "        @date           %s\n"
                  "\n"
                  "%s\n"
                  "#include \"%s%s/%s.h\"\n",
                  copyright_header, DOCUMENTATION_PREFIX, config->project.name,
                  config->copyright.author ? config->copyright.author : "",
                  date, DOCUMENTATION_SUFFIX, "../",
                  OV_SOURCE_FILE_FOLDER_INCLUDE, config->project.name)))
        goto error;

    if (!create_file(config->project.name, ".c", content, project_root_path,
                     OV_SOURCE_FILE_FOLDER_SOURCE, dirs))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool create_c_test_file(const char *project_root_path,
                               const ov_source_file_config *config,
                               const char *copyright_header, const char *date,
                               struct created_dirs *dirs) {

    if (!project_root_path || !config || !copyright_header || !date)
        return false;

    char content[5000];
    memset(content, 0, 5000);

    if (!fits(5000, snprintf(content, 5000,
                  "%s%s"
                  "        @file           %s_test.c\n"
                  "        @author         %s\n"
                  "        @date           %s\n"
                  "\n"
                  "%s\n"
                  "#include <ov_test/testrun.h>\n"
                  "#include \"%s.c\"\n"
                  "\n"
                  "/*\n"
                  " *      "
                  "--------------------------------------------------------"
                  "----------------\n"
                  " *\n"
                  " *      TEST CASES                                      "
                  "                #CASES\n"
                  " *\n"
                  " *      "
                  "--------------------------------------------------------"
                  "----------------\n"
                  " */\n"
                  "\n"
                  "int test_case(void) {\n"
                  "        testrun(1 == 1);\n"
                  "\n"
                  "        return testrun_log_success();\n"
                  "}\n"
                  "\n"
                  "/*------------------------------------------------------"
                  "----------------------*/\n"
                  "\n"
                  "/*\n"
                  " *      "
                  "--------------------------------------------------------"
                  "----------------\n"
                  " *\n"
                  " *      TEST CLUSTER                                    "
                  "                #CLUSTER\n"
                  " *\n"
                  " *      "
                  "--------------------------------------------------------"
                  "----------------\n"
                  " */\n"
                  "\n"
                  "int all_tests(void) {\n"
                  "\n"
                  "        testrun_init();\n"
                  "        testrun_test(test_case);\n"
                  "\n"
                  "        return testrun_counter;\n"
                  "}\n"
                  "\n"
                  "/*\n"
                  " *      "
                  "--------------------------------------------------------"
                  "----------------\n"
                  " *\n"
                  " *      TEST EXECUTION                                  "
                  "                #EXEC\n"
                  " *\n"
                  " *      "
                  "--------------------------------------------------------"
                  "----------------\n"
                  " */\n"
                  "\n"
                  "testrun_run(all_tests);\n",
                  copyright_header, DOCUMENTATION_PREFIX, config->project.name,
                  config->copyright.author ? config->copyright.author : "",
                  date, DOCUMENTATION_SUFFIX,
                  config->project.name)))
        goto error;

    if (!create_file(config->project.name, "_test.c", content,
                     project_root_path, OV_SOURCE_FILE_FOLDER_SOURCE, dirs))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* The copyright header as makefile comment: each line behind "#" */
static char *makefile_comment(const char *text) {

    size_t lines = 1;
    for (const char *c = text; *c; c++) {
        if ('\n' == *c)
            lines++;
    }

    size_t text_len = strlen(text);
    if ((lines > (SIZE_MAX - 1) / 9) || (text_len > SIZE_MAX - 1 - lines * 9))
        return NULL;
    size_t size = text_len + lines * 9 + 1;
    char *out = calloc(size, 1);
    if (!out)
        return NULL;

    char *p = out;
    const char *line = text;
    while (*line) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len > 0) {
            memcpy(p, "#       ", 8);
            p += 8;
            memcpy(p, line, len);
            p += len;
        } else {
            *p++ = '#';
        }
        *p++ = '\n';
        if (!end)
            break;
        line = end + 1;
    }
    *p = 0;
    return out;
}

/*----------------------------------------------------------------------------*/

static bool create_makefile(const char *project_root_path,
                            const ov_source_file_config *config,
                            const char *copyright_text,
                            struct created_dirs *dirs) {

    if (!project_root_path || !config || !copyright_text)
        return false;

    bool ok = false;
    char *comment = makefile_comment(copyright_text);
    if (!comment)
        return false;

    /* The makefile of a library, as src/lib/ov_value/makefile */
    char content[10000] = {0};
    if (!fits(sizeof(content),
              snprintf(content, sizeof(content),
                       "# -*- Makefile -*-\n"
                       "#       "
                       "--------------------------------------------------"
                       "----------------------\n"
                       "#\n"
                       "%s"
                       "#\n"
                       "#       "
                       "--------------------------------------------------"
                       "----------------------\n"
                       "\n"
                       "L_TEST_SOURCES = $(wildcard **/**/*_test.c "
                       "**/*_test.c *_test.c)\n"
                       "L_TEST_IF_SRC  = $(wildcard **/**/*_test_interface.c "
                       "**/*_test_interface.c)\n"
                       "L_HEADERS      = $(wildcard include/*.h)\n"
                       "L_SOURCES_C    = $(wildcard **/**/*.c **/*.c *.c)\n"
                       "L_SOURCES      = $(filter-out $(L_TEST_SOURCES) "
                       "$(L_TEST_IF_SRC), $(L_SOURCES_C))\n"
                       "\n"
                       "include $(OPENVOCS_ROOT)/makefiles/makefile_const.mk\n"
                       "\n"
                       "OV_FLAGS       =\n"
                       "\n"
                       "OV_LIBS        = -L$(OV_LIBDIR)\n"
                       "OV_LIBS       += -l ov_base$(OV_EDITION)\n"
                       "OV_LIBS       += -l ov_arch$(OV_EDITION)\n"
                       "OV_LIBS       += -l ov_log$(OV_EDITION)\n"
                       "OV_LIBS       += -l m -pthread -ldl\n"
                       "OV_TEST_LIBS  += -l ov_test$(OV_EDITION)\n"
                       "\n"
                       "include $(OPENVOCS_ROOT)/makefiles/makefile_targets.mk\n",
                       comment)))
        goto done;

    ok = create_file("makefile", NULL, content, project_root_path, NULL, dirs);

done:
    free(comment);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool generate_project_root_path(ov_source_file_config *config,
                                       char *buffer, size_t size) {

    if (!config || !buffer)
        return false;

    if (!config->project.path || !config->project.name)
        return false;

    if (!fits(size, snprintf(buffer, size, "%s/%s", config->project.path,
                             config->project.name)))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

#define MODULE_TARGETS 6

// the order of the targets in targets_are_free
enum module_target {
    TARGET_HEADER = 0,
    TARGET_SOURCE = 1,
    TARGET_TEST = 2,
    TARGET_MAKEFILE = 3,
    TARGET_COPYRIGHT = 4,
    TARGET_LICENCE = 5,
};

struct module_targets {

    size_t count;
    char path[MODULE_TARGETS][PATH_MAX];

    /* Created by this call: set once create_file wrote it, which fails
     * for whatever is at the path. It was "nothing at the path when it
     * was checked": a file somebody else created between the check and a
     * failure was removed as if it was ours. */
    bool ours[MODULE_TARGETS];

    // the directories created by this call
    struct created_dirs dirs;
};

/*----------------------------------------------------------------------------*/

/* All files are checked before the first one is written: an existing file
 * must not leave a half generated module behind */
static bool targets_are_free(const char *root, const char *name, bool project,
                             struct module_targets *out) {

    struct {
        const char *dir;
        const char *name;
        const char *ext;
    } targets[MODULE_TARGETS] = {
        {OV_SOURCE_FILE_FOLDER_INCLUDE, name, ".h"},
        {OV_SOURCE_FILE_FOLDER_SOURCE, name, ".c"},
        {OV_SOURCE_FILE_FOLDER_SOURCE, name, "_test.c"},
        {NULL, "makefile", NULL},
        {"copyright", "copyright", NULL},
        {"copyright", "license.txt", NULL},
    };

    size_t count = project ? MODULE_TARGETS : 3;
    bool free_ = true;

    for (size_t i = 0; i < count; i++) {

        char path[PATH_MAX] = {0};
        if (!file_path(path, PATH_MAX, root, targets[i].dir, targets[i].name,
                       targets[i].ext))
            return false;

        if (0 == access(path, F_OK)) {
            fprintf(stderr, "File exists %s\n", path);
            free_ = false;
        }

        if (out) {

            memcpy(out->path[i], path, PATH_MAX);
            out->ours[i] = false;
            out->count = i + 1;
        }
    }
    return free_;
}

/*----------------------------------------------------------------------------*/

/* A module which failed after its first file left the files written so
 * far: a header without source, sources without makefile. Whatever this
 * call created is removed again, and then the directories it created
 * (the ones which were there before are not noted). */
static void remove_written_targets(struct module_targets *targets) {

    for (size_t i = 0; (i < targets->count) && (i < MODULE_TARGETS); i++) {

        if (targets->ours[i])
            unlink(targets->path[i]);
    }

    remove_created_dirs(&targets->dirs);
}

/*----------------------------------------------------------------------------*/

/* author, owner and note are written into C comments as they are: a "*\/"
 * ended the comment and turned the rest into code, a "/\*" is a warning
 * (-Wcomment), an error with -Werror. Such a text is refused. */
static bool fits_into_comment(const char *text) {

    return !text || (!strstr(text, "*/") && !strstr(text, "/*"));
}

/*----------------------------------------------------------------------------*/

/* The copyright header is one comment: opened at its start, closed at its
 * end (white space may follow) and nowhere else, whatever the texts in
 * it. */
static bool is_one_comment(const char *text) {

    if (!text || (0 != strncmp(text, "/*", 2)))
        return false;

    if (strstr(text + 1, "/*"))
        return false;

    const char *close = strstr(text + 2, "*/");
    if (!close)
        return false;

    for (const char *rest = close + 2; 0 != *rest; rest++) {
        if (!isspace((unsigned char)*rest))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool create_module_files(ov_source_file_config *config, bool project) {

    if (!config || !config->copyright.copyright.generate_header_string)
        return false;

    if (!fits_into_comment(config->copyright.author) ||
        !fits_into_comment(config->copyright.owner) ||
        !fits_into_comment(config->copyright.note) ||
        !fits_into_comment(config->project.url)) {

        fprintf(stderr, "Author, owner, note and url must not contain \"*/\" "
                        "or \"/*\": they are written into C comments\n");
        return false;
    }

    char *date = NULL;
    char *copyright_string = NULL;

    // too big for the stack of a tool which may run with a small one
    struct module_targets *targets = calloc(1, sizeof(struct module_targets));
    if (!targets)
        goto error;

    struct created_dirs *const dirs = &targets->dirs;

    date = ov_time_string(TIME_SCOPE_DAY);

    char path[PATH_MAX];
    memset(path, 0, PATH_MAX);

    char *time_string = ov_time_string(TIME_SCOPE_YEAR);
    copyright_string = config->copyright.copyright.generate_header_string(
        COPYRIGHT_PREFIX, COPYRIGHT_DEFAULT_INTRO, time_string,
        config->copyright.owner, config->copyright.note, COPYRIGHT_SUFFIX, 8,
        true, config->copyright.gpl_parameter);

    free(time_string);

    if (!copyright_string)
        goto error;

    // e.g. a program name of the GPL with "*/" in it
    if (!is_one_comment(copyright_string)) {
        fprintf(stderr, "The copyright header is no single C comment\n");
        goto error;
    }

    if (!date)
        goto error;

    if (!targets_are_free(config->project.path, config->project.name, project,
                          targets)) {

        // nothing was written, and what is there is not ours
        targets->count = 0;
        goto error;
    }

    if (!create_c_header_file(config->project.path, config, copyright_string,
                              date, dirs))
        goto error;

    targets->ours[TARGET_HEADER] = true;

    if (!create_c_source_file(config->project.path, config, copyright_string,
                              date, dirs))
        goto error;

    targets->ours[TARGET_SOURCE] = true;

    if (!create_c_test_file(config->project.path, config, copyright_string,
                            date, dirs))
        goto error;

    targets->ours[TARGET_TEST] = true;

    if (project) {

        time_string = ov_time_string(TIME_SCOPE_YEAR);
        char *makefile_copyright =
            config->copyright.copyright.generate_header_string(
                NULL, COPYRIGHT_DEFAULT_INTRO, time_string,
                config->copyright.owner, config->copyright.note, NULL, 0, true,
                config->copyright.gpl_parameter);
        free(time_string);

        bool makefile = makefile_copyright &&
                        create_makefile(config->project.path, config,
                                        makefile_copyright, dirs);
        free(makefile_copyright);
        if (!makefile)
            goto error;

        targets->ours[TARGET_MAKEFILE] = true;

        if (!fits(PATH_MAX,
                  snprintf(path, PATH_MAX, "%s/copyright", config->project.path)))
            goto error;

        if (!create_path(path, dirs))
            goto error;

        if (!create_file("copyright", NULL, copyright_string, path, NULL, dirs))
            goto error;

        targets->ours[TARGET_COPYRIGHT] = true;

        if (config->copyright.copyright.generate_full_text_licence) {

            free(copyright_string);
            copyright_string =
                config->copyright.copyright.generate_full_text_licence(
                    config->copyright.gpl_parameter);

            if (!copyright_string)
                goto error;

            if (!create_file("license.txt", NULL, copyright_string, path, NULL,
                             dirs))
                goto error;
        }
    }

    free(copyright_string);
    free(date);
    free(targets);
    return true;
error:
    if (targets)
        remove_written_targets(targets);
    free(targets);
    if (date)
        free(date);
    if (copyright_string)
        free(copyright_string);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_source_file_create_source_files(ov_source_file_config *config) {

    if (!config)
        goto error;

    if (!name_is_valid(config->project.name)) {
        fprintf(stderr, "Invalid name '%s': use a C identifier (letters, "
                        "digits and _)\n",
                config->project.name ? config->project.name : "");
        goto error;
    }

    char *project_path =
        ov_source_file_search_project_path(config->project.path);
    if (!project_path) {
        fprintf(stderr,
                "\nFailed to identify a project root path for PATH "
                "%s\n",
                config->project.path ? config->project.path : "(null)");
        goto error;
    }

    fprintf(stdout, "Using project PATH %s\n", project_path);

    /* The path found is used for this call only: it was left in the
     * config of the caller and never freed. */
    const char *path_of_caller = config->project.path;
    config->project.path = project_path;

    bool created = create_module_files(config, false);

    config->project.path = (char *)path_of_caller;
    free(project_path);

    return created;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_source_file_create_project(ov_source_file_config *config) {

    if (!config)
        goto error;

    if (!name_is_valid(config->project.name)) {
        fprintf(stderr, "Invalid name '%s': use a C identifier (letters, "
                        "digits and _)\n",
                config->project.name ? config->project.name : "");
        goto error;
    }

    char project_root[PATH_MAX];
    memset(project_root, 0, PATH_MAX);

    if (!generate_project_root_path(config, project_root, PATH_MAX))
        goto error;

    /* The directories of the project path which are created here are
     * removed again if the project is not created: an empty directory
     * with the name of the project was left. Without memory to note them
     * they stay. */
    struct created_dirs *root_dirs = calloc(1, sizeof(struct created_dirs));

    bool root_created = create_path(project_root, root_dirs);

    if (!root_created) {
        remove_created_dirs(root_dirs);
        free(root_dirs);
        goto error;
    }

    /* project_root is an array of this function: the pointer to it was
     * left in the config of the caller. */
    const char *path_of_caller = config->project.path;
    config->project.path = project_root;

    bool created = create_module_files(config, true);

    config->project.path = (char *)path_of_caller;

    // behind the ones of the module, which are within them
    if (!created)
        remove_created_dirs(root_dirs);

    free(root_dirs);

    return created;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static void print_usage(const char *name) {

    fprintf(stdout, "\n");
    fprintf(stdout, "USAGE          %s [OPTIONS]... [TARGET_NAME]\n", name);
    fprintf(stdout, "\n");
    fprintf(stdout,
            "EXAMPLES       %s --project --dir /home/project "
            "[TARGET_NAME]\n",
            name);
    fprintf(stdout, "               %s -pr [TARGET_NAME]\n", name);
    fprintf(stdout, "               %s [TARGET_NAME]\n", name);
    fprintf(stdout, "\n");
    fprintf(stdout, "OPTIONS        (GENERAL)\n");
    fprintf(stdout, "\n");
    fprintf(stdout,
            "               -p,     --project       create a new project "
            "instead of a module\n");
    fprintf(stdout,
            "               -n,     --name          define the target name "
            "explicit as argument\n");
    fprintf(stdout, "               -o,     --owner         define the target "
                    "owner explicit as argument\n");
    fprintf(stdout, "               -u,     --author        define an author "
                    "explicit as argument\n");
    fprintf(stdout,
            "               -x,     --note          define a copyright "
            "end note as argument\n");
    fprintf(stdout, "               -w,     --webpage       define a webpage "
                    "explicit as argument\n");
    fprintf(stdout,
            "               -d,     --dir           set the project's top "
            "dir (e.g. ~/home/projects)\n");
    fprintf(stdout,
            "               -v      --version       print the file version "
            "\n");
    fprintf(stdout,
            "               -h      --help          print this text \n");
    fprintf(stdout, "\n");
    fprintf(stdout, "               (COPYRIGHT)\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "               -r       --res           set copyright to "
                    "\"All rights reserved.\" \n");
    fprintf(stdout,
            "               -g       --gpl           set copyright to GPL "
            "v3 \n");
    fprintf(stdout, "               -a       --apache        set copyright to "
                    "APACHE v2 \n");
    fprintf(stdout,
            "               -b       --bsd           set copyright to BSD "
            "3Clause \n");
    fprintf(stdout,
            "               -m       --mit           set copyright to MIT "
            "\n");
    fprintf(stdout, "\n");
}

/*----------------------------------------------------------------------------*/

bool ov_source_file_read_user_input(int argc, char *argv[],
                                    ov_source_file_config *config,
                                    const char *app_name) {

    if (!config || !argv || (argc < 2))
        goto error;

    int c;
    int option_index = 0;

    /* Not static: a second call must not inherit the flags of the first */
    int flag_project = 0;

    int flag_gpl = 0;
    int flag_apache = 0;
    int flag_bsd3 = 0;
    int flag_mit = 0;
    int flag_res = 0;

    ov_reset_getopt();

    config->project.path = NULL;
    config->project.name = NULL;
    config->project.url = NULL;

    /* As the flags: owner, author and note of a call before are not the
     * ones of this call. They point to the argv of that call. */
    config->copyright.owner = NULL;
    config->copyright.author = NULL;
    config->copyright.note = NULL;

    if (!app_name)
        app_name = OV_SOURCE_FILE_NAME;

    char *string = NULL;

    while (1) {

        struct option long_options[] = {

            /* These options set a flag. */

            /* Project  ... distinguish between project & module */
            {"project", no_argument, &flag_project, 1},
            {"module", no_argument, &flag_project, 0},

            /* Licence  ... only one MAY be set */
            {"gpl", no_argument, &flag_gpl, 1},
            {"apache", no_argument, &flag_apache, 1},
            {"bsd", no_argument, &flag_bsd3, 1},
            {"mit", no_argument, &flag_mit, 1},
            {"res", no_argument, &flag_res, 1},

            /* These options don’t set a flag.
               We distinguish them by their indices. */
            {"help", optional_argument, 0, 'h'},
            {"version", optional_argument, 0, 'v'},
            {"owner", required_argument, 0, 'o'},
            {"author", required_argument, 0, 'u'},
            {"note", required_argument, 0, 'x'},
            {"webpage", required_argument, 0, 'w'},
            {"name", required_argument, 0, 'n'},
            {"dir", required_argument, 0, 'd'},
            {0, 0, 0, 0}};

        /* getopt_long stores the option index here. */

        c = getopt_long(argc, argv, "n:o:u:x:w:d:?hvpabgmr", long_options,
                        &option_index);

        /* Detect the end of the options. */
        if (c == -1)
            break;

        switch (c) {
        case 0:
            /* If this option set a flag, do nothing else
             * now. */
            if (long_options[option_index].flag != 0)
                break;

            printf("option %s", long_options[option_index].name);
            if (optarg)
                printf(" with arg %s", optarg);
            printf("\n");
            break;

        case 'h':
            print_usage(app_name);
            goto error;
            break;

        case '?':
            print_usage(app_name);
            goto error;
            break;

        case 'p':
            flag_project = 1;
            break;

        case 'n':
            printf("option -n (NAME of PROJECT) `%s'\n", optarg);
            config->project.name = optarg;
            break;

        case 'o':
            printf("option -o (OWNER of PROJECT) `%s'\n", optarg);
            config->copyright.owner = optarg;
            break;

        case 'u':
            printf("option -u (AUTHOR of PROJECT) `%s'\n", optarg);
            config->copyright.author = optarg;
            break;

        case 'x':
            printf("option -x (NOTE to PROJECT) `%s'\n", optarg);
            config->copyright.note = optarg;
            break;

        case 'w':
            printf("option -w (WEBPAGE of PROJECT) `%s'\n", optarg);
            config->project.url = optarg;
            break;

        case 'd':
            printf("option -d (DIR) `%s'\n", optarg);
            config->project.path = optarg;
            break;

        case 'v':
            OV_VERSION_PRINT(stdout);
            goto error;
            break;

        case 'a':
            flag_apache = 1;
            break;

        case 'b':
            flag_bsd3 = 1;
            break;

        case 'g':
            flag_gpl = 1;
            break;

        case 'm':
            flag_mit = 1;
            break;

        case 'r':
            flag_res = 1;
            break;

        default:
            print_usage(app_name);
            goto error;
        }
    }

    /* Validate input */

    fprintf(stdout, "Going to create a %s \n",
            (flag_project == 1) ? "PROJECT" : "MODULE");

    /* ... at max 1 copyright statement is selected */
    if ((flag_gpl + flag_apache + flag_mit + flag_res + flag_bsd3) > 1) {
        fprintf(stderr, "ERROR, multiple copyright statements selected\n");
        goto error;
    }

    /* ... a project name is set */
    if (config->project.name == NULL) {

        /* project name may be unspecified input parameter */
        if (optind < argc) {
            string = argv[optind++];
            fprintf(stdout, "Using name: %s\n", string);
            config->project.name = string;

        } else {
            fprintf(stderr, "ERROR, no name given, add -n \"name\" or "
                            "add a target_name as argument.\n");
            print_usage(app_name);
            goto error;
        }
    }

    fprintf(stdout, "... using name %s \n", config->project.name);

    /* ... set desired copyright */

    free(config->copyright.gpl_parameter);
    config->copyright.gpl_parameter = NULL;

    if (flag_gpl != 0) {

        struct ov_copyright_gpl_v3_parameter *parameter =
            calloc(1, sizeof(struct ov_copyright_gpl_v3_parameter));
        if (!parameter)
            goto error;

        parameter->type = GENERAL;
        parameter->program_name = config->project.name;
        config->copyright.copyright = ov_copyright_gpl_version_3();
        config->copyright.gpl_parameter = parameter;

    } else if (flag_bsd3 != 0) {

        config->copyright.copyright = ov_copyright_bsd_3clause();

    } else if (flag_mit != 0) {

        config->copyright.copyright = ov_copyright_mit();

    } else if (flag_res != 0) {

        config->copyright.copyright = ov_copyright_reserved();

    } else {

        config->copyright.copyright = ov_copyright_apache_version_2();
    }

    if (flag_project == 1) {
        config->project.create = true;
    } else {
        config->project.create = false;
    }

    return true;
error:
    ov_source_file_config_clear(config);
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_source_file_config_clear(ov_source_file_config *config) {

    if (!config)
        return;

    free(config->copyright.gpl_parameter);
    (*config) = (ov_source_file_config){0};
}

/*----------------------------------------------------------------------------*/

static __attribute__((unused)) bool ov_source_file_config_dump(FILE *stream,
                                const ov_source_file_config *config) {

    if (!stream || !config)
        goto error;

    if (0 > fprintf(stream,
                 "\n"
                 "CONFIG\n"
                 "\n"
                 "Project\n"
                 "   name:%s\n"
                 "   path:%s\n"
                 "    url:%s\n"
                 " create:%i\n"
                 "\n"
                 "Copyright\n"
                 "   author:%s\n"
                 "    owner:%s\n"
                 "     note:%s\n"
                 "\n",
                 config->project.name ? config->project.name : "(null)",
                 config->project.path ? config->project.path : "(null)",
                 config->project.url ? config->project.url : "(null)",
                 config->project.create,
                 config->copyright.author ? config->copyright.author : "(null)",
                 config->copyright.owner ? config->copyright.owner : "(null)",
                 config->copyright.note ? config->copyright.note : "(null)"))
        goto error;

    return true;
error:
    return false;
}
