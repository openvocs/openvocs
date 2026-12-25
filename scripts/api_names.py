#!/usr/bin/env python3
#
#       ------------------------------------------------------------------------
#
#       Copyright (c) 2026 Spacecomms GmbH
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
#       This file is part of the openvocs project. https://openvocs.org
#
#       ------------------------------------------------------------------------
#       What the public headers give to who compiles with them and nm does not
#       see. One per line, for the baseline of the ABI (scripts/check_abi.sh):
#
#           scripts/api_names.py build/include
#
#               define NAME VALUE       a macro
#               inline NAME HEADER HASH a function with its body in the header:
#                                       it is compiled into the modules. The hash
#                                       is of its text, from its type to the last
#                                       brace, without comments and whitespace
#               function NAME HEADER    a function which is declared
#               variable NAME HEADER    an extern variable
#               enum NAME VALUE         a value of an enum, counted as the
#                                       compiler does ("A+1": the one after A,
#                                       whose value is a macro)
#               struct NAME, union NAME a type which is defined
#               enumtype NAME
#               typedef NAME
#               header DIRECTORY/NAME   the header itself: a module which includes one
#                                       which was renamed does not compile
#               header DIRECTORY/NAME includes <FILE>
#
#       Macros, enums, functions, variables and includes within an #if have the
#       condition at the end of the line (" #if defined(X) && ..."), as it is
#       written: no compiler is asked, it is the same on each platform. The guard
#       of a header is none, nor is what ends before the line (the #if of the
#       GCC visibility).
#
#       For the layout of these types, which abidw takes from debug information
#       (and there only of types a function of a library uses):
#
#           scripts/api_names.py --probe DIRECTORY build/include
#               writes a C source for each directory of headers, with a
#               function for each type
#           scripts/api_names.py --verify FILE.abi build/include
#               fails if one of the types is not in FILE.abi
#           scripts/api_names.py --members OLD.abi NEW.abi
#               fails if a member of a struct or union is gone (as one which
#               was renamed), or a union has one more. abidiff takes both for
#               harmless, as the layout is the same. (Not "reserved": it may
#               be used up)
#           scripts/api_names.py --nested ALLOWED OLD.abi NEW.abi
#               prints the structs whose callbacks (a struct without a name within
#               it) used room of their own "reserved", and which changed nowhere
#               else. ALLOWED has the lines "nested STRUCT MEMBER", and "room
#               STRUCT" if its own "reserved" may be used as well
#           scripts/api_names.py --headers DIRECTORY build/include
#               links the public headers, and no others, to DIRECTORY
#           scripts/api_names.py --library-only build/include
#               the structs whose comment has "Allocated by the library only":
#               a later patch may append members to them
#
#       Headers which are for tests only are no part of this, as they are not
#       installed (makefile_lib.mk, whose list this is).
#
#       Read from the text of the headers: names a macro makes are not seen.
#
#       ------------------------------------------------------------------------

import bisect
import hashlib
import os
import re
import sys
import xml.etree.ElementTree as ET

STRING = r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\''
COMMENT = re.compile(STRING + r"|/\*.*?\*/|//[^\n]*", re.S)
DIRECTIVE = re.compile(r"^[ \t]*#[ \t]*(\w+)[ \t]*(.*)$", re.M)
TOKEN = re.compile(STRING + r"|\w+|->|\+\+|--|<<=|>>=|<<|>>|&&|\|\||##|\.\.\.|"
                   r"[-+*/%&|^!=<>]=|\S")
EXTERN_C = re.compile(r'\bextern\s*"C"\s*\{')
DEFINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(\w+)(.*)$", re.M)
ENUM = re.compile(r"\benum\b[^;{}()]*\{([^{}]*)\}")
ATTRIBUTE = re.compile(r"__attribute__\s*\(\((?:[^()]|\([^()]*\))*\)\)")
TAG = re.compile(r"\b(struct|union|enum)\s+(\w+)\s*\{")
NUMBERS = re.compile(r"(?:\s|0[xX][0-9a-fA-F]+|0|[1-9][0-9]*|<<|>>|[-+*~|&^()])+")

TEST_HEADER = re.compile(
    r"testrun\.h|.*_test_interface\.h|ov_test_.*\.h|ov_mc_test_common\.h|"
    r"ov_vocs_test_db\.h")
