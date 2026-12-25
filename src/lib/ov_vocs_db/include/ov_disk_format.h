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
        @file           ov_disk_format.h
        @author         Markus Töpfer
        @date           2026-12-22

        Version of the format of the files within a directory, for the DB, the
        configurations of the daemons and the sessions. The keys of these files
        are ids, there is no room for a version within: it is in a file "format"
        next to them:

            { "format" : 1, "minor" : 0, "written_by" : "x.y.z" }

        No file        format 1, whatever versions before 4.8.0 wrote.

        "format"       changed if an older version misunderstands the files.
                       They are not read, and not written either, by a version
                       which knows an older one only.

        "minor"        changed if something was added which older versions
                       ignore. They read and write the files, what was added
                       may be lost.

        The file is written once, before the first of the files is, and again
        only with a newer version of the format. It is no reason to fail if it
        cannot be written. It is valid for each of the files of the directory
        (not for the directories below which have one of their own).

        Versions before 4.8.0 ignore it.

        A file which was not usable is kept beside the new one, see
        ov_disk_keep_aside().

        Also the limits of these files: the same for the ones written and the
        ones read, a file which is not read again must not be written.

        ------------------------------------------------------------------------
*/
#ifndef ov_disk_format_h
#define ov_disk_format_h

#include <ov_value/ov_value.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Name of the file. */
#define OV_DISK_FORMAT_FILE "format"
/** The format this version writes, the newest one it reads. */
#define OV_DISK_FORMAT 1
/** The minor version of it. */
#define OV_DISK_FORMAT_MINOR 0

/** A file kept aside has its name, this, and the seconds since 1970. */
#define OV_DISK_DAMAGED_SUFFIX ".damaged-"
/** Copies of one file kept at most, the oldest are removed. */
#define OV_DISK_DAMAGED_MAX 8

/**
    Whether the files of a directory may be read and written by this version.

    @param dir   directory. One which does not exist has no format
    @param what  what is within, for the log, e.g. "DB"
    @returns false (logged as error) if the format is a newer one than
    OV_DISK_FORMAT, if there is a file "format" which cannot be read, or is
    none, or if the directory cannot be opened
*/
bool ov_disk_format_check(const char *dir, const char *what);

/** ov_disk_format_check() for a directory which is open already.
 *
 * @param dfd   the directory
 * @param dir   its name, for the log
 * @param what  what is within, for the log
 * @returns as ov_disk_format_check(). If false, errno tells why the file
 * "format" could not be read, which may be over soon (no descriptor left, for
 * example). It is 0 if the file was read, and the format is refused */
bool ov_disk_format_check_at(int dfd, const char *dir, const char *what);

/**
    Write the file "format" if there is none, or one of an older format.
    To be called before the files are written, after ov_disk_format_check().
    Failures are logged only.

    @param dir   directory, which exists
*/
void ov_disk_format_write(const char *dir);

/** ov_disk_format_write() for a directory which is open already.
 *
 * @param dfd   the directory
 * @param dir   its name, for the log */
void ov_disk_format_write_at(int dfd, const char *dir);

/** Largest JSON file read and written: what the parser takes at most. */
#define OV_DISK_JSON_MAX_BYTES (256ULL * 1024ULL * 1024ULL)
/** Values (without the keys) in it at most. */
#define OV_DISK_JSON_MAX_NODES 10000000ULL
/** Longest string in it. */
#define OV_DISK_JSON_MAX_STRING (64ULL * 1024ULL * 1024ULL)

/** Limits to parse a file which was written by openvocs. The ones for input of
 * others (ov_value_config_default) are less than what is written. */
ov_value_config ov_disk_json_limits(void);

/**
    Whether a value is read again (ov_disk_json_limits) once it is written.

    @param value value to write
    @param bytes length of it as JSON, with whatever is written after it
*/
bool ov_disk_json_fits(const ov_value *value, size_t bytes);

/**
    Rename a file which is not usable, so that the next one written does not
    replace it. No earlier copy is replaced, OV_DISK_DAMAGED_MAX are kept.

    @param dfd   directory of the file
    @param name  name of the file within
    @param out   set to the new name
    @param size  size of out
    @returns false if the file could not be renamed
*/
bool ov_disk_keep_aside(int dfd, const char *name, char *out, size_t size);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_disk_format_h */
