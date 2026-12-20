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
        @file           ov_copyright_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @ingroup        ov_source_file

        @brief          Unit tests of the copyright headers and licence texts
                        of ov_source_file: the generic header generator with
                        its defaults, end note, indentation, prefix and
                        suffix, and each of the predefined copyrights.

        ------------------------------------------------------------------------
*/
#include "ov_copyright.c"
#include <ov_test/testrun.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

/* The licence notes of the headers, line by line as they have to appear */

static const char *const TEXT_APACHE =
    "Licensed under the Apache License, Version 2.0 (the \"License\");\n"
    "you may not use this file except in compliance with the License.\n"
    "You may obtain a copy of the License at\n"
    "\n"
    "        http://www.apache.org/licenses/LICENSE-2.0\n"
    "\n"
    "Unless required by applicable law or agreed to in writing, software\n"
    "distributed under the License is distributed on an \"AS IS\" BASIS,\n"
    "WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.\n"
    "See the License for the specific language governing permissions and\n"
    "limitations under the License.\n";

static const char *const TEXT_BSD3 =
    "Redistribution and use in source and binary forms, with or without\n"
    "modification, are permitted provided that the following conditions are met:\n"
    "    * Redistributions of source code must retain the above copyright\n"
    "      notice, this list of conditions and the following disclaimer.\n"
    "    * Redistributions in binary form must reproduce the above copyright\n"
    "      notice, this list of conditions and the following disclaimer in the\n"
    "      documentation and/or other materials provided with the distribution.\n"
    "    * Neither the name of the copyright holder nor the\n"
    "      names of its contributors may be used to endorse or promote products\n"
    "      derived from this software without specific prior written permission.\n"
    "\n"
    "THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS \"AS IS\" AND\n"
    "ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED\n"
    "WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE\n"
    "DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER BE LIABLE FOR ANY\n"
    "DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES\n"
    "(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;\n"
    "LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND\n"
    "ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT\n"
    "(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS\n"
    "SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.\n";

static const char *const TEXT_BSD2 =
    "Redistribution and use in source and binary forms, with or without\n"
    "modification, are permitted provided that the following conditions are met:\n"
    "\n"
    "1. Redistributions of source code must retain the above copyright notice, this\n"
    "   list of conditions and the following disclaimer.\n"
    "2. Redistributions in binary form must reproduce the above copyright notice,\n"
    "   this list of conditions and the following disclaimer in the documentation\n"
    "   and/or other materials provided with the distribution.\n"
    "\n"
    "THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS \"AS IS\" AND\n"
    "ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED\n"
    "WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE\n"
    "DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR\n"
    "ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES\n"
    "(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;\n"
    "LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND\n"
    "ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT\n"
    "(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS\n"
    "SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.\n";

static const char *const TEXT_MIT =
    "Permission is hereby granted, free of charge, to any person obtaining a copy\n"
    "of this software and associated documentation files (the \"Software\"), to deal\n"
    "in the Software without restriction, including without limitation the rights\n"
    "to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n"
    "copies of the Software, and to permit persons to whom the Software is\n"
    "furnished to do so, subject to the following conditions:\n"
    "\n"
    "The above copyright notice and this permission notice shall be included in all\n"
    "copies or substantial portions of the Software.\n"
    "\n"
    "THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\n"
    "IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\n"
    "FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\n"
    "AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\n"
    "LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\n"
    "OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\n"
    "SOFTWARE.\n";

#define TEXT_GPL(program, variant)                                             \
    "This file is part of " program "\n"                                       \
    "\n" program " is free software: you can redistribute it and/or modify\n"  \
    "it under the terms of the GNU " variant " Public License as published "   \
    "by\n"                                                                     \
    "the Free Software Foundation, either version 3 of the License, or\n"      \
    "(at your option) any later version.\n"                                    \
    "\n" program " is distributed in the hope that it will be useful,\n"       \
    "but WITHOUT ANY WARRANTY; without even the implied warranty of\n"         \
    "MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the\n"          \
    "GNU " variant " Public License for more details.\n"                       \
    "\n"                                                                       \
    "You should have received a copy of the GNU " variant " Public License\n"  \
    "along with " program ". If not, see <http://www.gnu.org/licenses/>.\n"

/*----------------------------------------------------------------------------*/