# of the tests, and of the tool ov_source: in no package
OTHER_DIRECTORIES = ("ov_test", "ov_source_file")


def headers_of(root):
    """(directory, name) of the public headers, the directory below root"""
    for directory, _, files in os.walk(root, followlinks=True):
        below = os.path.relpath(directory, root)
        if below.split(os.sep)[0] in OTHER_DIRECTORIES:
            continue
        for name in sorted(files):
            if name.endswith(".h") and not TEST_HEADER.fullmatch(name):
                yield "" if below == "." else below, name


def text_of(root, directory, name):
    with open(os.path.join(root, directory, name), encoding="utf-8",
              errors="replace") as file:
        text = file.read()
    return COMMENT.sub(
        lambda m: m.group(0) if m.group(0)[0] in "\"'" else " ",
        text.replace("\\\n", " "))


def without_macros(text):
    """... and attributes, blanks instead: each offset stays"""
    for pattern in (re.compile(r"^[ \t]*#.*$", re.M), EXTERN_C, ATTRIBUTE):
        text = pattern.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)
    return text


def tokens(text):
    """The text as it is compared: whatever its whitespace is"""
    text = " ".join(TOKEN.findall(text))
    return re.sub(r"\bdefined \(", "defined(",
                  text.replace("( ", "(").replace(" )", ")"))


class Conditions:
    """Within which #if is an offset of the text?"""

    def __init__(self, text):
        found = list(DIRECTIVE.finditer(text))
        self.offsets, self.conditions = [0], [""]
        # for each #if which is open: what holds now, and its conditions so far
        stack = []
        for i, match in enumerate(found):
            word, rest = match.group(1), tokens(match.group(2))
            own = {"ifdef": "defined(%s)", "elifdef": "defined(%s)",
                   "ifndef": "!defined(%s)",
                   "elifndef": "!defined(%s)"}.get(word, "%s") % rest
            if word in ("if", "ifdef", "ifndef"):
                after = found[i + 1] if i + 1 < len(found) else None
                guard = (word == "ifndef" and rest.lower().endswith("_h") and
                         after and after.group(1) == "define" and
                         after.group(2).split()[:1] == [rest])
                stack.append(("" if guard else own, [own]))
            elif word in ("elif", "elifdef", "elifndef", "else", "endif"):
                if not stack:
                    raise SystemExit("api_names.py: #%s without #if" % word)
                before = stack.pop()[1]
                if word != "endif":
                    holds = ["!(%s)" % c for c in before]
                    if word != "else":
                        holds.append("(%s)" % own)
                    stack.append((" && ".join(holds), before + [own]))
            else:
                continue
            self.offsets.append(match.start())
            holding = [holds for holds, _ in stack if holds]
            self.conditions.append(holding[0] if len(holding) == 1 else
                                   " && ".join("(%s)" % h for h in holding))
        if stack:
            raise SystemExit("api_names.py: #if without #endif")

    def at(self, offset):
        """The end of the line of an entry"""
        condition = self.conditions[bisect.bisect(self.offsets, offset) - 1]
        return " #if " + condition if condition else ""


def values(body):
    """(name, value) of the entries of an enum"""
    known = {}
    base, offset = "", -1
    # (a comma within parentheses is one of a macro)
    for entry in re.split(r",(?![^()]*\))", body):
        match = re.match(r"\s*(\w+)\s*(?:=(.*))?$", entry, re.S)
        if not match:
            continue
        name, text = match.groups()
        offset += 1
        if text is not None:
            text = " ".join(text.split())
            number = re.sub(r"[A-Za-z_]\w*",
                            lambda m: str(known.get(m.group(0), m.group(0))),
                            re.sub(r"\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]+\b",
                                   r"\1", text))
            base, offset = text, 0
            if NUMBERS.fullmatch(number):
                try:
                    base, offset = "", int(eval(number, {"__builtins__": {}}))
                except (SyntaxError, TypeError, ValueError):
                    pass
        if base:
            yield name, base + ("+%i" % offset if offset else "")
        else:
            known[name] = "(%i)" % offset
            yield name, str(offset)


