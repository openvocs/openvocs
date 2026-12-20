/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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

#include <stdio.h>
#include <stdlib.h>

#include <ov_base/ov_utils.h>

int main(int argc, char const **argv) {

    UNUSED(argc);
    UNUSED(argv);

    /* Not by reading beyond an array, until it crashes: the compiler may do
     * anything then, it ran forever with clang -O2 */
    fprintf(stderr, "Aborting to create a core dump\n");
    abort();
}
