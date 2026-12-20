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
        @file           ov_vocs_db_changes_test.c
        @author         Markus Töpfer
        @date           2026-12-14

        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>

#include "ov_vocs_db_changes.c"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

/* ' instead of " */
static ov_value *json(const char *text) {

    char buffer[1000] = {0};
    snprintf(buffer, sizeof(buffer), "%s", text);
    for (char *c = buffer; *c; c++)
        if ('\'' == *c) *c = '"';

    ov_value *out = ov_value_json_decode(buffer);
    if (!out) abort();
    return out;
}

/* Number of changes which make now out of old, -1 if they do not */
static ssize_t check(const char *from, const char *to) {

    ov_value *old = json(from);
    ov_value *now = json(to);
    ov_value *changes = ov_vocs_db_changes_create(old, now);

    ssize_t count = -1;
    if (ov_vocs_db_changes_apply(old, changes) && ov_value_equals(old, now))
        count = (ssize_t)ov_value_array_count(changes);

    ov_value_free(old);
    ov_value_free(now);
    ov_value_free(changes);
    return count;
}

static bool changes_are(const char *from, const char *to, const char *expect) {

    ov_value *old = json(from);
    ov_value *now = json(to);
    ov_value *changes = ov_vocs_db_changes_create(old, now);
    ov_value *value = json(expect);
    bool ok = ov_value_equals(changes, value);
    ov_value_free(old);
    ov_value_free(now);
    ov_value_free(changes);
    ov_value_free(value);
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_create(void) {

    testrun(0 == check("{}", "{}"));
    testrun(0 == check("{'a':{'b':[1]}}", "{'a':{'b':[1]}}"));
    testrun(1 == check("{}", "{'a':{'b':{'c':1}}}"));
    testrun(1 == check("{'a':{'b':{'c':1}}}", "{}"));
    testrun(1 == check("{'a':{'b':{'c':1,'d':1}}}", "{'a':{'b':{'d':1}}}"));
    testrun(1 == check("{'a':[1,2]}", "{'a':[2]}"));
    testrun(1 == check("{'a':{'b':1}}", "{'a':1}"));
    testrun(1 == check("{'a':1}", "{'a':{}}"));
    testrun(3 == check("{'a':{'b':1,'c':2},'d':1}",
                       "{'a':{'b':2,'c':2,'e':1}}"));

    // null is a value, e.g. of the users of a role
    testrun(1 == check("{'a':{}}", "{'a':{'b':null}}"));
    testrun(1 == check("{'a':{'b':null}}", "{'a':{}}"));
    testrun(1 == check("{'a':{'b':null}}", "{'a':{'b':1}}"));
    testrun(0 == check("{'a':{'b':null}}", "{'a':{'b':null}}"));

    // what is within a new container, not the container as a whole
    testrun(2 == check("{'D':{'id':'D'}}",
                       "{'D':{'id':'D','loops':{'a':{'id':'a'},'b':{}}}}"));
    testrun(2 == check("{'D':{'roles':{'R':{}}}}",
                       "{'D':{'roles':{'R':{'users':{'a':null,'b':null}}}}}"));
    testrun(1 == check("{'D':{}}",
                       "{'D':{'projects':{'P':{'loops':{'a':{}}}}}}"));
    testrun(1 == check("{}", "{'D':{'users':{'a':{},'b':{}}}}"));
    // an id or data of the same name is none
    testrun(1 == check("{}", "{'users':{'a':{},'b':{}}}"));
    testrun(1 == check("{'D':{'loops':{}}}",
                       "{'D':{'loops':{'users':{'a':1,'b':1}}}}"));
    // gone as a whole: each of them
    testrun(changes_are("{'D':{'loops':{'a':{},'b':{}}}}", "{'D':{}}",
                        "[{'path':['D','loops','a']},"
                        "{'path':['D','loops','b']}]"));
    testrun(changes_are("{'D':{}}", "{'D':{'loops':{}}}", "[]"));

    ov_value *array = ov_value_array();
    ov_value *object = ov_value_object();
    testrun(!ov_vocs_db_changes_create(NULL, object));
    testrun(!ov_vocs_db_changes_create(object, array));
    ov_value_free(array);
    ov_value_free(object);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Two add the first loop of a project, and the first user of a role */
static int test_both_kept(void) {

    const char *before = "{'D':{'projects':{'P':{'id':'P'}},'roles':{'R':{}}}}";
    ov_value *base = json(before);
    ov_value *data = json(before);

    const char *after[] = {
        "{'D':{'projects':{'P':{'id':'P','loops':{'one':{}}}},"
        "'roles':{'R':{'users':{'a':null}}}}}",
        "{'D':{'projects':{'P':{'id':'P','loops':{'two':{}}}},"
        "'roles':{'R':{'users':{'b':null}}}}}"};

    for (size_t i = 0; i < 2; i++) {
        ov_value *now = json(after[i]);
        ov_value *changes = ov_vocs_db_changes_create(base, now);
        testrun(ov_vocs_db_changes_apply(data, changes));
        ov_value_free(changes);
        ov_value_free(now);
    }

    ov_value *expect = json("{'D':{'projects':{'P':{'id':'P','loops':{'one':{},"
                            "'two':{}}}},'roles':{'R':{'users':{'a':null,"
                            "'b':null}}}}}");
    testrun(ov_value_equals(expect, data));
    ov_value_free(expect);

    // a container is created for something to be added only
    ov_value *changes = json("[{'path':['D','users','u']},"
                             "{'path':['X','users','u'],'value':{}}]");
    testrun(ov_vocs_db_changes_apply(base, changes));
    testrun(!ov_value_pointer_get(base, "/D/users"));
    testrun(1 == ov_value_object_count(base));

    ov_value_free(changes);
    ov_value_free(base);
    ov_value_free(data);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_apply(void) {

    // something else was changed meanwhile, and "x" is gone
    ov_value *data = json("{'a':{'b':1,'other':2}}");
    ov_value *changes = json("[{'path':['a','b'],'value':3},"
                             "{'path':['x','y'],'value':1},"
                             "{'path':['a','b','c'],'value':1},"
                             "{'path':['a','none']},"
                             "{'path':['n'],'value':null}]");
    ov_value *expect = json("{'a':{'b':3,'other':2},'n':null}");

    testrun(ov_vocs_db_changes_apply(data, changes));
    testrun(ov_value_equals(expect, data));

    // once more: the same
    testrun(ov_vocs_db_changes_apply(data, changes));
    testrun(ov_value_equals(expect, data));

    testrun(!ov_vocs_db_changes_apply(NULL, changes));
    testrun(!ov_vocs_db_changes_apply(data, NULL));
    testrun(!ov_vocs_db_changes_apply(data, data));
    testrun(!ov_vocs_db_changes_apply(changes, changes));

    const char *invalid[] = {"[1]", "[{}]", "[{'path':[]}]", "[{'path':'a'}]",
                             "[{'path':[1]}]", "[{'path':['a',null]}]"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        ov_value *wrong = json(invalid[i]);
        testrun(!ov_vocs_db_changes_apply(data, wrong));
        ov_value_free(wrong);
    }

    testrun(ov_value_equals(expect, data));

    ov_value_free(data);
    ov_value_free(changes);
    ov_value_free(expect);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_add(void) {

    ov_value *list = ov_value_array();

    testrun(ov_vocs_db_changes_add(
        list, json("[{'path':['a','b'],'value':1},{'path':['a','c'],'value':1},"
                   "{'path':['ab'],'value':1}]")));
    testrun(3 == ov_value_array_count(list));

    // the same again
    testrun(ov_vocs_db_changes_add(list, json("[{'path':['a','b'],'value':2}]")));
    testrun(3 == ov_value_array_count(list));

    // below another one: both, in this order
    testrun(ov_vocs_db_changes_add(
        list, json("[{'path':['ab','x'],'value':1}]")));
    testrun(4 == ov_value_array_count(list));

    // all of "a"
    testrun(ov_vocs_db_changes_add(list, json("[{'path':['a']}]")));

    ov_value *expect = json("[{'path':['ab'],'value':1},"
                            "{'path':['ab','x'],'value':1},{'path':['a']}]");
    testrun(ov_value_equals(expect, list));
    ov_value_free(expect);

    // within a new domain which is not sent yet: a part of it
    testrun(ov_vocs_db_changes_add(
        list, json("[{'path':['N'],'value':{'id':'N'}}]")));
    testrun(ov_vocs_db_changes_add(
        list, json("[{'path':['N','users','u'],'value':{'id':'u'}},"
                   "{'path':['N','id']}]")));
    testrun(4 == ov_value_array_count(list));
    expect = json("{'path':['N'],'value':{'users':{'u':{'id':'u'}}}}");
    testrun(ov_value_equals(expect, ov_value_array_get(list, 3)));
    ov_value_free(expect);
    testrun(ov_vocs_db_changes_add(list, json("[{'path':['N']}]")));
    testrun(4 == ov_value_array_count(list));
    ov_value_free(ov_value_array_pop(list));

    testrun(!ov_vocs_db_changes_add(list, json("[{'path':[]}]")));
    testrun(!ov_vocs_db_changes_add(list, NULL));
    testrun(!ov_vocs_db_changes_add(NULL, json("[]")));
    testrun(3 == ov_value_array_count(list));

    ov_value_free(list);

    // many of them: each one was compared with each other
    list = ov_value_array();

    const clock_t start = clock();

    for (int k = 0; k < 2; k++) {

        ov_value *next = ov_value_array();

        for (int i = 0; i < 20000; i++) {
            char text[100] = {0};
            snprintf(text, sizeof(text),
                     "{'path':['D','users','u%i','name'],'value':%i}",
                     i + k * 10000, k);
            testrun(ov_value_array_push(next, json(text)));
        }

        testrun(ov_vocs_db_changes_add(list, next));
    }

    testrun(30000 == ov_value_array_count(list));
    testrun(5 * CLOCKS_PER_SEC > clock() - start);
    ov_value_free(list);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_users(void) {

    ov_value *old = json(
        "{'d':{'users':{'same':{'password':{'h':1}},'gone':{},'ldap':{}},"
        "'projects':{'p':{'users':{'other':{'password':{'h':1}},'moved':{}}}}},"
        "'e':{'users':{'domain':{}}}}");
    ov_value *now = json(
        "{'d':{'users':{'same':{'password':{'h':1},'name':'x'},'ldap':{},"
        "'moved':{},'new':{}},"
        "'projects':{'p':{'users':{'other':{'password':{'h':2}}}}}}}");
    ov_value *expect = json("['gone','other','moved','domain']");

    ov_value *users = ov_vocs_db_changes_users(old, now);
    testrun(ov_value_equals(expect, users));
    ov_value_free(users);

    users = ov_vocs_db_changes_users(now, now);
    testrun(users && (0 == ov_value_array_count(users)));
    ov_value_free(users);

    users = ov_vocs_db_changes_users(NULL, now);
    testrun(users && (0 == ov_value_array_count(users)));
    ov_value_free(users);

    ov_value_free(old);
    ov_value_free(now);
    ov_value_free(expect);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_create);
    testrun_test(test_both_kept);
    testrun_test(test_apply);
    testrun_test(test_add);
    testrun_test(test_users);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