def declarations(text):
    """(start, end, start of the body or None) of what is declared outside of
    any brace: up to its semicolon, or to the last brace of a function"""
    plain = without_macros(re.sub(STRING, lambda m: '"' + " " * (
        len(m.group(0)) - 2) + '"', EXTERN_C.sub(
            lambda m: " " * len(m.group(0)), text)))
    # (a brace may be opened in each branch of an #if, and closed once)
    branches = {m.start(): m.group(1) for m in DIRECTIVE.finditer(text)}
    depth, depths, start, body = 0, [], None, None
    for i, c in enumerate(plain):
        word = branches.get(i, "")
        if word.startswith("if"):
            depths.append(depth)
        elif word.startswith("el") and depths:
            depth = depths[-1]
        elif word == "endif" and depths:
            depths.pop()
        if c.isspace():
            continue
        if start is None:
            # (the brace which ends extern "C")
            if c in "};":
                continue
            start = i
        if c == "{":
            if depth == 0 and body is None:
                body = i
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0 and function_name(plain[start:body]):
                yield start, i + 1, body
                start, body = None, None
        elif c == ";" and depth == 0:
            yield start, i + 1, body
            start, body = None, None
    if start is not None:
        raise SystemExit("api_names.py: not understood: " +
                         " ".join(text[start:start + 200].split()))


def function_name(head):
    """of a declaration without its body, None if it is none of a function"""
    if re.match(r"\s*typedef\b", head) or "=" in head:
        return None
    for match in re.finditer(r"(\w*)\s*\(", head):
        # (one which returns a pointer to a function; a pointer itself is none)
        pointer = re.match(r"\s*\*+\s*(\w+)\s*(\W)", head[match.end():])
        if pointer:
            return pointer.group(1) if pointer.group(2) == "(" else None
        # (what is before is its type: a macro may stand alone)
        if match.group(1) and head[:match.start()].strip() and \
                not re.fullmatch(r"[A-Z0-9_]+", match.group(1)):
            return match.group(1)
    return None


def text_hash(text):
    """of code, whatever its comments (which are gone) and whitespace are"""
    # (the end of the line belongs to a directive)
    lines = ["\n%s\n" % tokens(line) if line.lstrip().startswith("#")
             else line for line in text.split("\n")]
    parts, code = [], []
    for line in lines + ["\n"]:
        if line.startswith("\n"):
            parts += [tokens(" ".join(code)), line.strip()]
            code = []
        else:
            code.append(line)
    return hashlib.sha256("\n".join(p for p in parts if p).encode()
                          ).hexdigest()[:16]


def functions(text, header):
    """The functions and extern variables: (kind, name, rest)"""
    conditions = Conditions(text)
    plain = without_macros(text)
    for start, end, body in declarations(text):
        head = plain[start:end if body is None else body]
        name = function_name(head)
        if name and body is not None:
            yield ("inline", name, "%s %s%s" % (
                header, text_hash(text[start:end]), conditions.at(start)))
        elif name:
            yield "function", name, header + conditions.at(start)
        elif re.match(r"extern\b", head) and body is None:
            name = re.search(r"\(\s*\*+\s*(\w+)", head) or re.search(
                r"(\w+)\s*(?:\[[^\]]*\]\s*)*;$", head)
            if not name:
                raise SystemExit("api_names.py: not understood: " + head)
            yield "variable", name.group(1), header + conditions.at(start)


def names(text, header):
    conditions = Conditions(text)
    yield "header", header, ""
    for match in DIRECTIVE.finditer(text):
        if match.group(1) == "include":
            yield ("header", header, "includes " + " ".join(
                match.group(2).split()) + conditions.at(match.start()))
    for match in DEFINE.finditer(text):
        name, value = match.groups()
        value = " ".join(value.split())
        # (the guard of a header)
        if value or not name.lower().endswith("_h"):
            yield ("define", name,
                   (value + conditions.at(match.start())).strip())
    for match in ENUM.finditer(without_macros(text)):
        for name, value in values(match.group(1)):
            yield "enum", name, value + conditions.at(match.start())
    yield from functions(text, header)


def without_bodies(text):
    out, depth = [], 0
    for c in text:
        if c == "}":
            depth = max(0, depth - 1)
        if depth == 0:
            out.append(c)
        if c == "{":
            depth += 1
    return "".join(out)


