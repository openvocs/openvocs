/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_stun_xor_mapped_address.h
        @author         Markus Toepfer

        @date           2018-10-19

        @ingroup        ov_stun

        @brief          Definition of RFC 5389 attribute "xor mapped address" 


         0                   1                   2                   3
         0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
        +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
        |0 0 0 0 0 0 0 0|    Family     |           Port                |
        +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
        |                                                               |
        |                 Address (32 bits or 128 bits)                 |
        |                                                               |
        +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+


        ------------------------------------------------------------------------
*/
#ifndef ov_stun_xor_mapped_address_h
#define ov_stun_xor_mapped_address_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define STUN_XOR_MAPPED_ADDRESS 0x0020 /**< STUN XOR-MAPPED-ADDRESS attribute type (RFC 5389). */

#include <inttypes.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <string.h>

#include "ov_stun_attribute.h"

/*
 *      ------------------------------------------------------------------------
 *
 *                              FRAME CHECKING
 *
 *      ------------------------------------------------------------------------
 */

/**
        Check is an attribute buffer may contain a mapped address.

        @param buffer           start of the attribute buffer
        @param length           length of the attribute buffer (at least)
*/
bool ov_stun_attribute_frame_is_xor_mapped_address(const uint8_t *buffer,
                                                   size_t length);

/*
 *      ------------------------------------------------------------------------
 *
 *                        SERIALIZATION / DESERIALIZATION
 *
 *      ------------------------------------------------------------------------
 */

/**
        Calculate the byte length for the full attribute frame (incl header)
*/
size_t ov_stun_xor_mapped_address_encoding_length(
    const struct sockaddr_storage *address);

/*----------------------------------------------------------------------------*/

/**
        Encode a sockaddr_storage as STUN attribute.

        @param buffer   start of the attribute frame
        @param length   length of the buffer
        @param head     pointer to header of the STUN frame
        @param next     (optional) pointer to next (after write)
        @param address  sockaddr_storage to encode.
        @returns true   if content of address is written to buffer
*/
bool ov_stun_xor_mapped_address_encode(uint8_t *buffer, size_t length,
                                       const uint8_t *head, uint8_t **next,
                                       const struct sockaddr_storage *address);

/*----------------------------------------------------------------------------*/

/**
        Decode a sockaddr_storage from a STUN attribute.

        @param buffer   start of the attribute frame
        @param length   length of the buffer: at least 12 octets for an IPv4,
                        24 for an IPv6 address (else false)
        @param head     pointer to header of the STUN frame
        @param address  pointer to sockaddr_storage to fill / create
*/
bool ov_stun_xor_mapped_address_decode(const uint8_t *buffer, size_t length,
                                       const uint8_t *head,
                                       struct sockaddr_storage **address);

/*----------------------------------------------------------------------------*/

/**
        The XOR address codec of XOR-MAPPED-ADDRESS (RFC 8489 14.2), which
        XOR-PEER-ADDRESS and XOR-RELAYED-ADDRESS (RFC 8656 18.3, 18.5) share:
        ov_stun_xor_mapped_address_encode with the attribute type given.
*/
bool ov_stun_xor_address_encode(uint8_t *buffer, size_t length,
                                const uint8_t *head, uint8_t **next,
                                const struct sockaddr_storage *sa,
                                uint16_t type);

/**
        As ov_stun_xor_mapped_address_decode, without the check of the type
        of the attribute: the caller checks it.
*/
bool ov_stun_xor_address_decode(const uint8_t *buffer, size_t length,
                                const uint8_t *head,
                                struct sockaddr_storage **address);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_stun_xor_mapped_address_h */
