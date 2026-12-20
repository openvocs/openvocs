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
        @file           ov_uri_test.c
        @author         Markus Töpfer

        @date           2020-01-03

        @ingroup        ov_uri

        @brief          Unit tests of


        ------------------------------------------------------------------------
*/
#include "ov_uri.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_uri_string_is_valid(void) {

    char *string = "http://www.openvocs.org/api?user?auth#password";
    size_t len = strlen(string);

    testrun(!ov_uri_string_is_valid(NULL, 0));
    testrun(!ov_uri_string_is_valid(string, 0));
    testrun(!ov_uri_string_is_valid(NULL, len));

    testrun(ov_uri_string_is_valid(string, len));

    string = "http://openvocs.org:1234/home?query#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://user@openvocs.org/home?query#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://user@openvocs.org:1234?query#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://user@openvocs.org:1234/?query";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://user@openvocs.org:1234/#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://user@openvocs.org:1234/home#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "/home?query#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "?query#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "xml://user@openvocs.org:1234/home?query#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "xml";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "//user:name@host/path";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:#frag";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:?query";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:path";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://de.wikipedia.org/wiki/URI";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "file:///etc/fstab";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "file:///C:/Users%20Res%20Id.html";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "geo:48.33,14.122;u=22.5";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "ldap://[2001:db8::7]/c=GB?objectClass?one";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "gopher://gopher.floodgap.com";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "mailto:John.Doe@example.com";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "sip:911@pbx.mycompany.com";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "news:comp.infosystems.www.servers.unix";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "data:text/plain;charset=iso-8859-7,%be%fa%be";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "tel:+1-816-555-1212";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "telnet://192.0.2.16:80/";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "urn:oasis:names:specification:docbook:dtd:xml:4.1.2";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "crid://broadcaster.com/movies/BestActionMovieEver";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://nobody:password@example.org:8080/cgi-bin/"
             "script.php?action=submit&pageid=86392001#section_2";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://user@host:1234/path?query#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "//user@host:1234/path?query#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "path?query#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "x:";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "path";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "//user@host";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "?query";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "#fragment";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:path";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:path#frag";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:path?query";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:path?query#frag";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:/path";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:/path#frag";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:/path?query";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:/path?query#frag";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:#frag";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:?query";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:?query#frag";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme://user@host/path";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme://user@host/path#frag";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme://user@host/path?query";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme://user@host/path?query#frag";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://de.wikipedia.org/wiki/URI";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "file:///C:/Users%20Res%20Id.html";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "file:///etc/fstab";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "geo:48.33,14.122;u=22.5";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "ldap://[2001:db8::7]/c=GB?objectClass?one";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "gopher://gopher.floodgap.com";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "news:comp.infosystems.www.servers.unix";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "data:text/plain;charset=iso-8859-7,%be%fa%be";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "tel:+1-816-555-1212";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "telnet://192.0.2.16:80/";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "urn:oasis:names:specification:docbook:dtd:xml:4.1.2";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "crid://broadcaster.com/movies/BestActionMovieEver";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://nobody:password@example.org:8080/cgi-bin/"
             "script.php?action=submit&pageid=86392001#section_2";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    string = "http://nobody:password@example.org:8080/cgi-bin/"
             "script.php?action=submit&pageid=86392001#section_2";
    testrun(ov_uri_string_is_valid(string, strlen(string)));

    // negative tests

    string = "user@host:1234/path?query#fragment";
    testrun(!ov_uri_string_is_valid(string, strlen(string)));

    string = "scheme:error\%path";
    testrun(!ov_uri_string_is_valid(string, strlen(string)));

    // TBD

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_uri_from_string(void) {

    char *string = "http://www.openvocs.org/api?user?auth#password";
    size_t len = strlen(string);

    testrun(!ov_uri_from_string(NULL, 0));
    testrun(!ov_uri_from_string(string, 0));
    testrun(!ov_uri_from_string(NULL, len));

    ov_uri *uri = ov_uri_from_string(string, len);
    testrun(uri);
    testrun(0 == strncmp(uri->scheme, "http", 4));
    testrun(0 == strncmp(uri->host, "www.openvocs.org", 16));
    testrun(0 == strncmp(uri->path, "/api", 4));
    testrun(0 == strncmp(uri->query, "?user?auth", 10));
    testrun(0 == strncmp(uri->fragment, "#password", 9));
    testrun(0 == uri->user);
    testrun(0 == uri->port);
    uri = ov_uri_free(uri);

    string = "http://openvocs.org:1234/home?query#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strncmp(uri->scheme, "http", 4));
    testrun(0 == strncmp(uri->host, "openvocs.org", 12));
    testrun(0 == strncmp(uri->path, "/home", 5));
    testrun(0 == strncmp(uri->query, "?query", 6));
    testrun(0 == strncmp(uri->fragment, "#fragment", 9));
    testrun(0 == uri->user);
    testrun(1234 == uri->port);
    uri = ov_uri_free(uri);

    string = "sip:loop1@168.129.1.1";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strncmp(uri->scheme, "sip", 3));
    testrun(0 == uri->path);
    testrun(0 == uri->query);
    testrun(0 == uri->fragment);
    testrun(0 == uri->port);
    testrun(0 != uri->host);
    testrun(0 != uri->user);
    testrun(0 == strncmp(uri->host, "168.129.1.1", 11));
    testrun(0 == strncmp(uri->user, "loop1", 5));
    uri = ov_uri_free(uri);

    string = "mailto:user@inbox";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strncmp(uri->scheme, "mailto", 5));
    testrun(0 == uri->path);
    testrun(0 == uri->query);
    testrun(0 == uri->fragment);
    testrun(0 == uri->port);
    testrun(0 != uri->host);
    testrun(0 != uri->user);
    testrun(0 == strncmp(uri->host, "inbox", 5));
    testrun(0 == strncmp(uri->user, "user", 4));

    uri = ov_uri_free(uri);

    string = "http://user@openvocs.org/home?query#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strncmp(uri->scheme, "http", 4));
    testrun(0 == strncmp(uri->host, "openvocs.org", 12));
    testrun(0 == strncmp(uri->path, "/home", 5));
    testrun(0 == strncmp(uri->query, "?query", 6));
    testrun(0 == strncmp(uri->fragment, "#fragment", 9));
    testrun(0 == strncmp(uri->user, "user", 4));
    testrun(0 == uri->port);
    uri = ov_uri_free(uri);

    string = "http://user@openvocs.org:1234?query#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strncmp(uri->scheme, "http", 4));
    testrun(0 == strncmp(uri->host, "openvocs.org", 12));
    testrun(0 == uri->path);
    testrun(0 == strncmp(uri->query, "?query", 6));
    testrun(0 == strncmp(uri->fragment, "#fragment", 9));
    testrun(0 == strncmp(uri->user, "user", 4));
    testrun(1234 == uri->port);
    uri = ov_uri_free(uri);

    string = "http://user@openvocs.org:1234/?query";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strncmp(uri->scheme, "http", 4));
    testrun(0 == strncmp(uri->host, "openvocs.org", 12));
    testrun(0 == strncmp(uri->path, "/", 1));
    testrun(0 == strncmp(uri->query, "?query", 6));
    testrun(0 == uri->fragment);
    testrun(0 == strncmp(uri->user, "user", 4));
    testrun(1234 == uri->port);
    uri = ov_uri_free(uri);

    string = "http://user@openvocs.org:1234/#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strncmp(uri->scheme, "http", 4));
    testrun(0 == strncmp(uri->host, "openvocs.org", 12));
    testrun(0 == strncmp(uri->path, "/", 1));
    testrun(0 == uri->query);
    testrun(0 == strncmp(uri->fragment, "#fragment", 9));
    testrun(0 == strncmp(uri->user, "user", 4));
    testrun(1234 == uri->port);
    uri = ov_uri_free(uri);

    string = "http://user@openvocs.org:1234/home#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strncmp(uri->scheme, "http", 4));
    testrun(0 == strncmp(uri->host, "openvocs.org", 12));
    testrun(0 == strncmp(uri->path, "/home", 5));
    testrun(0 == uri->query);
    testrun(0 == strncmp(uri->fragment, "#fragment", 9));
    testrun(0 == strncmp(uri->user, "user", 4));
    testrun(1234 == uri->port);
    uri = ov_uri_free(uri);

    string = "/home?query#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == uri->scheme);
    testrun(0 == uri->host);
    testrun(0 == uri->user);
    testrun(0 == uri->port);
    testrun(0 == strncmp(uri->path, "/home", 4));
    testrun(0 == strncmp(uri->query, "?query", 6));
    testrun(0 == strncmp(uri->fragment, "#fragment", 9));
    uri = ov_uri_free(uri);

    string = "?query#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == uri->scheme);
    testrun(0 == uri->host);
    testrun(0 == uri->user);
    testrun(0 == uri->port);
    testrun(0 == uri->path);
    testrun(0 == strncmp(uri->query, "?query", 6));
    testrun(0 == strncmp(uri->fragment, "#fragment", 9));
    uri = ov_uri_free(uri);

    string = "#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == uri->scheme);
    testrun(0 == uri->host);
    testrun(0 == uri->user);
    testrun(0 == uri->port);
    testrun(0 == uri->path);
    testrun(0 == uri->query);
    testrun(0 == strncmp(uri->fragment, "#fragment", 9));
    uri = ov_uri_free(uri);

    string = "xml";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == uri->scheme);
    testrun(0 == uri->host);
    testrun(0 == uri->user);
    testrun(0 == uri->port);
    testrun(0 == strncmp(uri->path, "xml", 3));
    testrun(0 == uri->query);
    testrun(0 == uri->fragment);
    uri = ov_uri_free(uri);

    string = "//user:name@host/path";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == uri->scheme);
    testrun(0 == strncmp(uri->host, "host", 4));
    testrun(0 == strncmp(uri->path, "/path", 5));
    testrun(0 == uri->query);
    testrun(0 == uri->fragment);
    testrun(0 == strncmp(uri->user, "user:name", 9));
    testrun(0 == uri->port);
    uri = ov_uri_free(uri);

    string = "file:///etc/fstab";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strncmp(uri->scheme, "file", 4));
    testrun(0 == uri->host);
    testrun(0 == uri->user);
    testrun(0 == uri->port);
    testrun(0 == strncmp(uri->path, "/etc/fstab", 10));
    testrun(0 == uri->query);
    testrun(0 == uri->fragment);
    uri = ov_uri_free(uri);

    // negative tests

    string = "user@host:1234/path?query#fragment";
    testrun(!ov_uri_from_string(string, strlen(string)));

    string = "scheme:error\%path";
    testrun(!ov_uri_from_string(string, strlen(string)));

    // TBD

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_uri_to_string(void) {

    char *string = "http://www.openvocs.org/api?user?auth#password";
    size_t len = strlen(string);
    char *out = NULL;
    ov_uri *uri = NULL;

    testrun(!ov_uri_to_string(NULL));

    uri = ov_uri_from_string(string, len);
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "http://openvocs.org:1234/home?query#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "http://user@openvocs.org/home?query#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "http://user@openvocs.org:1234?query#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "http://user@openvocs.org:1234/?query";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "http://user@openvocs.org:1234/#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "http://user@openvocs.org:1234/home#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "/home?query#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "?query#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "#fragment";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "xml";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "//user:name@host/path";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "file://x/etc/fstab";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, string, strlen(string)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    char *expect = "file:/etc/fstab";
    string = "file:///etc/fstab";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 != strncmp(out, string, strlen(string)));
    testrun(0 == strncmp(out, expect, strlen(expect)));
    out = ov_data_pointer_free(out);

    testrun(ov_uri_clear(uri));
    expect = "";
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strncmp(out, expect, strlen(expect)));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    // negative tests
    // TBD

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_uri_string_is_absolute(void) {

    char *string = "http://www.openvocs.org/api?user?auth";
    size_t len = strlen(string);

    testrun(!ov_uri_string_is_absolute(NULL, 0));
    testrun(!ov_uri_string_is_absolute(string, 0));
    testrun(!ov_uri_string_is_absolute(NULL, len));

    testrun(ov_uri_string_is_absolute(string, strlen(string)));

    string = "xml:/api?user";
    testrun(ov_uri_string_is_absolute(string, strlen(string)));

    string = "xml:path";
    testrun(ov_uri_string_is_absolute(string, strlen(string)));

    string = "xml:?query";
    testrun(ov_uri_string_is_absolute(string, strlen(string)));

    string = "path";
    testrun(!ov_uri_string_is_absolute(string, strlen(string)));

    string = "http://www.openvocs.org/api?user?auth#fragment";
    testrun(!ov_uri_string_is_absolute(string, strlen(string)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_uri_string_is_reference(void) {

    char *string = "http://www.openvocs.org/api?user?auth#password";
    size_t len = strlen(string);

    testrun(!ov_uri_string_is_reference(NULL, 0));
    testrun(!ov_uri_string_is_reference(string, 0));
    testrun(!ov_uri_string_is_reference(NULL, len));

    testrun(ov_uri_string_is_reference(string, strlen(string)));

    string = "xml:/api?user?auth#password";
    testrun(ov_uri_string_is_reference(string, strlen(string)));

    string = "xml:path";
    testrun(ov_uri_string_is_reference(string, strlen(string)));

    string = "path";
    testrun(ov_uri_string_is_reference(string, strlen(string)));

    // Valid RFC 3986 URI-reference (scheme + path-rootless allows ':')
    string = "scheme:colon:path/scheme";
    testrun(ov_uri_string_is_reference(string, strlen(string)));

    // Invalid scheme + colon in first segment of relative-ref
    string = "123:colon:path/scheme";
    testrun(!ov_uri_string_is_reference(string, strlen(string)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_uri_string_length(void) {

    char *string = "http://www.openvocs.org/api?user?auth#password";
    size_t len = strlen(string);

    testrun(!ov_uri_string_is_reference(NULL, 0));
    testrun(!ov_uri_string_is_reference(string, 0));
    testrun(!ov_uri_string_is_reference(NULL, len));

    testrun(ov_uri_string_is_reference(string, strlen(string)));

    string = "xml:/api?user?auth#password";
    testrun(ov_uri_string_is_reference(string, strlen(string)));

    string = "xml:path";
    testrun(ov_uri_string_is_reference(string, strlen(string)));

    string = "path";
    testrun(ov_uri_string_is_reference(string, strlen(string)));

    // Valid RFC 3986 URI-reference (scheme + path-rootless allows ':')
    string = "scheme:colon:path/scheme";
    testrun(ov_uri_string_is_reference(string, strlen(string)));

    // Invalid scheme + colon in first segment of relative-ref
    string = "123:colon:path/scheme";
    testrun(!ov_uri_string_is_reference(string, strlen(string)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_uri_clear(void) {

    char *string = "http://user@openvocs.org:1234/api?user?auth#password";

    ov_uri *uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(!ov_uri_clear(NULL));

    testrun(NULL != uri->scheme);
    testrun(NULL != uri->user);
    testrun(NULL != uri->host);
    testrun(0 != uri->port);

    testrun(NULL != uri->query);
    testrun(NULL != uri->fragment);

    testrun(ov_uri_clear(uri));

    testrun(NULL == uri->scheme);
    testrun(NULL == uri->user);
    testrun(NULL == uri->host);
    testrun(0 == uri->port);

    testrun(NULL == uri->query);
    testrun(NULL == uri->fragment);

    testrun(NULL == ov_uri_free(uri));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_uri_free(void) {

    // tested above
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_long_host(void) {

    /* A host which may be an address is not copied to an array on the
     * stack of its own size: 16 MiB fit. */

    const size_t length = 16 * 1024 * 1024;
    const char *forms[][2] = {{"http://[", "]/path"},
                              {"http://", "/path"},
                              {"http://[v1.", "]/path"}};

    for (size_t i = 0; i < 3; i++) {

        size_t size = strlen(forms[i][0]) + length + strlen(forms[i][1]);
        char *buffer = malloc(size + 1);
        testrun(buffer);

        memcpy(buffer, forms[i][0], strlen(forms[i][0]));
        memset(buffer + strlen(forms[i][0]), '1', length);
        strcpy(buffer + strlen(forms[i][0]) + length, forms[i][1]);

        bool valid = ov_uri_string_is_valid(buffer, size);
        ov_uri *uri = ov_uri_from_string(buffer, size);

        // no address within brackets
        if (0 == i) {
            testrun(!valid);
            testrun(NULL == uri);
        }

        testrun(valid == (NULL != uri));
        uri = ov_uri_free(uri);
        free(buffer);
    }

    testrun(ov_uri_string_is_valid("http://[::1]/path", 17));
    testrun(ov_uri_string_is_valid("http://127.0.0.1/path", 21));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_dot_segments(void) {

    /* ".." removes the segment in front of it, also as last segment. The
     * result is terminated and bound by PATH_MAX. */

    struct {
        const char *in;
        const char *out;
    } data[] = {{"/abc/../x", "/x"},
                {"/a/b/../c", "/a/c"},
                {"/a/bb/ccc/../../d", "/a/d"},
                {"/a/bb/ccc/../../../d", "/d"},
                {"a/bb/../c", "a/c"},
                {"a/../c", "c"},
                {"/a/b/..", "/a/"},
                {"/a/b/../..", "/"},
                {"/a/..", "/"},
                {"a/..", ""},
                {"/a/./b/.", "/a/b/"},
                {"/a/b/", "/a/b/"},
                {"/a//b///c", "/a/b/c"},
                {"/index.html", "/index.html"},
                {"/a/.../b", "/a/.../b"},
                {"/a/..b/c", "/a/..b/c"},
                {"/.a/b", "/.a/b"},
                {"/", "/"},
                {"/..", NULL},
                {"..", NULL},
                {"/a/../..", NULL},
                {"/a/../../etc/passwd", NULL},
                {"a/b/../../../c", NULL},
                {"", NULL}};

    // out of the documented size, checked by AddressSanitizer
    char *out = malloc(PATH_MAX);
    testrun(out);

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {

        memset(out, 'x', PATH_MAX);

        if (data[i].out) {

            testrun(ov_uri_path_remove_dot_segments(data[i].in, out));
            testrun(0 == strcmp(out, data[i].out));

        } else {

            testrun(!ov_uri_path_remove_dot_segments(data[i].in, out));
            testrun(0 == out[0]);
        }
    }

    // input which does not fit
    size_t size = 3 * PATH_MAX;
    char *in = malloc(size + 1);
    testrun(in);

    for (size_t i = 0; i < size; i += 2) {
        in[i] = 'a';
        in[i + 1] = '/';
    }
    in[size] = 0;

    memset(out, 'x', PATH_MAX);
    testrun(!ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == out[0]);

    memset(in, 'a', size);
    in[0] = '/';
    in[size] = 0;
    testrun(!ov_uri_path_remove_dot_segments(in, out));

    // the longest input which fits, and one byte more
    in[PATH_MAX - 1] = 0;
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(PATH_MAX - 1 == strlen(out));
    testrun(0 == strcmp(in, out));

    in[PATH_MAX - 1] = 'a';
    in[PATH_MAX] = 0;
    testrun(!ov_uri_path_remove_dot_segments(in, out));

    // long, but reduced to something which fits
    size_t used = 0;
    for (used = 0; used + 10 < size; used += 5)
        memcpy(in + used, "/a/..", 5);
    strcpy(in + used, "/done");

    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strcmp(out, "/done"));

    free(in);
    free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_uri *check_uri(const char *string) {

    // exact size, without terminator
    size_t size = strlen(string);
    char *exact = malloc(size);
    if (!exact)
        return NULL;

    memcpy(exact, string, size);

    ov_uri *uri = ov_uri_from_string(exact, size);

    if ((NULL != uri) != ov_uri_string_is_valid(exact, size))
        uri = ov_uri_free(uri);

    free(exact);
    return uri;
}

/*----------------------------------------------------------------------------*/

int check_valid_uris(void) {

    ov_uri *uri = NULL;

    /* A host starting with v is a reg-name, not IPvFuture. */

    uri = check_uri("http://vocs.de/");
    testrun(uri);
    testrun(0 == strcmp(uri->host, "vocs.de"));
    testrun(0 == strcmp(uri->path, "/"));
    uri = ov_uri_free(uri);

    uri = check_uri("http://v");
    testrun(uri);
    testrun(0 == strcmp(uri->host, "v"));
    uri = ov_uri_free(uri);

    uri = check_uri("https://video.example.com:8443/v1/x");
    testrun(uri);
    testrun(0 == strcmp(uri->host, "video.example.com"));
    testrun(8443 == uri->port);
    uri = ov_uri_free(uri);

    /* @ within path or query made the part in front of it a user. */

    uri = check_uri("http://host/path@x");
    testrun(uri);
    testrun(0 == strcmp(uri->host, "host"));
    testrun(NULL == uri->user);
    testrun(0 == strcmp(uri->path, "/path@x"));
    uri = ov_uri_free(uri);

    uri = check_uri("http://host/p?mail=a@b.c");
    testrun(uri);
    testrun(0 == strcmp(uri->host, "host"));
    testrun(0 == strcmp(uri->query, "?mail=a@b.c"));
    uri = ov_uri_free(uri);

    uri = check_uri("http://user@host/p@q");
    testrun(uri);
    testrun(0 == strcmp(uri->user, "user"));
    testrun(0 == strcmp(uri->host, "host"));
    testrun(0 == strcmp(uri->path, "/p@q"));
    uri = ov_uri_free(uri);

    /* / within a query and / or ? within a fragment are valid. */

    uri = check_uri("http://host/p?redirect=/a/b&x=?");
    testrun(uri);
    testrun(0 == strcmp(uri->path, "/p"));
    testrun(0 == strcmp(uri->query, "?redirect=/a/b&x=?"));
    uri = ov_uri_free(uri);

    uri = check_uri("http://host/p?q=1#section/2?x");
    testrun(uri);
    testrun(0 == strcmp(uri->query, "?q=1"));
    testrun(0 == strcmp(uri->fragment, "#section/2?x"));

    char *string = ov_uri_to_string(uri);
    testrun(string);
    testrun(0 == strcmp(string, "http://host/p?q=1#section/2?x"));
    free(string);
    uri = ov_uri_free(uri);

    testrun(NULL == check_uri("http://host/p#a#b"));
    testrun(NULL == check_uri("http://host/p?a b"));

    /* The port: digits within the authority only, not strtoll on the
     * buffer as it is. */

    uri = check_uri("http://host:80");
    testrun(uri);
    testrun(80 == uri->port);
    uri = ov_uri_free(uri);

    uri = check_uri("http://host:65535/x");
    testrun(uri);
    testrun(65535 == uri->port);
    uri = ov_uri_free(uri);

    testrun(NULL == check_uri("http://host:65536/x"));
    testrun(NULL == check_uri("http://host:+80/x"));
    testrun(NULL == check_uri("http://host:-80/x"));
    testrun(NULL == check_uri("http://host: 80/x"));
    testrun(NULL == check_uri("http://host:8x/x"));
    testrun(NULL == check_uri("http://host:99999999999999999999/x"));

    // "/" only: nothing behind it is read
    uri = check_uri("/");
    testrun(uri);
    testrun(0 == strcmp(uri->path, "/"));
    uri = ov_uri_free(uri);

    /* A port above 65535 needs more bytes than counted for the string. */

    uri = check_uri("http://host:1/x");
    testrun(uri);
    uri->port = 70000;
    testrun(0 == ov_uri_string_length(uri));
    testrun(NULL == ov_uri_to_string(uri));
    uri->port = 4000000000;
    testrun(NULL == ov_uri_to_string(uri));
    uri->port = 65535;
    string = ov_uri_to_string(uri);
    testrun(0 == strcmp(string, "http://host:65535/x"));
    free(string);
    uri = ov_uri_free(uri);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_uri_path_remove_dot_segments(void) {

    char in[PATH_MAX] = {0};
    char out[PATH_MAX] = {0};
    char *src = NULL;

    strcat(in, "/");

    testrun(!ov_uri_path_remove_dot_segments(NULL, NULL));
    testrun(!ov_uri_path_remove_dot_segments(NULL, out));
    testrun(!ov_uri_path_remove_dot_segments(in, NULL));

    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/", 1));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "test", 4));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "/test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "///////test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "///.//.//test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "x/../test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "test", 4));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "/x/../test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "/x/y/../../test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "/x/y/.././.././test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "/x/y/.././.././test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "//test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "//test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "/./test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "./test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "test", 4));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "../test";
    strncpy(in, src, strlen(src));
    testrun(!ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == out[0]);

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "x/../a";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "a", 1));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "../a";
    strncpy(in, src, strlen(src));
    testrun(!ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == out[0]);

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "b/../../a";
    strncpy(in, src, strlen(src));
    testrun(!ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == out[0]);

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "../b/../a";
    strncpy(in, src, strlen(src));
    testrun(!ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == out[0]);

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "x/../../a";
    strncpy(in, src, strlen(src));
    testrun(!ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == out[0]);

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "x/../y/.././.././test";
    strncpy(in, src, strlen(src));
    testrun(!ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == out[0]);

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "/x/../y/.././.././../test";
    strncpy(in, src, strlen(src));
    testrun(!ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == out[0]);

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "../../../../../../../.././.././../x/test";
    strncpy(in, src, strlen(src));
    testrun(!ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == out[0]);

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "/x/../y/../././test";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/test", 5));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "a/../../b";
    strncpy(in, src, strlen(src));
    testrun(!ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == out[0]);

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "a/../b/../c";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "c", 1));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "a//.././b//.//..//./c";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "c", 1));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    /* The last / before c will be interpreted as empty path and deleted */
    src = "a//.././b//.//..//.//c";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "c", 1));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    /* The first / will not be interpreted as empty path */
    src = "/a//.././b//.//..//./c";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/c", 2));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    /* The first / will not be interpreted as empty path */
    src = "//a//.././b//.//..//./c";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/c", 2));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    /* The first / will not be interpreted as empty path,
     * but the last slash still will */
    src = "//a//.././b//.//..//.//c";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/c", 2));

    memset(in, 0, PATH_MAX);
    memset(out, 0, PATH_MAX);
    src = "//a";
    strncpy(in, src, strlen(src));
    testrun(ov_uri_path_remove_dot_segments(in, out));
    testrun(0 == strncmp(out, "/a", 2));

    return testrun_log_success();
}

int check_rootless_and_written_path(void) {

    /* A rootless path is tried as an authority first (which is what a
     * sip uri is). If that fails there is none: no host found before
     * the failure is kept. */

    const char *string = "urn:isbn:0451450523";
    ov_uri *uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strcmp(uri->scheme, "urn"));
    testrun(NULL == uri->host);
    testrun(NULL == uri->user);
    testrun(0 == uri->port);
    testrun(0 == strcmp(uri->path, "isbn:0451450523"));

    char *out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strcmp(out, string));
    out = ov_data_pointer_free(out);
    uri = ov_uri_free(uri);

    string = "a:u@h:x";
    uri = ov_uri_from_string(string, strlen(string));
    if (uri) {
        testrun(NULL == uri->host);
        testrun(NULL == uri->user);
        testrun(0 == uri->port);
        uri = ov_uri_free(uri);
    }

    // ... and the authority which is one
    string = "sip:alice@example.com:5060";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strcmp(uri->user, "alice"));
    testrun(0 == strcmp(uri->host, "example.com"));
    testrun(5060 == uri->port);
    uri = ov_uri_free(uri);

    /* The path of an uri was written as it is, whatever it is. */

    string = "http://host:80/a/b?q=1#f";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);

    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strcmp(out, string));
    out = ov_data_pointer_free(out);

    char *path = uri->path;

    const char *no_path[] = {"/a b", "/a\r\nX: y", "no-slash", "/a\nb",
                             "/a<b>", "/a%zz"};

    for (size_t i = 0; i < sizeof(no_path) / sizeof(no_path[0]); i++) {

        uri->path = (char *)no_path[i];

        if (0 != ov_uri_string_length(uri)) {
            fprintf(stderr, "length of path %s\n", no_path[i]);
            testrun(false);
        }

        testrun(NULL == ov_uri_to_string(uri));
    }

    uri->path = "/";
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strcmp(out, "http://host:80/?q=1#f"));
    out = ov_data_pointer_free(out);

    uri->path = "";
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strcmp(out, "http://host:80?q=1#f"));
    out = ov_data_pointer_free(out);

    uri->path = "/a/b%20c/d:e";
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strcmp(out, "http://host:80/a/b%20c/d:e?q=1#f"));
    out = ov_data_pointer_free(out);

    // a port which is none
    uri->path = path;
    uri->port = 70000;
    testrun(0 == ov_uri_string_length(uri));
    testrun(NULL == ov_uri_to_string(uri));
    uri->port = 4000000000U;
    testrun(NULL == ov_uri_to_string(uri));
    uri->port = 65535;
    out = ov_uri_to_string(uri);
    testrun(out);
    testrun(0 == strcmp(out, "http://host:65535/a/b?q=1#f"));
    out = ov_data_pointer_free(out);

    uri = ov_uri_free(uri);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int check_reg_name_bounds(void) {

    /* A % with one digit at the end of the buffer: the second digit was
     * read behind it. A buffer of the exact size, for AddressSanitizer. */

    char *exact = malloc(4);
    testrun(exact);
    memcpy(exact, "ab%4", 4);

    testrun(!chars_are_reg_name(exact, 4));
    testrun(!chars_are_reg_name(exact, 3));
    testrun(chars_are_reg_name(exact, 2));
    free(exact);

    exact = malloc(5);
    testrun(exact);
    memcpy(exact, "ab%41", 5);
    testrun(chars_are_reg_name(exact, 5));
    free(exact);

    // bytes which are no ASCII are no name
    testrun(!chars_are_reg_name("h\xc3\xb6st", 5));
    testrun(!char_is_unreserved((char)0xe4));
    testrun(!chars_are_scheme("\xe4" "b", 2));
    testrun(!chars_are_percent_encoded("%\xff\xff", 3));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_uri_rfc3986_regressions(void) {

    const char *valid[] = {
        "urn:isbn:0451450523#sec1",
        "foo:a:b#c",
        "http://[v10.a:b]/path",
        "http://example.com:",
        "http://example.com/a//b",
        "http://example.com//foo",
        "////",
        "file:////a",
    };

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        size_t len = strlen(valid[i]);
        testrun(ov_uri_string_is_valid(valid[i], len));
        ov_uri *u = ov_uri_from_string(valid[i], len);
        testrun(u);
        char *s = ov_uri_to_string(u);
        testrun(s);
        ov_uri *again = ov_uri_from_string(s, strlen(s));
        testrun(again);
        free(s);
        again = ov_uri_free(again);
        u = ov_uri_free(u);
    }

    // Scheme-less relative path with colon in first segment must not serialize
    ov_uri bad = {.path = "foo:bar"};
    testrun(0 == ov_uri_string_length(&bad));
    testrun(NULL == ov_uri_to_string(&bad));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_uri_character_classes(void) {

    /* pct-encoded: % and two hex digits, all within the size given */

    testrun(chars_are_percent_encoded("%2f", 3));
    testrun(chars_are_percent_encoded("%AFx", 4));
    testrun(!chars_are_percent_encoded(NULL, 3));
    testrun(!chars_are_percent_encoded("%2f", 2));
    testrun(!chars_are_percent_encoded("a2f", 3));
    testrun(!chars_are_percent_encoded("%g2", 3));
    testrun(!chars_are_percent_encoded("%2g", 3));

    testrun(chars_are_allowed("a%20b", 5));
    testrun(!chars_are_allowed(NULL, 5));
    testrun(!chars_are_allowed("a", 0));
    testrun(!chars_are_allowed("a%2", 3));
    testrun(!chars_are_allowed("a%2x", 4));
    testrun(!chars_are_allowed("a b", 3));
    testrun(!chars_are_allowed("a\"b", 3));
    testrun(chars_are_allowed(":/?#[]@!$&'()*+,;=-._~", 22));

    /* scheme = ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) */

    testrun(char_is_scheme('+'));
    testrun(char_is_scheme('-'));
    testrun(char_is_scheme('.'));
    testrun(char_is_scheme('z'));
    testrun(char_is_scheme('7'));
    testrun(!char_is_scheme('_'));
    testrun(!char_is_scheme(':'));

    testrun(chars_are_scheme("h", 1));
    testrun(chars_are_scheme("svn+ssh-2.0", 11));
    testrun(!chars_are_scheme(NULL, 4));
    testrun(!chars_are_scheme("http", 0));
    testrun(!chars_are_scheme("1http", 5));
    testrun(!chars_are_scheme("+http", 5));
    testrun(!chars_are_scheme("ht_tp", 5));
    // only the length given counts
    testrun(chars_are_scheme("ht_tp", 2));

    /* userinfo = *( unreserved / pct-encoded / sub-delims / ":" ) */

    testrun(chars_are_user("user:pass", 9));
    testrun(chars_are_user("u%20s!$&'()*+,;=", 16));
    testrun(!chars_are_user(NULL, 4));
    testrun(!chars_are_user("user", 0));
    testrun(!chars_are_user("us@er", 5));
    testrun(!chars_are_user("us/er", 5));
    testrun(!chars_are_user("user%2", 6));
    testrun(!chars_are_user("user%2x", 7));
    testrun(chars_are_user("user%2f", 7));

    /* IP addresses */

    testrun(chars_are_ip(AF_INET, "127.0.0.1", 9));
    testrun(chars_are_ip(AF_INET6, "::1", 3));
    testrun(chars_are_ip(AF_INET6, "fe80::1:2", 9));
    testrun(!chars_are_ip(AF_INET, "::1", 3));
    testrun(!chars_are_ip(AF_INET6, "127.0.0.1", 9));
    testrun(!chars_are_ip(AF_INET, NULL, 9));
    testrun(!chars_are_ip(AF_INET, "1", 1));
    testrun(!chars_are_ip(AF_UNIX, "127.0.0.1", 9));
    testrun(!chars_are_ip(AF_INET, "127.0.0.256", 11));
    // the length given ends the address
    testrun(chars_are_ip(AF_INET, "127.0.0.12345", 10));
    testrun(!chars_are_ip(AF_INET, "127.0.0.12345", 13));
    // longer than any address
    testrun(!chars_are_ip(
        AF_INET6, "0000:0000:0000:0000:0000:0000:0000:0000:0000:0000:0000", 54));

    /* IPvFuture = "v" 1*HEXDIG "." 1*( unreserved / sub-delims / ":" ) */

    testrun(chars_are_ip_future("v1.a", 4));
    testrun(chars_are_ip_future("VaF.a:b!", 8));
    testrun(!chars_are_ip_future(NULL, 4));
    testrun(!chars_are_ip_future("v1.", 3));
    testrun(!chars_are_ip_future("x1.a", 4));
    // no hex digit
    testrun(!chars_are_ip_future("v.ab", 4));
    // only hex digits
    testrun(!chars_are_ip_future("v123", 4));
    // no dot behind the digits
    testrun(!chars_are_ip_future("v12x.a", 6));
    // nothing behind the dot
    testrun(!chars_are_ip_future("v123.", 5));
    testrun(!chars_are_ip_future("v1.a/b", 6));
    testrun(!chars_are_ip_future("v1.a[b", 6));

    testrun(chars_are_ip_literal("[::1]", 5));
    testrun(chars_are_ip_literal("[v1.a]", 6));
    testrun(!chars_are_ip_literal(NULL, 5));
    testrun(!chars_are_ip_literal("[:]", 3));
    testrun(!chars_are_ip_literal("::1]]", 5));
    testrun(!chars_are_ip_literal("[::1[", 5));
    testrun(!chars_are_ip_literal("[127.0.0.1]", 11));
    testrun(!chars_are_ip_literal("[host]", 6));

    /* reg-name = *( unreserved / pct-encoded / sub-delims ) */

    testrun(chars_are_reg_name("host.name-1_~", 13));
    testrun(chars_are_reg_name("anything", 0));
    testrun(chars_are_reg_name("h%41st", 6));
    testrun(!chars_are_reg_name(NULL, 4));
    testrun(!chars_are_reg_name("ho:st", 5));
    testrun(!chars_are_reg_name("ho@st", 5));
    testrun(!chars_are_reg_name("host%4", 6));
    testrun(!chars_are_reg_name("host%4x", 7));

    testrun(chars_are_host("[::1]", 5));
    testrun(chars_are_host("10.0.0.1", 8));
    testrun(chars_are_host("openvocs.org", 12));
    testrun(!chars_are_host(NULL, 5));
    testrun(!chars_are_host("host", 0));
    testrun(!chars_are_host("ho st", 5));
    testrun(!chars_are_host("[::1", 4));
    testrun(!chars_are_host("host:1", 6));

    /* pchar, ":" only if allowed */

    testrun(chars_are_path_chars("seg@ment:1", 10, true));
    testrun(!chars_are_path_chars("seg@ment:1", 10, false));
    testrun(chars_are_path_chars("seg@ment:1", 8, false));
    testrun(chars_are_path_chars("a%2Fb", 5, false));
    testrun(!chars_are_path_chars(NULL, 5, true));
    testrun(!chars_are_path_chars("a", 0, true));
    testrun(!chars_are_path_chars("a%2", 3, true));
    testrun(!chars_are_path_chars("a/b", 3, true));
    testrun(!chars_are_path_chars("a?b", 3, true));
    testrun(!chars_are_path_chars("a b", 3, true));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_uri_masks(void) {

    char *item = NULL;
    char *next = NULL;
    size_t len = 0;

    /* scheme: up to the first ":", if that is a scheme */

    const char *string = "http://host";
    testrun(!mask_scheme(NULL, 11, &item, &len, &next));
    testrun(!mask_scheme(string, 11, NULL, &len, &next));
    testrun(!mask_scheme(string, 11, &item, NULL, &next));
    testrun(!mask_scheme(string, 11, &item, &len, NULL));

    testrun(mask_scheme(string, 11, &item, &len, &next));
    testrun(4 == len);
    testrun(item == string);
    testrun(next == string + 5);

    // no ":" within the length given
    len = 99;
    testrun(mask_scheme(string, 4, &item, &len, &next));
    testrun(0 == len);
    testrun(next == string);

    // something else in front of the ":"
    string = "/path:x";
    len = 99;
    testrun(mask_scheme(string, 7, &item, &len, &next));
    testrun(0 == len);
    testrun(next == string);

    /* user: up to the first "@" of the authority */

    string = "user:pw@host/p@th";
    testrun(!mask_user(NULL, 17, &item, &len, &next));
    testrun(!mask_user(string, 17, NULL, &len, &next));
    testrun(!mask_user(string, 17, &item, NULL, &next));
    testrun(!mask_user(string, 17, &item, &len, NULL));

    testrun(mask_user(string, 17, &item, &len, &next));
    testrun(7 == len);
    testrun(item == string);
    testrun(next == string + 8);

    // the "@" of the path is none of a user
    string = "host/p@th";
    len = 99;
    testrun(mask_user(string, 9, &item, &len, &next));
    testrun(0 == len);
    testrun(next == string);

    string = "host?q@x";
    len = 99;
    testrun(mask_user(string, 8, &item, &len, &next));
    testrun(0 == len);

    // not the characters of a user, and an empty user
    string = "us[er@host";
    testrun(!mask_user(string, 10, &item, &len, &next));
    string = "@host";
    testrun(!mask_user(string, 5, &item, &len, &next));

    /* delimiters */

    string = "abc?d/e#f";
    testrun(NULL == next_general_delimiter(NULL, 9));
    testrun(string + 3 == next_general_delimiter(string, 9));
    testrun(NULL == next_general_delimiter(string, 3));
    testrun(NULL == next_major_delimiter(NULL, 9));
    testrun(string + 3 == next_major_delimiter(string, 9));
    testrun(string + 5 == next_major_delimiter(string + 4, 5));
    testrun(string + 7 == next_major_delimiter(string + 6, 3));
    testrun(NULL == next_major_delimiter(string, 3));
    // ":" and "@" are general delimiters, but do not end an authority
    string = "ab:c@d";
    testrun(string + 2 == next_general_delimiter(string, 6));
    testrun(NULL == next_major_delimiter(string, 6));

    /* host */

    string = "[::1]:80/x";
    testrun(!mask_host(NULL, 10, &item, &len, &next));
    testrun(!mask_host(string, 10, NULL, &len, &next));
    testrun(!mask_host(string, 10, &item, NULL, &next));
    testrun(!mask_host(string, 10, &item, &len, NULL));

    testrun(mask_host(string, 10, &item, &len, &next));
    testrun(5 == len);
    testrun(item == string);
    testrun(next == string + 5);

    // nothing there: an empty host
    len = 99;
    testrun(mask_host(string, 0, &item, &len, &next));
    testrun(0 == len);
    testrun(next == string);

    // the bracket is not closed, or closed around something else
    testrun(!mask_host(string, 4, &item, &len, &next));
    string = "[host]";
    testrun(!mask_host(string, 6, &item, &len, &next));

    string = "vocs.de:80";
    testrun(mask_host(string, 10, &item, &len, &next));
    testrun(7 == len);
    testrun(next == string + 7);

    string = "10.0.0.1";
    testrun(mask_host(string, 8, &item, &len, &next));
    testrun(8 == len);
    testrun(next == string + 8);

    string = "ho st/";
    testrun(!mask_host(string, 6, &item, &len, &next));

    /* port */

    ov_uri uri = {0};
    string = ":8080/x";
    testrun(!mask_port(NULL, 7, &item, &len, &next, &uri));
    testrun(!mask_port(string, 7, NULL, &len, &next, &uri));
    testrun(!mask_port(string, 7, &item, NULL, &next, &uri));
    testrun(!mask_port(string, 7, &item, &len, NULL, &uri));
    testrun(0 == uri.port);

    testrun(mask_port(string, 7, &item, &len, &next, &uri));
    testrun(4 == len);
    testrun(item == string + 1);
    testrun(next == string + 5);
    testrun(8080 == uri.port);

    // without uri the port is masked only
    len = 0;
    testrun(mask_port(string, 7, &item, &len, &next, NULL));
    testrun(4 == len);

    // nothing there, no port there
    uri.port = 1;
    len = 99;
    testrun(mask_port(string, 0, &item, &len, &next, &uri));
    testrun(0 == len);
    testrun(next == string);
    len = 99;
    testrun(mask_port(string + 1, 6, &item, &len, &next, &uri));
    testrun(0 == len);
    testrun(next == string + 1);
    testrun(1 == uri.port);

    string = ":65535";
    testrun(mask_port(string, 6, &item, &len, &next, &uri));
    testrun(65535 == uri.port);
    testrun(next == string + 6);
    string = ":65536";
    uri.port = 1;
    testrun(!mask_port(string, 6, &item, &len, &next, &uri));
    testrun(1 == uri.port);
    // the digits within the length given
    testrun(mask_port(string, 3, &item, &len, &next, &uri));
    testrun(65 == uri.port);
    testrun(2 == len);

    // ":" without digits is the port 0 (port = *DIGIT)
    string = ":/x";
    testrun(mask_port(string, 3, &item, &len, &next, &uri));
    testrun(0 == len);
    testrun(0 == uri.port);
    testrun(next == string + 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_uri_checks(void) {

    char *next = NULL;

    /* path segments */

    const char *string = "a/b:c/d?e/f";
    testrun(!check_with_delimiter(NULL, 11, &next, '/', true));
    testrun(!check_with_delimiter(string, 11, NULL, '/', true));
    testrun(!check_with_delimiter(string, 11, &next, 0, true));

    // the path ends with the query
    testrun(check_with_delimiter(string, 11, &next, '/', true));
    testrun(next == string + 7);

    // ":" is refused within the first segment only
    testrun(check_with_delimiter(string, 11, &next, '/', false));
    testrun(next == string + 7);
    string = "a:b/c";
    testrun(!check_with_delimiter(string, 5, &next, '/', false));
    testrun(check_with_delimiter(string, 5, &next, '/', true));
    testrun(next == string + 5);
    // a single segment with ":"
    testrun(!check_with_delimiter(string, 3, &next, '/', false));
    testrun(check_with_delimiter(string, 3, &next, '/', true));
    testrun(next == string + 3);

    string = "a/b c/d";
    testrun(!check_with_delimiter(string, 7, &next, '/', true));
    string = "a/b/c d";
    testrun(!check_with_delimiter(string, 7, &next, '/', true));
    string = "a/b/c d#x";
    testrun(!check_with_delimiter(string, 9, &next, '/', true));
    // empty segments, and a path which ends with "/"
    string = "a//b/";
    testrun(check_with_delimiter(string, 5, &next, '/', true));
    testrun(next == string + 5);
    string = "a/#f";
    testrun(check_with_delimiter(string, 4, &next, '/', true));
    testrun(next == string + 2);

    // some other delimiter: the last item ends with / ? or #
    string = "a;b;c/d";
    testrun(check_with_delimiter(string, 7, &next, ';', true));
    testrun(next == string + 5);
    string = "a;b;/d";
    testrun(check_with_delimiter(string, 6, &next, ';', true));
    testrun(next == string + 4);
    string = "a;b; /d";
    testrun(!check_with_delimiter(string, 7, &next, ';', true));

    /* query and fragment */

    string = "a/b?c:d@e%20#f";
    testrun(!check_query_or_fragment(NULL, 14, &next, false));
    testrun(!check_query_or_fragment(string, 14, NULL, false));

    // a query ends with "#", a fragment contains none
    testrun(check_query_or_fragment(string, 14, &next, false));
    testrun(next == string + 12);
    testrun(!check_query_or_fragment(string, 14, &next, true));
    testrun(check_query_or_fragment(string, 12, &next, true));
    testrun(next == string + 12);

    testrun(!check_query_or_fragment("a%2", 3, &next, false));
    testrun(!check_query_or_fragment("a%zz", 4, &next, false));
    testrun(!check_query_or_fragment("a b", 3, &next, false));
    testrun(!check_query_or_fragment("a[b", 3, &next, true));
    string = "";
    testrun(check_query_or_fragment(string, 0, &next, true));
    testrun(next == string);

    /* path-absolute: "/" but not "//" */

    ov_uri uri = {0};

    string = "/a/b?q";
    testrun(!check_path_absolute(NULL, 6, &next, &uri));
    testrun(!check_path_absolute(string, 6, NULL, &uri));
    testrun(!check_path_absolute(string, 0, &next, &uri));
    testrun(!check_path_absolute(string + 1, 5, &next, &uri));
    testrun(!check_path_absolute("//a", 3, &next, &uri));
    testrun(!check_path_absolute("/a b", 4, &next, &uri));
    testrun(NULL == uri.path);

    testrun(check_path_absolute(string, 6, &next, &uri));
    testrun(next == string + 4);
    testrun(0 == strcmp(uri.path, "/a/b"));
    testrun(ov_uri_clear(&uri));

    // "/" only, and checked without uri
    testrun(check_path_absolute(string, 1, &next, &uri));
    testrun(next == string + 1);
    testrun(0 == strcmp(uri.path, "/"));
    testrun(ov_uri_clear(&uri));
    testrun(check_path_absolute(string, 6, &next, NULL));
    testrun(next == string + 4);

    /* authority and path */

    string = "//user@host:80/a?q";
    testrun(!check_path_with_authority(NULL, 18, &next, &uri));
    testrun(!check_path_with_authority(string, 18, NULL, &uri));
    testrun(!check_path_with_authority(string, 1, &next, &uri));
    testrun(!check_path_with_authority(string + 1, 17, &next, &uri));
    testrun(!check_path_with_authority("a/user@host", 11, &next, &uri));
    testrun(NULL == uri.host);

    testrun(check_path_with_authority(string, 18, &next, &uri));
    testrun(next == string + 16);
    testrun(0 == strcmp(uri.user, "user"));
    testrun(0 == strcmp(uri.host, "host"));
    testrun(80 == uri.port);
    testrun(0 == strcmp(uri.path, "/a"));
    testrun(ov_uri_clear(&uri));

    // authority only, authority and query
    testrun(check_path_with_authority(string, 11, &next, &uri));
    testrun(next == string + 11);
    testrun(0 == strcmp(uri.host, "host"));
    testrun(NULL == uri.path);
    testrun(0 == uri.port);
    testrun(ov_uri_clear(&uri));

    string = "//host#f";
    testrun(check_path_with_authority(string, 8, &next, &uri));
    testrun(next == string + 6);
    testrun(NULL == uri.path);
    testrun(ov_uri_clear(&uri));

    // not a user, not a host, not a port, not a path
    testrun(!check_path_with_authority("//u[@host", 9, &next, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!check_path_with_authority("//[host", 7, &next, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!check_path_with_authority("//host:99999", 12, &next, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!check_path_with_authority("//host:80x", 10, &next, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!check_path_with_authority("//host/a b", 10, &next, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(check_path_with_authority(string, 8, &next, NULL));

    string = "user@host:80/a?q";
    testrun(!check_with_authority(NULL, 16, &next, &uri));
    testrun(!check_with_authority(string, 16, NULL, &uri));
    testrun(!check_with_authority(string, 0, &next, &uri));
    // one byte is a host
    testrun(check_with_authority(string, 1, &next, &uri));
    testrun(next == string + 1);
    testrun(0 == strcmp(uri.host, "u"));
    testrun(ov_uri_clear(&uri));
    testrun(check_with_authority(string, 16, &next, &uri));
    testrun(next == string + 14);
    testrun(0 == strcmp(uri.user, "user"));
    testrun(0 == strcmp(uri.host, "host"));
    testrun(80 == uri.port);
    testrun(0 == strcmp(uri.path, "/a"));
    testrun(ov_uri_clear(&uri));
    testrun(!check_with_authority("u[@host", 7, &next, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!check_with_authority("ho st", 5, &next, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!check_with_authority("host:99999", 10, &next, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!check_with_authority("host/a b", 8, &next, &uri));
    testrun(ov_uri_clear(&uri));
    string = "host?q";
    testrun(check_with_authority(string, 6, &next, NULL));
    testrun(next == string + 4);

    /* path-rootless: nothing of an authority is kept for a plain path */

    string = "isbn:0451450523";
    testrun(!check_path_rootless(NULL, 15, &next, &uri));
    testrun(!check_path_rootless(string, 15, NULL, &uri));
    testrun(!check_path_rootless(string, 0, &next, &uri));
    testrun(!check_path_rootless("/a", 2, &next, &uri));
    testrun(!check_path_rootless("a b", 3, &next, &uri));
    testrun(ov_uri_clear(&uri));

    testrun(check_path_rootless(string, 15, &next, &uri));
    testrun(next == string + 15);
    testrun(0 == strcmp(uri.path, string));
    testrun(NULL == uri.host);
    testrun(NULL == uri.user);
    testrun(0 == uri.port);
    testrun(ov_uri_clear(&uri));
    testrun(check_path_rootless(string, 15, &next, NULL));

    /* path-noscheme: no ":" within the first segment */

    string = "a/b:c";
    testrun(!check_path_no_scheme(NULL, 5, &next, &uri));
    testrun(!check_path_no_scheme(string, 5, NULL, &uri));
    testrun(!check_path_no_scheme(string, 0, &next, &uri));
    testrun(!check_path_no_scheme("/a", 2, &next, &uri));
    testrun(!check_path_no_scheme("a:b/c", 5, &next, &uri));
    testrun(NULL == uri.path);
    testrun(check_path_no_scheme(string, 5, &next, &uri));
    testrun(next == string + 5);
    testrun(0 == strcmp(uri.path, string));
    testrun(ov_uri_clear(&uri));
    testrun(check_path_no_scheme(string, 5, &next, NULL));

    /* hier-part and relative-part */

    string = "/a";
    testrun(!check_hierarchical_path(NULL, 2, &next, &uri));
    testrun(!check_hierarchical_path(string, 2, NULL, &uri));
    testrun(!check_relative_path(NULL, 2, &next, &uri));
    testrun(!check_relative_path(string, 2, NULL, &uri));

    // path-empty
    next = NULL;
    testrun(check_hierarchical_path(string, 0, &next, &uri));
    testrun(check_relative_path(string, 0, &next, &uri));
    testrun(check_hierarchical_path("?q", 2, &next, &uri));
    testrun(check_relative_path("?q", 2, &next, &uri));
    testrun(check_relative_path("#f", 2, &next, &uri));
    testrun(NULL == next);
    testrun(NULL == uri.path);
    // path-empty in front of a fragment: nothing is consumed
    const char *fragment_only = "#f";
    testrun(check_hierarchical_path(fragment_only, 2, &next, &uri));
    testrun(next == fragment_only);
    testrun(NULL == uri.path);
    testrun(NULL == uri.host);
    testrun(ov_uri_clear(&uri));

    testrun(check_hierarchical_path(string, 2, &next, &uri));
    testrun(0 == strcmp(uri.path, "/a"));
    testrun(ov_uri_clear(&uri));
    testrun(check_relative_path(string, 2, &next, &uri));
    testrun(0 == strcmp(uri.path, "/a"));
    testrun(ov_uri_clear(&uri));

    testrun(check_hierarchical_path("//h/a", 5, &next, &uri));
    testrun(0 == strcmp(uri.host, "h"));
    testrun(0 == strcmp(uri.path, "/a"));
    testrun(ov_uri_clear(&uri));
    testrun(check_relative_path("//h/a", 5, &next, &uri));
    testrun(0 == strcmp(uri.host, "h"));
    testrun(ov_uri_clear(&uri));

    // ":" in the first segment: fine behind a scheme, not without
    testrun(check_hierarchical_path("a:b", 3, &next, &uri));
    testrun(0 == strcmp(uri.path, "a:b"));
    testrun(ov_uri_clear(&uri));
    testrun(!check_relative_path("a:b", 3, &next, &uri));
    testrun(NULL == uri.path);
    testrun(check_relative_path("a/b", 3, &next, &uri));
    testrun(0 == strcmp(uri.path, "a/b"));
    testrun(ov_uri_clear(&uri));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_uri_parse_and_write(void) {

    ov_uri uri = {0};

    /* absolute-URI = scheme ":" hier-part [ "?" query ] */

    testrun(!parse_uri_string_absolute(NULL, 10, &uri));
    testrun(!parse_uri_string_absolute("http://h", 0, &uri));
    testrun(!parse_uri_string_absolute("http://h h", 10, &uri));
    testrun(NULL == uri.scheme);
    // no scheme
    testrun(!parse_uri_string_absolute("//host/a", 8, &uri));
    testrun(NULL == uri.host);
    // a fragment is not part of an absolute URI
    testrun(!parse_uri_string_absolute("http://h/a#f", 12, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!parse_uri_string_absolute("http://h/a?q#f", 14, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!parse_uri_string_absolute("http://h:99999", 14, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!parse_uri_string_absolute("http:#f", 7, &uri));
    testrun(ov_uri_clear(&uri));

    testrun(parse_uri_string_absolute("http://h/a?q=1/2", 16, &uri));
    testrun(0 == strcmp(uri.scheme, "http"));
    testrun(0 == strcmp(uri.host, "h"));
    testrun(0 == strcmp(uri.path, "/a"));
    testrun(0 == strcmp(uri.query, "?q=1/2"));
    testrun(NULL == uri.fragment);
    testrun(ov_uri_clear(&uri));

    testrun(parse_uri_string_absolute("http:", 5, &uri));
    testrun(0 == strcmp(uri.scheme, "http"));
    testrun(NULL == uri.path);
    testrun(ov_uri_clear(&uri));

    testrun(parse_uri_string_absolute("http:?q", 7, &uri));
    testrun(0 == strcmp(uri.query, "?q"));
    testrun(ov_uri_clear(&uri));

    testrun(ov_uri_string_is_absolute("http://h/a?q", 12));
    testrun(!ov_uri_string_is_absolute("http://h/a#f", 12));
    testrun(ov_uri_string_is_reference("http://h/a#f", 12));
    testrun(ov_uri_string_is_valid("http://h/a#f", 12));
    testrun(!ov_uri_string_is_valid("http://h/a#f#g", 14));

    /* URI-reference */

    testrun(!parse_uri_string_reference(NULL, 10, &uri));
    testrun(!parse_uri_string_reference("a/b", 0, &uri));
    testrun(!parse_uri_string_reference("a b", 3, &uri));
    testrun(!parse_uri_string_reference("a/b?q r", 7, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!parse_uri_string_reference("a/b#f#g", 7, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!parse_uri_string_reference("http://h:99999#f", 16, &uri));
    testrun(ov_uri_clear(&uri));
    testrun(!parse_uri_string_reference("//h:99999#f", 11, &uri));
    testrun(ov_uri_clear(&uri));

    testrun(parse_uri_string_reference("a/b?q#f", 7, &uri));
    testrun(NULL == uri.scheme);
    testrun(0 == strcmp(uri.path, "a/b"));
    testrun(0 == strcmp(uri.query, "?q"));
    testrun(0 == strcmp(uri.fragment, "#f"));
    testrun(ov_uri_clear(&uri));

    testrun(parse_uri_string_reference("#f?/", 4, &uri));
    testrun(NULL == uri.path);
    testrun(NULL == uri.query);
    testrun(0 == strcmp(uri.fragment, "#f?/"));
    testrun(ov_uri_clear(&uri));

    testrun(parse_uri_string_reference("?q", 2, &uri));
    testrun(0 == strcmp(uri.query, "?q"));
    testrun(NULL == uri.fragment);
    testrun(ov_uri_clear(&uri));

    // a rootless path which is no authority (see check_path_rootless)
    testrun(parse_uri_string_reference("s:a:b#f", 7, &uri));
    testrun(0 == strcmp(uri.scheme, "s"));
    testrun(0 == strcmp(uri.path, "a:b"));
    testrun(NULL == uri.host);
    testrun(0 == strcmp(uri.fragment, "#f"));
    testrun(ov_uri_clear(&uri));

    testrun(NULL == ov_uri_from_string(NULL, 3));
    testrun(NULL == ov_uri_from_string("a/b", 0));
    testrun(NULL == ov_uri_from_string("a b", 3));

    /* Writing: every part is checked, nothing is written of a URI with a
     * part which is none. */

    char scheme[] = "http";
    char bad_scheme[] = "1http";
    char user[] = "user";
    char bad_user[] = "us er";
    char host[] = "host";
    char bad_host[] = "ho st";
    char path[] = "/a/b";
    char bad_path[] = "/a b";
    char rootless[] = "a/b";
    char colon_path[] = "a:b/c";
    char query[] = "?q=1";
    char bad_query[] = "q=1";
    char bad_query_chars[] = "?q 1";
    char query_with_fragment[] = "?q#1";
    char fragment[] = "#f";
    char bad_fragment[] = "f";
    char bad_fragment_chars[] = "#f#g";

    testrun(0 == ov_uri_string_length(NULL));
    testrun(NULL == ov_uri_to_string(NULL));

    // nothing set: an empty string
    uri = (ov_uri){0};
    testrun(1 == ov_uri_string_length(&uri));
    char *out = ov_uri_to_string(&uri);
    testrun(out);
    testrun(0 == out[0]);
    free(out);

    uri = (ov_uri){.scheme = scheme,
                   .user = user,
                   .host = host,
                   .port = 65535,
                   .path = path,
                   .query = query,
                   .fragment = fragment};

    // "http:" "//" "user@" "host" ":65535" "/a/b" "?q=1" "#f" and 0
    testrun(5 + 2 + 5 + 4 + 6 + 4 + 4 + 2 + 1 == ov_uri_string_length(&uri));
    out = ov_uri_to_string(&uri);
    testrun(out);
    testrun(0 == strcmp(out, "http://user@host:65535/a/b?q=1#f"));
    free(out);

    // what was written is read as it was
    ov_uri *parsed =
        ov_uri_from_string("http://user@host:65535/a/b?q=1#f", 32);
    testrun(parsed);
    testrun(0 == strcmp(parsed->scheme, scheme));
    testrun(0 == strcmp(parsed->user, user));
    testrun(0 == strcmp(parsed->host, host));
    testrun(65535 == parsed->port);
    testrun(0 == strcmp(parsed->path, path));
    testrun(0 == strcmp(parsed->query, query));
    testrun(0 == strcmp(parsed->fragment, fragment));
    testrun(NULL == ov_uri_free(parsed));

    uri.scheme = bad_scheme;
    testrun(0 == ov_uri_string_length(&uri));
    testrun(NULL == ov_uri_to_string(&uri));
    uri.scheme = scheme;

    uri.user = bad_user;
    testrun(0 == ov_uri_string_length(&uri));
    testrun(NULL == ov_uri_to_string(&uri));
    uri.user = user;

    uri.host = bad_host;
    testrun(0 == ov_uri_string_length(&uri));
    testrun(NULL == ov_uri_to_string(&uri));
    uri.host = host;

    uri.port = 65536;
    testrun(0 == ov_uri_string_length(&uri));
    testrun(NULL == ov_uri_to_string(&uri));
    uri.port = 65535;

    uri.path = bad_path;
    testrun(0 == ov_uri_string_length(&uri));
    testrun(NULL == ov_uri_to_string(&uri));
    // behind an authority a path starts with "/"
    uri.path = rootless;
    testrun(0 == ov_uri_string_length(&uri));
    testrun(NULL == ov_uri_to_string(&uri));
    uri.path = path;

    uri.query = bad_query;
    testrun(0 == ov_uri_string_length(&uri));
    uri.query = bad_query_chars;
    testrun(0 == ov_uri_string_length(&uri));
    // the query ends with "#": something is left behind it
    uri.query = query_with_fragment;
    testrun(0 == ov_uri_string_length(&uri));
    testrun(NULL == ov_uri_to_string(&uri));
    uri.query = query;

    uri.fragment = bad_fragment;
    testrun(0 == ov_uri_string_length(&uri));
    uri.fragment = bad_fragment_chars;
    testrun(0 == ov_uri_string_length(&uri));
    testrun(NULL == ov_uri_to_string(&uri));
    uri.fragment = fragment;

    testrun(0 != ov_uri_string_length(&uri));

    /* Parts on their own. */

    uri = (ov_uri){.port = 80};
    out = ov_uri_to_string(&uri);
    testrun(out);
    testrun(0 == strcmp(out, "//:80"));
    free(out);

    uri = (ov_uri){.user = user};
    out = ov_uri_to_string(&uri);
    testrun(out);
    testrun(0 == strcmp(out, "//user@"));
    free(out);

    uri = (ov_uri){.host = host, .query = query};
    out = ov_uri_to_string(&uri);
    testrun(out);
    testrun(0 == strcmp(out, "//host?q=1"));
    free(out);

    uri = (ov_uri){.fragment = fragment};
    out = ov_uri_to_string(&uri);
    testrun(out);
    testrun(0 == strcmp(out, "#f"));
    free(out);

    // without scheme and authority: no ":" in the first segment
    uri = (ov_uri){.path = colon_path};
    testrun(0 == ov_uri_string_length(&uri));
    testrun(NULL == ov_uri_to_string(&uri));
    uri.scheme = scheme;
    out = ov_uri_to_string(&uri);
    testrun(out);
    testrun(0 == strcmp(out, "http:a:b/c"));
    free(out);

    uri = (ov_uri){.path = rootless};
    out = ov_uri_to_string(&uri);
    testrun(out);
    testrun(0 == strcmp(out, "a/b"));
    free(out);

    char empty[] = "";
    uri = (ov_uri){.scheme = scheme, .path = empty};
    out = ov_uri_to_string(&uri);
    testrun(out);
    testrun(0 == strcmp(out, "http:"));
    free(out);

    /* dot segments */

    char buffer[PATH_MAX] = {0};
    testrun(!ov_uri_path_remove_dot_segments(NULL, buffer));
    testrun(!ov_uri_path_remove_dot_segments("/a", NULL));
    buffer[0] = 'x';
    testrun(!ov_uri_path_remove_dot_segments("", buffer));
    testrun(0 == buffer[0]);
    testrun(ov_uri_path_remove_dot_segments("/a/./b//c/../d", buffer));
    testrun(0 == strcmp(buffer, "/a/b/d"));
    testrun(ov_uri_path_remove_dot_segments("a/b/../../c", buffer));
    testrun(0 == strcmp(buffer, "c"));
    // above the root
    buffer[0] = 'x';
    testrun(!ov_uri_path_remove_dot_segments("/a/../../b", buffer));
    testrun(0 == buffer[0]);
    testrun(!ov_uri_path_remove_dot_segments("../b", buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_rootless_is_no_authority(void) {

    /* RFC 3986: an authority only follows "//". A rootless path is not
     * read as one because it looks like one: "tel:123" has no host "123"
     * and is not written as "tel://123". The uris of sip, sips and
     * mailto are user@host[:port] without "//", they keep user, host and
     * port and are written without "//". */

    static const struct {
        const char *string;
        const char *path;
    } plain[] = {
        {"tel:123", "123"},
        {"tel:+1-816-555-1212", "+1-816-555-1212"},
        {"urn:isbn:123", "isbn:123"},
        {"urn:isbn", "isbn"},
        {"news:comp.infosystems.www.servers.unix",
         "comp.infosystems.www.servers.unix"},
        {"x:user@host:80", "user@host:80"},
        {"x:host/a/b", "host/a/b"},
    };

    for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++) {

        const char *string = plain[i].string;

        ov_uri *uri = ov_uri_from_string(string, strlen(string));
        testrun(uri);
        testrun(NULL == uri->host);
        testrun(NULL == uri->user);
        testrun(0 == uri->port);
        testrun(uri->path);
        testrun(0 == strcmp(uri->path, plain[i].path));

        char *out = ov_uri_to_string(uri);
        testrun(out);
        testrun(0 == strcmp(out, string));
        out = ov_data_pointer_free(out);
        uri = ov_uri_free(uri);

        testrun(ov_uri_string_is_valid(string, strlen(string)));
    }

    static const struct {
        const char *string;
        const char *user;
        const char *host;
        uint32_t port;
    } direct[] = {
        {"sip:alice@example.com:5060", "alice", "example.com", 5060},
        {"SIPS:alice@example.com", "alice", "example.com", 0},
        {"sip:example.com:5060", NULL, "example.com", 5060},
        {"sip:alice@[::1]:5060", "alice", "[::1]", 5060},
        {"mailto:John.Doe@example.com", "John.Doe", "example.com", 0},
    };

    for (size_t i = 0; i < sizeof(direct) / sizeof(direct[0]); i++) {

        const char *string = direct[i].string;

        ov_uri *uri = ov_uri_from_string(string, strlen(string));
        testrun(uri);
        testrun(uri->host);
        testrun(0 == strcmp(uri->host, direct[i].host));
        testrun(direct[i].port == uri->port);
        testrun(NULL == uri->path);

        if (direct[i].user) {
            testrun(uri->user);
            testrun(0 == strcmp(uri->user, direct[i].user));
        } else {
            testrun(NULL == uri->user);
        }

        char *out = ov_uri_to_string(uri);
        testrun(out);
        testrun(0 == strcmp(out, string));
        out = ov_data_pointer_free(out);
        uri = ov_uri_free(uri);

        testrun(ov_uri_string_is_valid(string, strlen(string)));
    }

    // validation and parsing agree: no IP literal within a plain path
    const char *string = "x:[::1]:80";
    testrun(!ov_uri_string_is_valid(string, strlen(string)));
    testrun(NULL == ov_uri_from_string(string, strlen(string)));

    // "//" stays what it is
    string = "sip://alice@example.com";
    ov_uri *uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strcmp(uri->host, "example.com"));
    uri = ov_uri_free(uri);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_sip_uri_parameters(void) {

    /* RFC 3261 19.1.1: sip:user@host:port;uri-parameters?headers. The
     * parameters are not part of the host ("h;transport=tcp"), and a
     * port in front of them keeps user and host. They are kept as the
     * path. */

    static const struct {
        const char *string;
        const char *user;
        const char *host;
        uint32_t port;
        const char *path;
        const char *query;
    } uris[] = {
        {"sip:a@h;transport=tcp", "a", "h", 0, ";transport=tcp", NULL},
        {"sip:a@h:5060;transport=udp", "a", "h", 5060, ";transport=udp", NULL},
        {"sips:h;lr", NULL, "h", 0, ";lr", NULL},
        {"sip:a@[::1]:5060;transport=tcp;lr", "a", "[::1]", 5060,
         ";transport=tcp;lr", NULL},
        {"sip:a@example.com;maddr=10.0.0.1;ttl=15?subject=x", "a",
         "example.com", 0, ";maddr=10.0.0.1;ttl=15", "?subject=x"},
        {"sip:a;p=1@h;lr", "a;p=1", "h", 0, ";lr", NULL},
        // RFC 3261 25.1 param-unreserved: "[" "]" "/" ":" "&" "+" "$"
        {"sip:h;maddr=[::1]", NULL, "h", 0, ";maddr=[::1]", NULL},
        {"sip:a@h:5060;maddr=[2001:db8::1];lr", "a", "h", 5060,
         ";maddr=[2001:db8::1];lr", NULL},
        {"sip:h;maddr=[::1]?subject=x", NULL, "h", 0, ";maddr=[::1]",
         "?subject=x"},
        {"sip:h;x=a:b", NULL, "h", 0, ";x=a:b", NULL},
        {"sip:h;x=[", NULL, "h", 0, ";x=[", NULL},
        {"sip:h;x=a/b&c+d$e", NULL, "h", 0, ";x=a/b&c+d$e", NULL},
        {"sip:h;x=%5b", NULL, "h", 0, ";x=%5b", NULL},
        {"sip:a@[::1];lr", "a", "[::1]", 0, ";lr", NULL},
        {"sip:a@[::1];maddr=[::2]", "a", "[::1]", 0, ";maddr=[::2]", NULL},
        {"sip:h;", NULL, "h", 0, ";", NULL},
    };

    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {

        const char *string = uris[i].string;

        testrun(ov_uri_string_is_valid(string, strlen(string)));

        ov_uri *uri = ov_uri_from_string(string, strlen(string));
        testrun(uri);
        testrun(uri->host);
        testrun(0 == strcmp(uri->host, uris[i].host));
        testrun(uris[i].port == uri->port);
        testrun(uri->path);
        testrun(0 == strcmp(uri->path, uris[i].path));

        if (uris[i].user) {
            testrun(uri->user);
            testrun(0 == strcmp(uri->user, uris[i].user));
        } else {
            testrun(NULL == uri->user);
        }

        if (uris[i].query) {
            testrun(uri->query);
            testrun(0 == strcmp(uri->query, uris[i].query));
        } else {
            testrun(NULL == uri->query);
        }

        char *out = ov_uri_to_string(uri);
        testrun(out);
        testrun(0 == strcmp(out, string));
        out = ov_data_pointer_free(out);
        uri = ov_uri_free(uri);
    }

    /* A sip uri has a host (RFC 3261 25.1: hostport). Without a valid one
     * it is invalid, not a rootless path with host NULL. */
    static const char *const no_host[] = {
        "sip:;lr",       "sip:a@;lr",  "sip::5060;lr", "sip:h:99999;lr",
        "sip:h:65536",   "sip:a@",     "sip:",         "sips:;lr",
        "sip:?subject=x", "sip:h:;lr", "sip:h:",       "sip:/h",
    };

    for (size_t i = 0; i < sizeof(no_host) / sizeof(no_host[0]); i++) {

        testrun(!ov_uri_string_is_valid(no_host[i], strlen(no_host[i])));
        testrun(NULL == ov_uri_from_string(no_host[i], strlen(no_host[i])));
    }

    // the biggest port, and a host of one byte
    static const char *const with_host[] = {"sip:h:65535;lr", "sip:h",
                                            "sips:h", "sip:a@h", "sip:h:1"};

    for (size_t i = 0; i < sizeof(with_host) / sizeof(with_host[0]); i++) {

        testrun(ov_uri_string_is_valid(with_host[i], strlen(with_host[i])));

        ov_uri *hosted = ov_uri_from_string(with_host[i], strlen(with_host[i]));
        testrun(hosted);
        testrun(hosted->host);
        testrun(0 == strcmp(hosted->host, "h"));

        char *written_host = ov_uri_to_string(hosted);
        testrun(written_host);
        testrun(0 == strcmp(written_host, with_host[i]));
        written_host = ov_data_pointer_free(written_host);
        hosted = ov_uri_free(hosted);
    }

    // one byte of host for mailto too, which has no parameters
    ov_uri *one = ov_uri_from_string("mailto:h", strlen("mailto:h"));
    testrun(one);
    testrun(one->host);
    testrun(0 == strcmp(one->host, "h"));
    testrun(NULL == one->path);
    one = ov_uri_free(one);

    /* "@" is no paramchar (RFC 3261 25.1), it ends the userinfo: the host
     * "h" with the parameters ";x=a@b" was written as "sip:h;x=a@b" and
     * read again as the user "h;x=a" at the host "b". */
    ov_uri at = {.scheme = "sip", .host = "h", .path = ";x=a@b"};
    testrun(0 == ov_uri_string_length(&at));
    testrun(NULL == ov_uri_to_string(&at));

    at.path = ";x=a%40b";
    char *escaped = ov_uri_to_string(&at);
    testrun(escaped);
    testrun(0 == strcmp(escaped, "sip:h;x=a%40b"));

    ov_uri *again = ov_uri_from_string(escaped, strlen(escaped));
    testrun(again);
    testrun(NULL == again->user);
    testrun(0 == strcmp(again->host, "h"));
    testrun(0 == strcmp(again->path, ";x=a%40b"));
    again = ov_uri_free(again);
    escaped = ov_data_pointer_free(escaped);

    const char *at_in_parameter = "sip:u@h;x=a@b";
    testrun(NULL ==
            ov_uri_from_string(at_in_parameter, strlen(at_in_parameter)));

    // the same with "//", which is not written again
    const char *slashes = "sip://u@h;lr";
    ov_uri *direct = ov_uri_from_string(slashes, strlen(slashes));
    testrun(direct);
    testrun(0 == strcmp(direct->host, "h"));
    testrun(0 == strcmp(direct->path, ";lr"));
    char *direct_out = ov_uri_to_string(direct);
    testrun(0 == strcmp(direct_out, "sip:u@h;lr"));
    direct_out = ov_data_pointer_free(direct_out);
    direct = ov_uri_free(direct);

    // the characters of parameters are checked, and "[" is one of them only
    static const char *const refused[] = {
        "sip:h;x=%5",  "sip:h;x=%zz",   "sip:h;x=a b",       "sip:h;x=<a>",
        "sip:h;x=\"a\"", "sip:[::1;lr",   "sip:;maddr=[::1]",  "sip:h/a[1]",
        "sip://;x",    "sip://;x//a",
        "http://h/a[1]", "http://h/;x=[::1]",
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {

        testrun(!ov_uri_string_is_valid(refused[i], strlen(refused[i])));
        testrun(NULL == ov_uri_from_string(refused[i], strlen(refused[i])));
    }

    // the string ends within the parameters: nothing behind it is read
    const char *part = "sip:h;maddr=[::1]";
    for (size_t len = strlen("sip:h;"); len <= strlen(part); len++) {

        ov_uri *cut = ov_uri_from_string(part, len);
        testrun(cut);
        testrun(0 == strcmp(cut->host, "h"));
        testrun(strlen(cut->path) == len - strlen("sip:h"));
        testrun(0 == strncmp(cut->path, part + strlen("sip:h"), len - strlen("sip:h")));
        cut = ov_uri_free(cut);
    }

    part = "sip:h;x=%5b";
    testrun(NULL == ov_uri_from_string(part, strlen(part) - 1));
    testrun(NULL == ov_uri_from_string(part, strlen(part) - 2));

    // an empty port is one of RFC 3986 3.2.3, not of a sip uri (see above)
    const char *empty_port = "http://h:/p";
    ov_uri *no_port = ov_uri_from_string(empty_port, strlen(empty_port));
    testrun(no_port);
    testrun(0 == strcmp(no_port->host, "h"));
    testrun(0 == no_port->port);
    testrun(0 == strcmp(no_port->path, "/p"));
    no_port = ov_uri_free(no_port);

    // of sip and sips only: elsewhere a ";" is part of the reg-name
    const char *string = "http://h;x=1/path";
    ov_uri *uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strcmp(uri->host, "h;x=1"));
    testrun(0 == strcmp(uri->path, "/path"));
    uri = ov_uri_free(uri);

    string = "mailto:a@h;x=1";
    uri = ov_uri_from_string(string, strlen(string));
    testrun(uri);
    testrun(0 == strcmp(uri->host, "h;x=1"));
    testrun(NULL == uri->path);
    uri = ov_uri_free(uri);

    // behind an authority of another scheme a path starts with "/"
    ov_uri written = {.scheme = "http", .host = "h", .path = ";x=1"};
    testrun(0 == ov_uri_string_length(&written));
    testrun(NULL == ov_uri_to_string(&written));

    written.scheme = "sip";
    testrun(0 != ov_uri_string_length(&written));

    char *out = ov_uri_to_string(&written);
    testrun(out);
    testrun(0 == strcmp(out, "sip:h;x=1"));
    out = ov_data_pointer_free(out);

    written.path = "x=1";
    testrun(0 == ov_uri_string_length(&written));

    written.path = ";maddr=[::1]";
    out = ov_uri_to_string(&written);
    testrun(out);
    testrun(0 == strcmp(out, "sip:h;maddr=[::1]"));
    out = ov_data_pointer_free(out);

    written.path = ";x=a b";
    testrun(0 == ov_uri_string_length(&written));

    // the brackets are for the parameters of sip and sips only
    written.scheme = "http";
    written.path = "/a[1]";
    testrun(0 == ov_uri_string_length(&written));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_uri_string_is_valid);
    testrun_test(test_ov_uri_from_string);
    testrun_test(test_ov_uri_to_string);

    testrun_test(test_ov_uri_string_is_absolute);
    testrun_test(test_ov_uri_string_is_reference);

    testrun_test(test_ov_uri_string_length);
    testrun_test(test_ov_uri_clear);
    testrun_test(test_ov_uri_free);

    testrun_test(test_ov_uri_path_remove_dot_segments);
    testrun_test(check_long_host);
    testrun_test(check_dot_segments);
    testrun_test(check_valid_uris);

    testrun_test(check_rootless_and_written_path);
    testrun_test(check_rootless_is_no_authority);
    testrun_test(check_reg_name_bounds);
    testrun_test(check_uri_rfc3986_regressions);
    testrun_test(check_uri_character_classes);
    testrun_test(check_uri_masks);
    testrun_test(check_uri_checks);
    testrun_test(check_uri_parse_and_write);
    testrun_test(check_sip_uri_parameters);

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