def types(text):
    """(kind, name) of the types a header defines"""
    text = without_macros(text)
    for kind, name in TAG.findall(text):
        yield "enumtype" if kind == "enum" else kind, name
    for statement in without_bodies(text).split(";"):
        # (what is before: the body of an inline function)
        match = re.search(r"\btypedef\b(.*)$", statement, re.S)
        if not match:
            continue
        declaration = match.group(1)
        name = re.search(r"\(\s*\*+\s*(\w+)", declaration)
        if not name:
            name = re.search(r"(\w+)\s*(?:\[[^\]]*\]\s*)*(?:\(.*)?$",
                             declaration, re.S)
        if not name:
            raise SystemExit("api_names.py: not understood: typedef" +
                             declaration)
        yield "typedef", name.group(1)


def write_probe(root, out):
    """One source for each directory: headers of two libraries may not go
    together"""
    done = set()
    sources = {}
    for directory, name in headers_of(root):
        source = sources.setdefault(directory, ([], []))
        source[0].append('#include "%s"\n' % os.path.join(directory, name))
        for kind, which in types(text_of(root, directory, name)):
            if (kind, which) not in done:
                done.add((kind, which))
                source[1].append("void ov_abi_%s_%s(%s%s *p) { (void)p; }\n" % (
                    kind, which, {"typedef": "", "enumtype": "enum "}.get(
                        kind, kind + " "), which))
    for number, directory in enumerate(sorted(sources)):
        includes, functions = sources[directory]
        with open(os.path.join(out, "probe%i.c" % number), "w",
                  encoding="utf-8") as file:
            file.write("".join(includes) + "\n"
                       "#pragma GCC visibility push(default)\n" +
                       "".join(functions) +
                       "#pragma GCC visibility pop\n")


def verify(root, abi):
    """Is each type there, with its members?"""
    there = {}
    for e in ET.parse(abi).getroot().iter():
        kind = {"class-decl": "struct", "union-decl": "union",
                "enum-decl": "enumtype", "typedef-decl": "typedef"}.get(e.tag)
        if kind and e.get("is-declaration-only") != "yes":
            there.setdefault(kind, set()).add(e.get("name"))
    missing = sorted({(kind, which) for directory, name in headers_of(root)
                      for kind, which in types(text_of(root, directory, name))
                      if which not in there.get(kind, ())})
    for kind, which in missing:
        print("[ABI    ] ERROR: %s %s of a public header is not in %s" %
              (kind, which, os.path.basename(abi)), file=sys.stderr)
    return 1 if missing else 0


UNION = "union:"


def members(abi):
    """{(kind, name): names of its members, with those of the structs and
    unions without a name in it ("socket.host")}"""
    tags = {"class-decl": "struct", "union-decl": "union"}
    elements = list(ET.parse(abi).getroot().iter())
    by_id = {e.get("id"): e for e in elements
             if e.tag in tags or e.tag == "array-type-def"}

    def anonymous(e):
        return (e.get("is-anonymous") == "yes" or
                e.get("name", "").startswith("__anonymous_"))

    # (a member of a union without a name within a struct has UNION before its
    # name: one more is found as for a union with a name)
    def walk(e, before, seen):
        for member in e.findall("data-member/var-decl"):
            name = before + member.get("name", "")
            if member.get("name"):
                yield name
                if e.tag == "union-decl" and len(seen) > 1:
                    yield UNION + name
            inner = by_id.get(member.get("type-id"))
            while inner is not None and inner.tag == "array-type-def":
                inner = by_id.get(inner.get("type-id"))
            if inner is not None and anonymous(inner) and inner not in seen:
                yield from walk(inner, name + "." if member.get("name")
                                else before, seen + [inner])

    found = {}

    def add(kind, name, e):
        if e.get("is-declaration-only") != "yes":
            found.setdefault((kind, name), set()).update(walk(e, "", [e]))

    for e in elements:
        if e.tag in tags and not anonymous(e):
            add(tags[e.tag], e.get("name"), e)
        elif e.tag == "typedef-decl":
            named = by_id.get(e.get("type-id"))
            if named is not None and named.tag in tags and anonymous(named):
                add(tags[named.tag], e.get("name"), named)
    return found


