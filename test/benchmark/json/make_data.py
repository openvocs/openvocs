#!/usr/bin/env python3
#
#       ------------------------------------------------------------------------
#
#       Copyright 2026 German Aerospace Center DLR e.V. (GSOC)
#
#       Licensed under the Apache License, Version 2.0 (the "License");
#       you may not use this file except in compliance with the License.
#       You may obtain a copy of the License at
#
#               http://www.apache.org/licenses/LICENSE-2.0
#
#       Unless required by applicable law or agreed to in writing, software
#       distributed under the License is distributed on an "AS IS" BASIS,
#       WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#       See the License for the specific language governing permissions and
#       limitations under the License.
#
#       This file is part of the openvocs project. http://openvocs.org
#
#
#       Writes the JSON files of the benchmark which are no files of others:
#
#       make_data.py DIRECTORY
#
#       ------------------------------------------------------------------------

import json
import os
import sys


def message():
    """A short message of a client, as the services get them"""
    return {
        "uuid": "5a3f7c0e-9b1d-4f57-8a3e-2d1c6b7e9f10",
        "event": "switch_loop_state",
        "version": 1,
        "channel": "1",
        "type": "unicast",
        "parameter": {
            "loop": "vocs_loop_1",
            "state": "send",
            "user": "user1",
            "role": "role1",
            "client": "c0a8b2d4-11f2-4c0e-9f2a-77d0a6f0e311",
        },
    }


def escapes():
    """Strings full of escapes, also as \\u"""
    return [
        {
            "line": i,
            "path": f"C:\\openvocs\\log\\{i}.txt",
            "text": f'first "line" {i}\n\tsecond line\twith tabs\n',
            "u": "M\u00fcnchen \u20ac \U0001f680",
        }
        for i in range(4000)
    ]


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: make_data.py DIRECTORY")

    for name, value in (("ov_message", message()), ("escapes", escapes())):
        path = os.path.join(sys.argv[1], name + ".json")
        with open(path, "w", encoding="ascii") as out:
            json.dump(value, out, separators=(",", ":"))


if __name__ == "__main__":
    main()