/* Takes the generated string. It has to be exactly the expected one. */
static bool header_is(char *header, const char *expected) {

    bool ok = header && (0 == strcmp(header, expected));

    if (!ok)
        fprintf(stderr, "\tgot      '%s'\n\texpected '%s'\n",
                header ? header : "(null)", expected);

    free(header);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* a + b + c in a new string */
static char *join(const char *a, const char *b, const char *c) {

    size_t size = strlen(a) + strlen(b) + strlen(c) + 1;
    char *out = calloc(1, size);
    if (out)
        snprintf(out, size, "%s%s%s", a, b, c);
    return out;
}

/*----------------------------------------------------------------------------*/

/* indent in front of each line of text which is not empty. Written here
 * on its own, to have something to compare the generated headers with. */
static char *indented(const char *text, const char *indent) {

    size_t ilen = strlen(indent);
    size_t lines = 1;
    for (const char *c = text; *c; c++)
        if ('\n' == *c)
            lines++;

    char *out = calloc(1, strlen(text) + lines * ilen + 1);
    if (!out)
        return NULL;

    char *p = out;
    bool line_start = true;

    for (const char *c = text; *c; c++) {

        if (line_start && ('\n' != *c)) {
            memcpy(p, indent, ilen);
            p += ilen;
        }

        *p++ = *c;
        line_start = ('\n' == *c);
    }

    return out;
}

/*----------------------------------------------------------------------------*/

/* The predefined copyright writes "Copyright (c) 2026 Owner", an empty
 * line and its text, with and without everything which may be added. */
static bool copyright_writes(ov_copyright copyright, void *custom,
                             const char *text) {

    bool ok = false;

    char *plain = join("Copyright (c) 2026 Owner\n\n", text, "");
    char *defaults =
        join("Copyright (c) [COPYRIGHT_YEAR] [COPYRIGHT_OWNER]\n\n", text, "");
    char *intro = join("(C) 2026 Owner\n\n", text, "");
    char *noted = join(plain ? plain : "", "\nnote\n", "");
    char *spaces = indented(noted ? noted : "", "        ");
    char *tabs = indented(noted ? noted : "", "\t");
    char *framed = join("/*\n", spaces ? spaces : "", "*/\n");

    if (!plain || !defaults || !intro || !noted || !spaces || !tabs || !framed)
        goto done;

    if (!header_is(copyright.generate_header_string(NULL, NULL, "2026", "Owner",
                                                    NULL, NULL, 0, true,
                                                    custom),
                   plain))
        goto done;

    /* Without indentation it does not matter what is asked for */
    if (!header_is(copyright.generate_header_string(NULL, NULL, "2026", "Owner",
                                                    NULL, NULL, 0, false,
                                                    custom),
                   plain))
        goto done;

    if (!header_is(copyright.generate_header_string(NULL, NULL, NULL, NULL,
                                                    NULL, NULL, 0, true,
                                                    custom),
                   defaults))
        goto done;

    if (!header_is(copyright.generate_header_string(NULL, "(C)", "2026",
                                                    "Owner", NULL, NULL, 0,
                                                    true, custom),
                   intro))
        goto done;

    if (!header_is(copyright.generate_header_string(NULL, NULL, "2026", "Owner",
                                                    "note", NULL, 0, true,
                                                    custom),
                   noted))
        goto done;

    if (!header_is(copyright.generate_header_string(NULL, NULL, "2026", "Owner",
                                                    "note", NULL, 8, true,
                                                    custom),
                   spaces))
        goto done;

    if (!header_is(copyright.generate_header_string(NULL, NULL, "2026", "Owner",
                                                    "note", NULL, 1, false,
                                                    custom),
                   tabs))
        goto done;

    if (!header_is(copyright.generate_header_string("/*\n", NULL, "2026",
                                                    "Owner", "note", "*/\n", 8,
                                                    true, custom),
                   framed))
        goto done;

    ok = true;

done:
    free(plain);
    free(defaults);
    free(intro);
    free(noted);
    free(spaces);
    free(tabs);
    free(framed);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool starts_with(const char *string, const char *start) {

    return string && (0 == strncmp(string, start, strlen(start)));
}

static bool ends_with(const char *string, const char *end) {

    if (!string)
        return false;

    size_t len = strlen(string);
    size_t elen = strlen(end);

    return (len >= elen) && (0 == strcmp(string + len - elen, end));
}

/* How often part is found in string */
static size_t count_of(const char *string, const char *part) {

    size_t count = 0;
    size_t len = strlen(part);

    for (const char *c = strstr(string, part); c; c = strstr(c + len, part))
        count++;

    return count;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_copyright_generate_header_string_defaults(void) {

    /* Nothing given: tags to be replaced later and all rights reserved */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, true),
                      "Copyright (c) [COPYRIGHT_YEAR] [COPYRIGHT_OWNER]\n"
                      "All rights reserved.\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, false),
                      "Copyright (c) [COPYRIGHT_YEAR] [COPYRIGHT_OWNER]\n"
                      "All rights reserved.\n"));

    /* Each of intro, year and owner on its own */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, "(C)", NULL, NULL, NULL, NULL, NULL, 0, true),
                      "(C) [COPYRIGHT_YEAR] [COPYRIGHT_OWNER]\n"
                      "All rights reserved.\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", NULL, NULL, NULL, NULL, 0, true),
                      "Copyright (c) 2026 [COPYRIGHT_OWNER]\n"
                      "All rights reserved.\n"));

    testrun(header_is(ov_copyright_generate_header_string(NULL, NULL, NULL,
                                                          "Owner", NULL, NULL,
                                                          NULL, 0, true),
                      "Copyright (c) [COPYRIGHT_YEAR] Owner\n"
                      "All rights reserved.\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, "Copyright", "2017-2026",
                          "Some Owner, Somewhere", NULL, NULL, NULL, 0, true),
                      "Copyright 2017-2026 Some Owner, Somewhere\n"
                      "All rights reserved.\n"));

    /* Empty is not the default: written as it is, the spaces stay */
    testrun(header_is(ov_copyright_generate_header_string(NULL, "", "", "",
                                                          NULL, NULL, NULL, 0,
                                                          true),
                      "  \nAll rights reserved.\n"));

    /* Nothing is interpreted: no format, UTF-8 as it is */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, "%s", "%d", "%n \xC3\xBC\xE2\x82\xAC", NULL,
                          NULL, NULL, 0, true),
                      "%s %d %n \xC3\xBC\xE2\x82\xAC\n"
                      "All rights reserved.\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_generate_header_string_text(void) {

    /* A text replaces "All rights reserved", an empty line in front */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "Some text.\n", NULL,
                          NULL, 0, true),
                      "Copyright (c) 2026 Owner\n\nSome text.\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, NULL, NULL, "Some text.\n", NULL, NULL,
                          0, true),
                      "Copyright (c) [COPYRIGHT_YEAR] [COPYRIGHT_OWNER]\n\n"
                      "Some text.\n"));

    /* Written as it is: no line end added, empty lines kept */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "no line end", NULL,
                          NULL, 0, true),
                      "Copyright (c) 2026 Owner\n\nno line end"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "", NULL, NULL, 0,
                          true),
                      "Copyright (c) 2026 Owner\n\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "\n\na\n\n\nb %s %d\n\n",
                          NULL, NULL, 0, true),
                      "Copyright (c) 2026 Owner\n\n\n\na\n\n\nb %s %d\n\n"));

    /* A text longer than any buffer on the way */
    const size_t lines = 5000;
    char *text = calloc(1, lines * 10 + 1);
    testrun(text);
    for (size_t i = 0; i < lines; i++)
        snprintf(text + i * 10, 11, "line %04zu\n", i);

    char *expected = join("Copyright (c) 2026 Owner\n\n", text, "");
    testrun(expected);
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", text, NULL, NULL, 0,
                          true),
                      expected));

    free(expected);
    free(text);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_generate_header_string_endnote(void) {

    /* An empty line, the note, a line end */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", NULL, "A note.", NULL,
                          0, true),
                      "Copyright (c) 2026 Owner\n"
                      "All rights reserved.\n"
                      "\n"
                      "A note.\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "Some text.\n",
                          "A note.", NULL, 0, true),
                      "Copyright (c) 2026 Owner\n"
                      "\n"
                      "Some text.\n"
                      "\n"
                      "A note.\n"));

    /* The note is written as it is: its own line ends in addition */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "Some text.\n",
                          "line 1\nline 2 %s\n", NULL, 0, true),
                      "Copyright (c) 2026 Owner\n"
                      "\n"
                      "Some text.\n"
                      "\n"
                      "line 1\nline 2 %s\n\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "Some text.\n", "", NULL,
                          0, true),
                      "Copyright (c) 2026 Owner\n\nSome text.\n\n\n"));

    /* A text without line end: the note starts on the next line */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "text", "note", NULL, 0,
                          true),
                      "Copyright (c) 2026 Owner\n\ntext\nnote\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_generate_header_string_prefix_suffix(void) {

    /* In front and behind, as they are: no line end added */
    testrun(header_is(ov_copyright_generate_header_string(
                          "/*\n", NULL, "2026", "Owner", NULL, NULL, "*/\n", 0,
                          true),
                      "/*\n"
                      "Copyright (c) 2026 Owner\n"
                      "All rights reserved.\n"
                      "*/\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          "<", NULL, "2026", "Owner", "t\n", NULL, ">", 0,
                          true),
                      "<Copyright (c) 2026 Owner\n\nt\n>"));

    /* One of them */
    testrun(header_is(ov_copyright_generate_header_string(
                          "# ", NULL, "2026", "Owner", "t\n", NULL, NULL, 0,
                          true),
                      "# Copyright (c) 2026 Owner\n\nt\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "t\n", NULL, "# end", 0,
                          true),
                      "Copyright (c) 2026 Owner\n\nt\n# end"));

    /* Empty ones change nothing */
    testrun(header_is(ov_copyright_generate_header_string(
                          "", NULL, "2026", "Owner", "t\n", NULL, "", 0, true),
                      "Copyright (c) 2026 Owner\n\nt\n"));

    /* Behind the note */
    testrun(header_is(ov_copyright_generate_header_string(
                          "/*\n", NULL, "2026", "Owner", "t\n", "note", "*/", 0,
                          true),
                      "/*\nCopyright (c) 2026 Owner\n\nt\n\nnote\n*/"));

    /* Never indented, whatever they contain */
    testrun(header_is(ov_copyright_generate_header_string(
                          "/*\n *\n", NULL, "2026", "Owner", "t\n", NULL,
                          " *\n */\n", 4, true),
                      "/*\n *\n"
                      "    Copyright (c) 2026 Owner\n"
                      "\n"
                      "    t\n"
                      " *\n */\n"));

    /* Not interpreted */
    testrun(header_is(ov_copyright_generate_header_string(
                          "%s%n", NULL, "2026", "Owner", "t\n", NULL, "%d%n", 0,
                          true),
                      "%s%nCopyright (c) 2026 Owner\n\nt\n%d%n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_generate_header_string_indent(void) {

    /* Each line which is not empty, with spaces or with tabs */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", NULL, NULL, NULL, 4,
                          true),
                      "    Copyright (c) 2026 Owner\n"
                      "    All rights reserved.\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", NULL, NULL, NULL, 2,
                          false),
                      "\t\tCopyright (c) 2026 Owner\n"
                      "\t\tAll rights reserved.\n"));

    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", NULL, NULL, NULL, 1,
                          true),
                      " Copyright (c) 2026 Owner\n"
                      " All rights reserved.\n"));

    /* Empty lines stay empty: no whitespace at the end of a line */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "a\n\nb\n\n\nc\n",
                          "note", NULL, 3, true),
                      "   Copyright (c) 2026 Owner\n"
                      "\n"
                      "   a\n"
                      "\n"
                      "   b\n"
                      "\n"
                      "\n"
                      "   c\n"
                      "\n"
                      "   note\n"));

    /* Lines which are indented already are indented more */
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "  a\n\tb\n", NULL, NULL,
                          2, true),
                      "  Copyright (c) 2026 Owner\n"
                      "\n"
                      "    a\n"
                      "  \tb\n"));

    /* A wide indentation */
    char wide[301] = {0};
    memset(wide, ' ', 300);

    char *expected = indented("Copyright (c) 2026 Owner\n\na\nb\n", wide);
    testrun(expected);
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, NULL, "2026", "Owner", "a\nb\n", NULL, NULL,
                          300, true),
                      expected));
    free(expected);

    /* A text which does not end with a line end and no note behind it:
     * its last line is indented as well (it was copied without the
     * indentation by ov_source_file_insert_at_each_line). */
    char *last = ov_copyright_generate_header_string(
        NULL, NULL, "2026", "Owner", "a\nlast", NULL, NULL, 4, true);
    testrun(last);
    testrun(strstr(last, "    a\n    last"));
    free(last);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_generate_header_string_limits(void) {

    /* The line with intro, year and owner has to fit into 5000 bytes
     * including what follows it. Longer is refused, not cut. */
    char owner[6001] = {0};
    char expected[5100] = {0};

    /* "I Y " + owner + "\n\n" in 4999 bytes */
    memset(owner, 'o', 4993);
    snprintf(expected, sizeof(expected), "I Y %s\n\nT\n", owner);
    testrun(4999 + 2 == strlen(expected));
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, "I", "Y", owner, "T\n", NULL, NULL, 0, true),
                      expected));

    memset(owner, 'o', 4994);
    testrun(NULL == ov_copyright_generate_header_string(NULL, "I", "Y", owner,
                                                        "T\n", NULL, NULL, 0,
                                                        true));

    memset(owner, 'o', 6000);
    testrun(NULL == ov_copyright_generate_header_string(NULL, "I", "Y", owner,
                                                        "T\n", NULL, NULL, 0,
                                                        true));
    testrun(NULL == ov_copyright_generate_header_string(
                        "/*", "I", "Y", owner, NULL, "note", "*/", 4, true));

    /* "I Y " + owner + "\nAll rights reserved.\n" in 4999 bytes */
    memset(owner, 0, sizeof(owner));
    memset(owner, 'o', 4973);
    snprintf(expected, sizeof(expected), "I Y %s\nAll rights reserved.\n",
             owner);
    testrun(4999 == strlen(expected));
    testrun(header_is(ov_copyright_generate_header_string(
                          NULL, "I", "Y", owner, NULL, NULL, NULL, 0, true),
                      expected));

    memset(owner, 'o', 4974);
    testrun(NULL == ov_copyright_generate_header_string(
                        NULL, "I", "Y", owner, NULL, NULL, NULL, 0, true));

    /* The same for a long intro and a long year */
    memset(owner, 'o', 6000);
    testrun(NULL == ov_copyright_generate_header_string(
                        NULL, owner, "Y", "O", "T\n", NULL, NULL, 0, true));
    testrun(NULL == ov_copyright_generate_header_string(
                        NULL, "I", owner, "O", NULL, NULL, NULL, 0, true));

    /* Note, prefix and suffix are not limited that way */
    char *framed = join(owner, "I Y O\n\nT\n\n", owner);
    testrun(framed);
    char *all = join(framed, "\n", owner);
    testrun(all);
    testrun(header_is(ov_copyright_generate_header_string(
                          owner, "I", "Y", "O", "T\n", owner, owner, 0, true),
                      all));
    free(all);
    free(framed);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_reserved(void) {

    ov_copyright copyright = ov_copyright_reserved();

    testrun(ov_copyright_generate_reserved == copyright.generate_header_string);

    /* No licence to write a text of */
    testrun(NULL == copyright.generate_full_text_licence);

    testrun(copyright_writes(copyright, NULL, "All rights reserved.\n"));

    testrun(header_is(copyright.generate_header_string(
                          "/**\n", NULL, "2026", "Owner", NULL, "*/", 2, true,
                          NULL),
                      "/**\n"
                      "  Copyright (c) 2026 Owner\n"
                      "\n"
                      "  All rights reserved.\n"
                      "*/"));

    /* Something custom is ignored */
    int custom = 1;
    testrun(copyright_writes(copyright, &custom, "All rights reserved.\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_apache_version_2(void) {

    ov_copyright copyright = ov_copyright_apache_version_2();

    testrun(ov_copyright_generate_apache_version_2 ==
            copyright.generate_header_string);
    testrun(ov_copyright_apache_version_2_full_text ==
            copyright.generate_full_text_licence);

    testrun(copyright_writes(copyright, NULL, TEXT_APACHE));

    int custom = 1;
    testrun(copyright_writes(copyright, &custom, TEXT_APACHE));

    /* The header as it is written to a source file of the project */
    testrun(header_is(
        copyright.generate_header_string(
            "/***\n", NULL, "2026", "Owner", "Part of a project.", "*/\n", 8,
            true, NULL),
        "/***\n"
        "        Copyright (c) 2026 Owner\n"
        "\n"
        "        Licensed under the Apache License, Version 2.0 (the "
        "\"License\");\n"
        "        you may not use this file except in compliance with the "
        "License.\n"
        "        You may obtain a copy of the License at\n"
        "\n"
        "                http://www.apache.org/licenses/LICENSE-2.0\n"
        "\n"
        "        Unless required by applicable law or agreed to in writing, "
        "software\n"
        "        distributed under the License is distributed on an \"AS IS\" "
        "BASIS,\n"
        "        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express "
        "or implied.\n"
        "        See the License for the specific language governing "
        "permissions and\n"
        "        limitations under the License.\n"
        "\n"
        "        Part of a project.\n"
        "*/\n"));

    /* The licence: complete, from its title to the end of the appendix */
    char *full = copyright.generate_full_text_licence(NULL);
    testrun(full);
    testrun(starts_with(full,
                        "                              Apache License\n"
                        "                        Version 2.0, January 2004\n"
                        "                     http://www.apache.org/licenses/\n"));
    testrun(1 == count_of(full, "TERMS AND CONDITIONS FOR USE, REPRODUCTION, "
                                "AND DISTRIBUTION\n"));
    testrun(1 == count_of(full, "\n1. Definitions.\n"));
    testrun(1 == count_of(full, "\n9. Accepting Warranty or Additional "
                                "Liability."));
    testrun(1 == count_of(full, "END OF TERMS AND CONDITIONS\n"));
    testrun(1 == count_of(full, "APPENDIX: How to apply the Apache License "
                                "to your work.\n"));
    testrun(1 == count_of(full, "Copyright [yyyy] [name of copyright "
                                "owner]\n"));
    testrun(ends_with(full, "See the License for the specific language "
                            "governing permissions and\n"
                            "limitations under the License.\n"));

    /* Not cut by the buffer it is written to */
    testrun(strlen(full) > 10000);
    testrun(strlen(full) < 15000 - 1);

    /* Each call a string of its own, with the same content */
    char *again = copyright.generate_full_text_licence(&custom);
    testrun(again);
    testrun(again != full);
    testrun(0 == strcmp(full, again));

    free(again);
    free(full);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_bsd_3clause(void) {

    ov_copyright copyright = ov_copyright_bsd_3clause();

    testrun(ov_copyright_generate_bsd_3clause ==
            copyright.generate_header_string);
    testrun(NULL == copyright.generate_full_text_licence);

    testrun(copyright_writes(copyright, NULL, TEXT_BSD3));

    int custom = 1;
    testrun(copyright_writes(copyright, &custom, TEXT_BSD3));

    /* Three conditions, the third one is what the 2 clause one has not */
    testrun(3 == count_of(TEXT_BSD3, "    * "));
    testrun(1 == count_of(TEXT_BSD3, "    * Neither the name of the copyright "
                                     "holder nor the\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_bsd_2clause(void) {

    ov_copyright copyright = ov_copyright_bsd_2clause();

    testrun(ov_copyright_generate_bsd_2clause ==
            copyright.generate_header_string);
    testrun(NULL == copyright.generate_full_text_licence);

    testrun(copyright_writes(copyright, NULL, TEXT_BSD2));

    int custom = 1;
    testrun(copyright_writes(copyright, &custom, TEXT_BSD2));

    testrun(1 == count_of(TEXT_BSD2, "\n1. Redistributions of source code"));
    testrun(1 == count_of(TEXT_BSD2, "\n2. Redistributions in binary form"));
    testrun(0 == count_of(TEXT_BSD2, "Neither the name"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_mit(void) {

    ov_copyright copyright = ov_copyright_mit();

    testrun(ov_copyright_generate_mit == copyright.generate_header_string);
    testrun(NULL == copyright.generate_full_text_licence);

    testrun(copyright_writes(copyright, NULL, TEXT_MIT));

    int custom = 1;
    testrun(copyright_writes(copyright, &custom, TEXT_MIT));

    testrun(starts_with(TEXT_MIT, "Permission is hereby granted, free of "
                                  "charge, to any person obtaining a copy\n"));
    testrun(ends_with(TEXT_MIT, "OTHER DEALINGS IN THE\nSOFTWARE.\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_gpl_version_3_header(void) {

    ov_copyright copyright = ov_copyright_gpl_version_3();

    testrun(ov_copyright_generate_gpl_version_3 ==
            copyright.generate_header_string);
    testrun(ov_copyright_gpl_version_3_full_text ==
            copyright.generate_full_text_licence);

    ov_copyright_gpl_v3_parameter parameter = {.type = GENERAL,
                                               .program_name = "prog"};

    /* The name of the licence follows the type, the program is named */
    testrun(copyright_writes(copyright, &parameter,
                             TEXT_GPL("prog", "General")));

    parameter.type = LESSER;
    testrun(copyright_writes(copyright, &parameter,
                             TEXT_GPL("prog", "Lesser General")));

    parameter.type = AFFERO;
    testrun(copyright_writes(copyright, &parameter,
                             TEXT_GPL("prog", "Affero General")));

    /* No name: a tag to be replaced later */
    parameter.program_name = NULL;
    testrun(copyright_writes(copyright, &parameter,
                             TEXT_GPL("[PROGRAM_NAME]", "Affero General")));

    parameter.type = GENERAL;
    parameter.program_name = "a program with spaces %s %n";
    testrun(copyright_writes(
        copyright, &parameter,
        TEXT_GPL("a program with spaces %s %n", "General")));

    /* Written out once */
    parameter.program_name = "ov_demo";
    testrun(header_is(
        copyright.generate_header_string("/*\n", NULL, "2026", "Owner", NULL,
                                         "*/\n", 4, true, &parameter),
        "/*\n"
        "    Copyright (c) 2026 Owner\n"
        "\n"
        "    This file is part of ov_demo\n"
        "\n"
        "    ov_demo is free software: you can redistribute it and/or modify\n"
        "    it under the terms of the GNU General Public License as published "
        "by\n"
        "    the Free Software Foundation, either version 3 of the License, "
        "or\n"
        "    (at your option) any later version.\n"
        "\n"
        "    ov_demo is distributed in the hope that it will be useful,\n"
        "    but WITHOUT ANY WARRANTY; without even the implied warranty of\n"
        "    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the\n"
        "    GNU General Public License for more details.\n"
        "\n"
        "    You should have received a copy of the GNU General Public "
        "License\n"
        "    along with ov_demo. If not, see <http://www.gnu.org/licenses/>.\n"
        "*/\n"));

    /* Without the parameter there is no header */
    testrun(NULL == copyright.generate_header_string(NULL, NULL, "2026",
                                                     "Owner", NULL, NULL, 0,
                                                     true, NULL));
    testrun(NULL == copyright.generate_header_string("/*", "(C)", "2026",
                                                     "Owner", "note", "*/", 4,
                                                     false, NULL));

    /* A type which is none */
    parameter.type = (ov_source_file_gpl_v3_types)3;
    testrun(NULL == copyright.generate_header_string(NULL, NULL, "2026",
                                                     "Owner", NULL, NULL, 0,
                                                     true, &parameter));
    parameter.type = (ov_source_file_gpl_v3_types)-1;
    testrun(NULL == copyright.generate_header_string(NULL, NULL, "2026",
                                                     "Owner", NULL, NULL, 0,
                                                     true, &parameter));

    /* A name which does not fit four times into the text of 2000 bytes
     * is refused, not cut */
    char name[2001] = {0};
    memset(name, 'p', 2000);
    parameter.type = GENERAL;
    parameter.program_name = name;
    testrun(NULL == copyright.generate_header_string(NULL, NULL, "2026",
                                                     "Owner", NULL, NULL, 0,
                                                     true, &parameter));

    name[400] = 0;
    testrun(NULL == copyright.generate_header_string(NULL, NULL, "2026",
                                                     "Owner", NULL, NULL, 0,
                                                     true, &parameter));

    /* One which fits is written four times */
    name[200] = 0;
    char *header = copyright.generate_header_string(
        NULL, NULL, "2026", "Owner", NULL, NULL, 0, true, &parameter);
    testrun(header);
    testrun(4 == count_of(header, name));
    testrun(strlen("Copyright (c) 2026 Owner\n\n" TEXT_GPL("", "General")) +
                4 * 200 ==
            strlen(header));
    testrun(ends_with(header, ". If not, see <http://www.gnu.org/licenses/>.\n"));
    free(header);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_copyright_gpl_version_3_full_text(void) {

    ov_copyright copyright = ov_copyright_gpl_version_3();
    testrun(copyright.generate_full_text_licence);

    testrun(NULL == copyright.generate_full_text_licence(NULL));

    ov_copyright_gpl_v3_parameter parameter = {.type = GENERAL,
                                               .program_name = "prog"};

    /* Each type its own licence, complete from the title to the last line */
    char *general = copyright.generate_full_text_licence(&parameter);
    testrun(general);
    testrun(starts_with(general,
                        "            GNU GENERAL PUBLIC LICENSE\n"
                        "               Version 3, 29 June 2007\n"));
    testrun(1 == count_of(general, "  TERMS AND CONDITIONS\n"));
    testrun(1 == count_of(general, "\n  0. Definitions.\n"));
    testrun(1 == count_of(general, "\n  17. Interpretation of Sections 15 "
                                   "and 16.\n"));
    testrun(1 == count_of(general, "END OF TERMS AND CONDITIONS\n"));
    testrun(ends_with(general,
                      "<https://www.gnu.org/licenses/why-not-lgpl.html>.\n\n"));
    testrun(strlen(general) > 30000);
    testrun(strlen(general) < 40000 - 1);

    parameter.type = LESSER;
    char *lesser = copyright.generate_full_text_licence(&parameter);
    testrun(lesser);
    testrun(starts_with(lesser,
                        "                   GNU LESSER GENERAL PUBLIC LICENSE\n"
                        "                       Version 3, 29 June 2007\n"));
    testrun(1 == count_of(lesser, "\n  0. Additional Definitions.\n"));
    testrun(1 == count_of(lesser, "\n  6. Revised Versions of the GNU Lesser "
                                  "General Public License.\n"));
    testrun(ends_with(lesser, "permanent authorization for you to choose that "
                              "version for the\nLibrary.\n"));
    testrun(strlen(lesser) > 7000);
    testrun(strlen(lesser) < 10000 - 1);

    parameter.type = AFFERO;
    char *affero = copyright.generate_full_text_licence(&parameter);
    testrun(affero);
    testrun(starts_with(affero,
                        "                    GNU AFFERO GENERAL PUBLIC LICENSE\n"
                        "                       Version 3, 19 November 2007\n"));
    testrun(1 == count_of(affero, "  TERMS AND CONDITIONS\n"));
    testrun(1 == count_of(affero, "\n  0. Definitions.\n"));
    testrun(1 == count_of(affero, "\n  13. Remote Network Interaction; Use "
                                  "with the GNU General Public License.\n"));
    testrun(1 == count_of(affero, "END OF TERMS AND CONDITIONS\n"));
    testrun(ends_with(affero, "<https://www.gnu.org/licenses/>.\n"));
    testrun(strlen(affero) > 30000);
    testrun(strlen(affero) < 40000 - 1);

    /* Three different texts */
    testrun(0 != strcmp(general, lesser));
    testrun(0 != strcmp(general, affero));
    testrun(0 != strcmp(lesser, affero));
    testrun(0 == count_of(general, "AFFERO"));
    testrun(0 == count_of(general, "LESSER"));

    /* The same as the functions of each type write */
    char *direct = ov_copyright_gpl_v3_general_licence();
    testrun(direct);
    testrun(0 == strcmp(general, direct));
    free(direct);

    direct = ov_copyright_gpl_v3_lesser_licence();
    testrun(direct);
    testrun(0 == strcmp(lesser, direct));
    free(direct);

    direct = ov_copyright_gpl_v3_affero_licence();
    testrun(direct);
    testrun(0 == strcmp(affero, direct));
    free(direct);

    /* The name of the program is not part of the licence */
    parameter.type = GENERAL;
    parameter.program_name = NULL;
    direct = copyright.generate_full_text_licence(&parameter);
    testrun(direct);
    testrun(0 == strcmp(general, direct));
    free(direct);

    /* A type which is none */
    parameter.type = (ov_source_file_gpl_v3_types)3;
    testrun(NULL == copyright.generate_full_text_licence(&parameter));

    free(general);
    free(lesser);
    free(affero);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_copyright_generate_header_string_defaults);
    testrun_test(test_ov_copyright_generate_header_string_text);
    testrun_test(test_ov_copyright_generate_header_string_endnote);
    testrun_test(test_ov_copyright_generate_header_string_prefix_suffix);
    testrun_test(test_ov_copyright_generate_header_string_indent);
    testrun_test(test_ov_copyright_generate_header_string_limits);

    testrun_test(test_ov_copyright_reserved);
    testrun_test(test_ov_copyright_apache_version_2);
    testrun_test(test_ov_copyright_bsd_3clause);
    testrun_test(test_ov_copyright_bsd_2clause);
    testrun_test(test_ov_copyright_mit);
    testrun_test(test_ov_copyright_gpl_version_3_header);
    testrun_test(test_ov_copyright_gpl_version_3_full_text);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