def compare_members(old, new):
    before, now = members(old), members(new)
    # (a library may have none at all, --verify tells which types are missing)
    if before and not now:
        print("[ABI    ] ERROR: no struct in %s" % new, file=sys.stderr)
        return 1
    failed = 0
    for key in sorted(before):
        # (one which is gone is told by the names)
        if key not in now:
            continue
        for name in sorted(before[key] - now[key]):
            if name.startswith(UNION):
                continue
            if not name.split(".")[-1].startswith("reserved"):
                print("[ABI    ] FAIL: %s %s: the member %s is gone or has "
                      "another name" % (key + (name,)), file=sys.stderr)
                failed = 1
        for name in sorted(now[key] - before[key]):
            if key[0] == "union" and not name.startswith(UNION):
                print("[ABI    ] FAIL: union %s: the member %s was added" %
                      (key[1], name), file=sys.stderr)
                failed = 1
            # (not one of a union which is new as a whole, in place of
            # "reserved")
            elif name.startswith(UNION) and key[0] == "struct" and any(
                    old.startswith(UNION) and old.rpartition(".")[0] ==
                    name.rpartition(".")[0] for old in before[key]):
                print("[ABI    ] FAIL: struct %s: the member %s was added to "
                      "a union" % (key[1], name[len(UNION):]), file=sys.stderr)
                failed = 1
    return failed


def layouts(abi):
    """{name: (size, members)} of the structs, a member is (offset, name, type).
    A type with a name is its name, any other one what it consists of: for a
    struct a pair as here"""
    by_id = {e.get("id"): e for e in ET.parse(abi).getroot().iter()
             if e.get("id")}

    def layout(e):
        return e.get("size-in-bits"), tuple(
            (int(m.get("layout-offset-in-bits", "0")),
             m.find("var-decl").get("name", ""),
             type_of(m.find("var-decl").get("type-id")))
            for m in e.findall("data-member") if m.find("var-decl") is not None)

    def type_of(which):
        e = by_id.get(which)
        if e is None:
            return str(which)
        if e.tag in ("class-decl", "union-decl") and (
                e.get("is-anonymous") == "yes" or
                e.get("name", "").startswith("__anonymous_")):
            return e.tag, layout(e)
        if e.tag in ("class-decl", "union-decl", "enum-decl", "typedef-decl",
                     "type-decl"):
            return e.tag, e.get("name")
        return ((e.tag, e.get("const"), e.get("volatile"), e.get("size-in-bits"),
                 type_of(e.get("type-id")) if e.get("type-id") else None) +
                tuple((p.tag, p.get("is-variadic"), type_of(p.get("type-id"))
                       if p.get("type-id") else None)
                      for p in e if p.tag in ("parameter", "return")) +
                tuple((p.tag, p.get("length"))
                      for p in e if p.tag == "subrange"))

    found = {}
    for e in by_id.values():
        if e.tag == "typedef-decl":
            named = by_id.get(e.get("type-id"))
            if named is not None and named.tag == "class-decl" and \
                    named.get("is-declaration-only") != "yes":
                found[e.get("name")] = layout(named)
        elif e.tag == "class-decl" and e.get("is-declaration-only") != "yes":
            found.setdefault(e.get("name"), layout(e))
    return found


def used_room(old, new):
    """Has the struct its size, and its members up to the last one, which was
    "reserved"? (Whatever is new is in its place then)"""
    if old == new:
        return True
    if old[0] != new[0] or not old[1] or old[1][-1][1] != "reserved":
        return False
    return old[1][:-1] == tuple(m for m in new[1] if m[0] < old[1][-1][0])


