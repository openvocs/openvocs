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
        @file           ov_sll_membio_testing.c
        @author         Markus Töpfer

        @date           2022-03-11


        ------------------------------------------------------------------------
*/

#include <openssl/bio.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    BIO *b = NULL;
    int len = 0;
    char *out = NULL;
    int retval = EXIT_FAILURE;

    b = BIO_new(BIO_s_mem());
    if (!b)
        goto error;

    if ((4 != BIO_write(b, "openssl", 4)) || (3 != BIO_printf(b, "%s", "zcp")))
        goto error;

    len = BIO_ctrl_pending(b);
    printf("len:%d\n", len);

    if (len < 1)
        goto error;

    /* The content was printed as string without terminator: read beyond
     * the buffer allocated. */
    out = (char *)OPENSSL_zalloc(len + 1);
    if (!out)
        goto error;

    len = BIO_read(b, out, len);
    if (len < 1)
        goto error;

    out[len] = 0;
    printf("out:%s\n", out);

    retval = EXIT_SUCCESS;

error:
    OPENSSL_free(out);
    BIO_free(b);
    return retval;
}
