/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/
#include "../include/ov_id.h"
#include "../include/ov_random.h"
#include "../include/ov_utils.h"

#include <string.h>

/*----------------------------------------------------------------------------*/

bool ov_id_valid(char const *id) {

    if ((0 == id) || (0 == id[0])) {
        return false;
    } else {
        return 37 > strnlen(id, 37);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_id_clear(ov_id id) {

    if (0 != id) {
        memset(id, 0, sizeof(ov_id));
        return true;
    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_id_set(ov_id id, char const *str) {

    if ((0 == id) || (!ov_id_valid(str))) {
        return false;
    } else {
        // (str may be id itself)
        ov_id copy = {0};
        strncpy(copy, str, sizeof(ov_id) - 1);
        memcpy(id, copy, sizeof(ov_id));
        return true;
    }
}

/*----------------------------------------------------------------------------*/

char *ov_id_dup(char const *id) {

    if (!ov_id_valid(id)) {
        return 0;
    } else {
        return strndup(id, sizeof(ov_id));
    }
}

/*----------------------------------------------------------------------------*/

static char *add_dash_nocheck(char *wptr) {

    *wptr = '-';
    return wptr + 1;
}

/*----------------------------------------------------------------------------*/

static char *add_random_digits(char *wptr, size_t num_digits_to_add) {

    if (!wptr)
        return NULL;

    // ov_random_string creates terminal 0, thus we produce one more
    // and ignore it afterwards
    if (!ov_random_string(&wptr, num_digits_to_add + 1, "0123456789abcdef"))
        return NULL;
    return wptr + num_digits_to_add;
}

/*----------------------------------------------------------------------------*/

bool ov_id_fill_with_uuid(ov_id target) {

    if (ov_ptr_valid(target, "Cannot fill ID: No ID to write to")) {

        //  8       -  4 - 4  - 4  -      12
        // "cdfe55fb-2ade-44dd-8228-96554aaeaf6c"

        char *wptr = add_random_digits(target, 8);
        if (!wptr)
            return false;
        wptr = add_dash_nocheck(wptr);

        wptr = add_random_digits(wptr, 4);
        if (!wptr)
            return false;
        wptr = add_dash_nocheck(wptr);

        wptr = add_random_digits(wptr, 4);
        if (!wptr)
            return false;
        wptr = add_dash_nocheck(wptr);

        wptr = add_random_digits(wptr, 4);
        if (!wptr)
            return false;
        wptr = add_dash_nocheck(wptr);

        wptr = add_random_digits(wptr, 12);
        if (!wptr)
            return false;
        *wptr = 0;

        /* A UUID of random numbers is one of version 4 with the variant
         * of RFC 4122: these digits are not random. Without, a parser of
         * UUIDs may refuse the ID or read it as one of another kind. */
        target[14] = '4';

        switch (target[19]) {
        case '0': case '4': case '8': case 'c':
            target[19] = '8';
            break;
        case '1': case '5': case '9': case 'd':
            target[19] = '9';
            break;
        case '2': case '6': case 'a': case 'e':
            target[19] = 'a';
            break;
        default:
            target[19] = 'b';
            break;
        }

        return true;

    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_id_match(char const *restrict id1, char const *restrict id2) {

    /* IDs are session tokens as well: the time of the comparison does not
     * depend on the position of the first differing byte. Neither string is
     * read beyond its terminating zero. */

    // no id is none, whatever it is compared with
    if ((0 == id1) || (0 == id2) || (0 == id1[0]) || (0 == id2[0]))
        return false;

    unsigned char diff = 0;
    bool end1 = false;
    bool end2 = false;

    for (size_t i = 0; i < sizeof(ov_id); ++i) {

        unsigned char c1 = end1 ? 0 : (unsigned char)id1[i];
        unsigned char c2 = end2 ? 0 : (unsigned char)id2[i];

        diff |= (unsigned char)(c1 ^ c2);

        end1 = end1 || (0 == c1);
        end2 = end2 || (0 == c2);

        if (end1 && end2)
            break;
    }

    // longer than an ID (no zero within sizeof(ov_id)): no ID
    return (0 == diff) && end1 && end2;
}

/*----------------------------------------------------------------------------*/

bool ov_id_array_reset(ov_id ids[], size_t capacity) {

    if (!ov_ptr_valid(ids, "Cannot reset ID array: No array")) {

        return false;

    } else {

        for (size_t i = 0; i < capacity; ++i) {
            ov_id_clear(ids[i]);
        }

        return true;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_id_array_add(ov_id ids[], size_t capacity, char const *id) {

    if ((!ov_ptr_valid(ids, "Cannot add ID to array: No array")) ||
        (!ov_ptr_valid(id, "Cannot add ID to array: No ID"))) {

        return false;

    } else {

        for (size_t i = 0; i < capacity; ++i) {
            if (ov_id_match(ids[i], id))
                return true;
        }

        for (size_t i = 0; i < capacity; ++i) {
            if (!ov_id_valid(ids[i])) {
                return ov_id_set(ids[i], id);
            }
        }

        return false;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_id_array_del(ov_id ids[], size_t capacity, char const *id) {

    if ((!ov_ptr_valid(ids, "Cannot add ID to array: No array")) ||
        (!ov_ptr_valid(id, "Cannot add ID to array: No ID"))) {

        return false;

    } else {

        /* The empty ID is the one of each unused slot, which matched:
         * no ID is not within the array. */
        if (!ov_id_valid(id))
            return true;

        for (size_t i = 0; i < capacity; ++i) {
            if (ov_id_match(ids[i], id)) {
                return ov_id_clear(ids[i]);
            }
        }

        return true;
    }
}

/*----------------------------------------------------------------------------*/

ssize_t ov_id_array_get_index(ov_id const *ids, size_t capacity,
                              char const *id) {

    if ((!ov_ptr_valid(ids, "Cannot add ID to array: No array")) ||
        (!ov_ptr_valid(id, "Cannot add ID to array: No ID"))) {

        return -1;

    } else {

        // see ov_id_array_del
        if (!ov_id_valid(id))
            return -1;

        for (size_t i = 0; i < capacity; ++i) {
            if (ov_id_match(ids[i], id)) {
                return (ssize_t)i;
            }
        }

        return -1;
    }
}

/*----------------------------------------------------------------------------*/

ssize_t ov_id_array_next(ov_id const *ids, size_t capacity,
                         ssize_t last_index) {

    if (-1 > last_index) {
        last_index = -1;
    }

    if (!ov_ptr_valid(ids, "Cannot iterate over ID array - no array")) {
        return -1;
    } else {

        for (size_t i = (size_t)(1 + last_index); i < capacity; ++i) {

            if (ov_id_valid(ids[i])) {
                return (ssize_t)i;
            }
        }

        return -1;
    }
}

/*----------------------------------------------------------------------------*/