def print_nested(allowed, old, new):
    entries, rooms = {}, set()
    with open(allowed, encoding="utf-8") as file:
        for line in file.read().splitlines():
            kind, _, rest = line.partition(" ")
            if kind == "nested":
                entries.setdefault(rest.split()[0], set()).add(rest.split()[1])
            elif kind == "room":
                rooms.add(rest)
    before, now = layouts(old), layouts(new)
    failed = 0
    for name in sorted(entries):
        # (not each library has it)
        if name not in before or name not in now:
            continue
        size, there = now[name]
        former = {m[1]: m for m in before[name][1]}
        restored = []
        for member in there:
            was = former.get(member[1], member)
            if member[1] in entries[name] and member[0] == was[0] and \
                    member[2][0] == was[2][0] == "class-decl" and \
                    isinstance(was[2][1], tuple) and \
                    isinstance(member[2][1], tuple) and \
                    used_room(was[2][1], member[2][1]):
                member = was
            restored.append(member)
        rest = (size, tuple(restored))
        if rest == before[name] or (name in rooms and
                                    used_room(before[name], rest)):
            print(name)
        else:
            print("[ABI    ] FAIL: struct %s: more than the reserved room of %s "
                  "changed" % (name, ", ".join(sorted(entries[name]))),
                  file=sys.stderr)
            failed = 1
    return failed


def link_headers(root, out):
    for directory, name in headers_of(root):
        os.makedirs(os.path.join(out, directory), exist_ok=True)
        os.symlink(os.path.realpath(os.path.join(root, directory, name)),
                   os.path.join(out, directory, name))


STRUCT = re.compile(r"\}\s*(\w+)\s*;|\bstruct\s+(\w+)\s*\{")


def library_only(text):
    """The structs whose comment, before or after them, says that nobody but
    the library allocates them"""
    for match in STRUCT.finditer(text):
        if match.group(1):
            start, depth = match.start(), 1
            while start > 0 and depth:
                start -= 1
                depth += {"}": 1, "{": -1}.get(text[start], 0)
            end = match.end()
        else:
            start, end, depth = match.start(), match.end(), 1
            while end < len(text) and depth:
                depth += {"{": 1, "}": -1}.get(text[end], 0)
                end += 1
            end = text.find(";", end) + 1
        start = max(text.rfind("typedef", 0, start + 1),
                    text.rfind(";", 0, start), text.rfind("*/", 0, start) + 2)
        before = text[:start].rstrip()
        # (a struct with a name and its typedef: the comment is before both)
        before = re.sub(r"typedef\s+struct\s+\w+\s+\w+;$", "", before).rstrip()
        # (one behind an empty line, or of doxygen, is of what follows)
        after = re.match(r"[ \t]*\n?[ \t]*(/\*(?!\*).*?\*/)", text[end:], re.S)
        comments = [after.group(1)] if after else []
        if before.endswith("*/"):
            comments.append(before[before.rfind("/*"):])
        for comment in comments:
            words = " ".join(comment.replace("*", " ").split()).lower()
            if "allocated by the library only" in words:
                yield match.group(1) or match.group(2)


def print_library_only(root):
    found = set()
    for directory, name in headers_of(root):
        with open(os.path.join(root, directory, name), encoding="utf-8",
                  errors="replace") as file:
            found.update(library_only(file.read()))
    for which in sorted(found):
        print(which)
    return 0


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--library-only":
        return print_library_only(sys.argv[2])
    if len(sys.argv) == 4 and sys.argv[1] == "--probe":
        return write_probe(sys.argv[3], sys.argv[2])
    if len(sys.argv) == 4 and sys.argv[1] == "--verify":
        return verify(sys.argv[3], sys.argv[2])
    if len(sys.argv) == 4 and sys.argv[1] == "--headers":
        return link_headers(sys.argv[3], sys.argv[2])
    if len(sys.argv) == 4 and sys.argv[1] == "--members":
        return compare_members(sys.argv[2], sys.argv[3])
    if len(sys.argv) == 5 and sys.argv[1] == "--nested":
        return print_nested(sys.argv[2], sys.argv[3], sys.argv[4])
    if len(sys.argv) != 2 or sys.argv[1].startswith("-"):
        print("usage: api_names.py [--probe DIRECTORY | --verify FILE | "
              "--headers DIRECTORY | --library-only] HEADERS\n"
              "       api_names.py --members OLD.abi NEW.abi\n"
              "       api_names.py --nested ALLOWED OLD.abi NEW.abi", file=sys.stderr)
        return 2
    found = set()
    for directory, name in headers_of(sys.argv[1]):
        text = text_of(sys.argv[1], directory, name)
        found.update(names(text, os.path.join(directory, name)))
        found.update(entry + ("",) for entry in types(text))
    for entry in sorted(found):
        print(" ".join(entry).rstrip())
    return 0


if __name__ == "__main__":
    sys.exit(main())
