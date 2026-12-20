#!/usr/bin/env python3
#
#       ------------------------------------------------------------------------
#
#       Copyright 2026 Spacecomms GmbH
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
#
#       SBOM (software bill of materials, CycloneDX 1.6) of a build: the
#       libraries linked, and the third party code which is part of this
#       repository. Called by "make sbom", after a build.
#
#       scripts/sbom.py VERSION
#
#       Written to build/openvocs-VERSION-DISTRIBUTION-ARCH.cdx.json
#
#       Linux: the libraries are read from the programs and libraries built,
#       their versions are the ones of the packages they are part of. Others:
#       what pkg-config knows, for development only.
#
#       Fails if a library is linked which is not within SYSTEM, or if there is
#       a file within THIRD_PARTY_DIRS which is not within BUNDLED: add it there.
#
#       Runs with Python 3.6 (openSUSE Leap 15).
#
#       ------------------------------------------------------------------------

import datetime
import glob
import hashlib
import json
import os
import platform
import re
import subprocess
import sys
import uuid
from urllib.parse import quote

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))

# The libraries of the system: sonames (without lib and .so), the name for
# pkg-config, license (SPDX), what it is
SYSTEM = {
    "openssl": (r"ssl|crypto", "openssl", "Apache-2.0",
                "TLS, DTLS and cryptography", "https://www.openssl.org"),
    "libsrtp2": (r"srtp2", "libsrtp2", "BSD-3-Clause",
                 "Secure RTP", "https://github.com/cisco/libsrtp"),
    "opus": (r"opus", "opus", "BSD-3-Clause",
             "Opus audio codec", "https://opus-codec.org"),
    "openldap": (r"ldap(_r)?(-[\d.]+)?|lber(-[\d.]+)?", "ldap", "OLDAP-2.8",
                 "LDAP client", "https://www.openldap.org"),
    "systemd": (r"systemd", "libsystemd", "LGPL-2.1-or-later",
                "Journal and D-Bus, Linux only", "https://systemd.io"),
    "alsa-lib": (r"asound", "alsa", "LGPL-2.1-or-later",
                 "Sound devices, Linux only", "https://www.alsa-project.org"),
    "zlib": (r"z", None, "Zlib",
             "Compression, linked with libsrtp2 on openSUSE Leap 15",
             "https://zlib.net"),
    "glibc": (r"c|m|dl|rt|pthread|resolv|ld-linux.*", None,
              "LGPL-2.1-or-later", "C library, Linux only",
              "https://www.gnu.org/software/libc/"),
    "gcc-runtime": (r"gcc_s|atomic", None,
                    "GPL-3.0-or-later WITH GCC-exception-3.1",
                    "Runtime of the compiler, not needed on each platform",
                    "https://gcc.gnu.org"),
}

# not linked by each build
OPTIONAL = ("gcc-runtime", "zlib")

# Each file within these directories has to be part of BUNDLED
THIRD_PARTY_DIRS = ("src/HTML/plugin", "src/HTML/css/third-party",
                    "src/HTML/fonts")

# Third party code within this repository. "paths": files or directories,
# "version" may be a pattern, searched for in the first file of the paths.
BUNDLED = [
    {
        "name": "simple-keyboard",
        "version": re.compile(r"simple-keyboard v([\d.]+)"),
        "purl": "pkg:npm/simple-keyboard@{version}",
        "license": "MIT",
        "copyright": "Copyright (c) Francisco Hodge and project contributors",
        "url": "https://github.com/hodgef/simple-keyboard",
        "paths": ["src/HTML/plugin/simple-keyboard-3.8.0/index.js",
                  "src/HTML/plugin/simple-keyboard-3.8.0"],
    }, {
        "name": "normalize.css",
        "version": re.compile(r"normalize\.css v([\d.]+)"),
        "purl": "pkg:npm/normalize.css@{version}",
        "license": "MIT",
        "copyright": "Copyright (c) Nicolas Gallagher and Jonathan Neal",
        "url": "https://github.com/necolas/normalize.css",
        "paths": ["src/HTML/css/third-party/normalize.css"],
    }, {
        "name": "loading.io css-spinner",
        "version": "2.0.3",
        "purl": "pkg:github/loadingio/css-spinner",
        "license": "CC0-1.0",
        "url": "https://github.com/loadingio/css-spinner",
        "paths": ["src/HTML/css/third-party/loading_io.css"],
    }, {
        "name": "fluentui-system-icons",
        "purl": "pkg:github/microsoft/fluentui-system-icons",
        "license": "MIT",
        "copyright": "Copyright (c) 2020 Microsoft Corporation",
        "url": "https://github.com/microsoft/fluentui-system-icons",
        "note": "The version is not known.",
        "paths": ["src/HTML/fonts/fluentui-system-icons"],
    }, {
        "name": "Abel",
        "version": "1.002",
        "license": "OFL-1.1-RFN",
        "copyright": "Copyright (c) 2011, Matthew Desmond "
                     "(http://www.madtype.com), with Reserved Font Name Abel",
        "url": "https://www.madtype.com",
        "paths": ["src/HTML/fonts/abel",
                  "src/service/ov_cc/HTML/Abel-Regular.ttf"],
    }, {
        "name": "MDN example: PWA caching",
        "license": "CC0-1.0",
        "url": "https://developer.mozilla.org/en-US/docs/Web/"
               "Progressive_web_apps/Guides/Caching",
        "note": "The service worker is based on it.",
        "paths": ["src/HTML/app/vocs/service-worker.js"],
    }, {
        "name": "Example: localStorage with TTL expiry",
        "license": None,
        "url": "https://www.sohamkamani.com/javascript/"
               "localstorage-with-ttl-expiry/",
        "note": "set_session and get_session are based on it. "
                "Its license is not known.",
        "paths": ["src/HTML/lib/ov_utils/ov_web_storage.js"],
    },
]

# Libraries of openvocs with values taken from third party code. That code is
# neither linked nor part of this repository: it is listed as the origin
# (pedigree) of the library, not as a component of its own.
DERIVED = [
    {
        "name": "ov_amr_wb",
        "description": "AMR-WB audio codec, written for openvocs",
        "note": "Values of tables only, the libraries are not used.",
        "paths": ["src/lib/ov_amr_wb/src/ov_amr_wb_tables.c"],
        "ancestors": [
            {
                "name": "opencore-amr",
                "license": "Apache-2.0",
                "copyright": "Copyright (C) 1998-2009 PacketVideo",
                "url": "https://sourceforge.net/projects/opencore-amr/",
            }, {
                "name": "vo-amrwbenc",
                "license": "Apache-2.0",
                "copyright": "Copyright 2003-2010 VisualOn",
                "url": "https://sourceforge.net/projects/opencore-amr/",
            },
        ],
    }, {
        "name": "ov_mp3",
        "description": "MP3 audio codec, written for openvocs",
        "note": "Values of tables only, the library is not used.",
        "paths": ["src/lib/ov_mp3/src/ov_mp3_tables.c"],
        "ancestors": [
            {
                "name": "minimp3",
                "purl": "pkg:github/lieff/minimp3",
                "license": "CC0-1.0",
                "url": "https://github.com/lieff/minimp3",
            },
        ],
    },
]


class SbomError(Exception):
    pass


def run(*command, **env):
    """ Output of a command, None if it fails or does not exist """
    try:
        p = subprocess.run(command, stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL, cwd=ROOT,
                           universal_newlines=True,
                           env=dict(os.environ, LC_ALL="C", **env))
    except OSError:
        return None
    return p.stdout.strip() if p.returncode == 0 else None


def properties(**values):
    return [{"name": "openvocs:" + k, "value": v}
            for k, v in sorted(values.items()) if v]


def licenses(spdx):
    if spdx is None:
        return [{"license": {"name": "NOASSERTION"}}]
    if " " in spdx:
        return [{"expression": spdx}]
    return [{"license": {"id": spdx}}]


# ------------------------------------------------------------------------------
#   Libraries of the system
# ------------------------------------------------------------------------------

def os_release():
    values = {}
    with open("/etc/os-release") as f:
        for line in f:
            key, sep, value = line.strip().partition("=")
            if sep:
                values[key] = value.strip("\"'")
    return values


def project_of(soname):
    name = re.sub(r"\.so(\..*)?$", "", soname)
    name = name[3:] if name.startswith("lib") else name
    for project, entry in SYSTEM.items():
        if re.match("(?:%s)$" % entry[0], name):
            return project
    return None


def linked_libraries():
    """ {soname: path} of what openvocs itself is linked to """
    dist = os.path.join(ROOT, "build", "localdist", "usr")
    if not os.path.isdir(dist):
        dist = os.path.join(ROOT, "build")

    libdir = os.path.join(dist, "lib")
    files = (glob.glob(os.path.join(dist, "bin", "ov_*")) +
             glob.glob(os.path.join(libdir, "libov_*.so")))
    if not files:
        raise SbomError("nothing built yet: run make before")

    found = {}
    for path in sorted(files):
        dynamic = run("readelf", "-d", path)
        resolved = run("ldd", path, LD_LIBRARY_PATH=libdir)
        if dynamic is None or resolved is None:
            raise SbomError("readelf or ldd failed for " + path)

        paths = dict(re.findall(r"^\s*(\S+) => (/\S+)", resolved, re.M))
        # the dynamic linker is listed with its path only
        for loader in re.findall(r"^\s*(/\S+) \(", resolved, re.M):
            paths[os.path.basename(loader)] = loader

        for soname in re.findall(r"\(NEEDED\).*\[(.+)\]", dynamic):
            if soname.startswith("libov_"):
                continue
            if soname not in paths:
                raise SbomError("%s needs %s, which is not found"
                                % (path, soname))
            found[soname] = paths[soname]
    return found


def package_of(path, system):
    """ Name, version, architecture, source and purl of the package """
    real = os.path.realpath(path)
    # /lib may be a link to /usr/lib, dpkg knows one of both names only
    names = []
    for p in (path, real):
        names += [p, p[4:] if p.startswith("/usr/") else "/usr" + p]

    distro = system["ID"] + "-" + system.get("VERSION_ID", "")

    if run("dpkg-query", "--version") is not None:
        for name in names:
            # a diversion is listed as well, it names no owner of the file
            owner = [line for line in
                     (run("dpkg-query", "-S", name) or "").splitlines()
                     if not line.startswith("diversion by ")]
            if owner:
                break
        else:
            raise SbomError("no package contains " + path)
        package = owner[0].rsplit(": ", 1)[0].split(", ")[0]
        fields = run("dpkg-query", "-W", "-f",
                     "${Package}\t${Version}\t${Architecture}\t"
                     "${source:Package}", package)
        kind, vendor, epoch = "deb", system["ID"], None
    else:
        fields = run("rpm", "-qf", "--qf",
                     "%{NAME}\\t%{VERSION}-%{RELEASE}\\t%{ARCH}\\t"
                     "%{SOURCERPM}\\t%{EPOCH}\\n", real)
        if fields:
            fields, epoch = fields.splitlines()[0].rsplit("\t", 1)
        kind, vendor = "rpm", system["ID"].split("-")[0]

    if not fields:
        raise SbomError("no package contains " + path)

    name, version, arch, source = fields.split("\t")
    purl = "pkg:%s/%s/%s@%s?arch=%s&distro=%s" % (
        kind, vendor, quote(name, safe=""), quote(version, safe=""), arch,
        quote(distro))
    if epoch and epoch != "(none)":
        purl += "&epoch=" + epoch
    purl += "&upstream=" + quote(source, safe="")
    return name, version, purl


def system_component(project, name, version, purl, sonames=()):
    _, _, spdx, description, url = SYSTEM[project]
    # 1.1.1 and before had a license of their own
    if project == "openssl" and version and re.match(r"(\d+:)?[01]\.", version):
        spdx = "OpenSSL"

    component = {
        "type": "library",
        "bom-ref": purl,
        "name": name,
        "description": description,
        "scope": "required",
        "licenses": licenses(spdx),
        "purl": purl,
        "externalReferences": [{"type": "website", "url": url}],
        "properties": properties(linkage="dynamic", bundled="false",
                                 project=project,
                                 sonames=", ".join(sorted(sonames))),
    }
    if version:
        component["version"] = version
    return component


def system_components_linux(system):
    packages = {}
    unknown = []

    for soname, path in sorted(linked_libraries().items()):
        project = project_of(soname)
        if project is None:
            unknown.append(soname)
            continue
        key = (project,) + package_of(path, system)
        packages.setdefault(key, []).append(soname)

    if unknown:
        raise SbomError("linked, but not within SYSTEM of scripts/sbom.py: "
                        + ", ".join(unknown))

    for project in SYSTEM:
        if project not in OPTIONAL and project not in [k[0] for k in packages]:
            print("[SBOM   ] WARNING: %s is not linked any more?" % project)

    return [system_component(*key, sonames=sonames)
            for key, sonames in sorted(packages.items())]


def system_components_other():
    components = []
    for project, entry in SYSTEM.items():
        if "Linux only" in entry[3] or project in OPTIONAL:
            continue
        version = run("pkg-config", "--modversion", entry[1])
        if version is None:
            print("[SBOM   ] WARNING: version of %s is not known" % project)
        purl = "pkg:generic/" + project + ("@" + version if version else "")
        components.append(system_component(project, project, version, purl))
    return components


# ------------------------------------------------------------------------------
#   Third party code within the repository
# ------------------------------------------------------------------------------

def files_below(path):
    absolute = os.path.join(ROOT, path)
    if os.path.isfile(absolute):
        return [path]
    found = [os.path.relpath(os.path.join(root, name), ROOT)
             for root, _, names in os.walk(absolute)
             for name in names if name != ".DS_Store"]
    if not found:
        raise SbomError(path + " of scripts/sbom.py does not exist")
    return sorted(found)


def file_component(owner, path):
    with open(os.path.join(ROOT, path), "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    return {"type": "file", "bom-ref": "file:%s:%s" % (owner, path),
            "name": path, "hashes": [{"alg": "SHA-256", "content": digest}]}


def bundled_components():
    components = []
    covered = set()

    for entry in BUNDLED:
        name = entry["name"]
        files = sorted({f for p in entry["paths"] for f in files_below(p)})
        covered.update(files)

        version = entry.get("version")
        if hasattr(version, "search"):
            path = entry["paths"][0]
            with open(os.path.join(ROOT, path), errors="replace") as f:
                match = version.search(f.read())
            if not match:
                raise SbomError("no version of %s within %s" % (name, path))
            version = match.group(1)

        component = {
            "type": "library",
            "bom-ref": "bundled:" + re.sub(r"[^A-Za-z0-9.]+", "-", name),
            "name": name,
            "scope": "required",
            "licenses": licenses(entry["license"]),
            "externalReferences": [{"type": "website", "url": entry["url"]}],
            "components": [file_component(name, f) for f in files],
            "properties": properties(bundled="true", note=entry.get("note")),
        }
        if version:
            component["version"] = version
        if "copyright" in entry:
            component["copyright"] = entry["copyright"]
        if "purl" in entry:
            component["purl"] = entry["purl"].format(version=version)
        components.append(component)

    missing = [f for d in THIRD_PARTY_DIRS for f in files_below(d)
               if f not in covered]
    if missing:
        raise SbomError("third party, but not within BUNDLED of "
                        "scripts/sbom.py: " + ", ".join(missing))
    return components


def ancestor(entry):
    component = {
        "type": "library",
        "name": entry["name"],
        "licenses": licenses(entry["license"]),
        "externalReferences": [{"type": "website", "url": entry["url"]}],
    }
    for key in ("copyright", "purl"):
        if key in entry:
            component[key] = entry[key]
    return component


def derived_components(version):
    return [{
        "type": "library",
        "bom-ref": "openvocs:" + entry["name"],
        "name": entry["name"],
        "version": version,
        "description": entry["description"],
        "scope": "required",
        "licenses": licenses("Apache-2.0"),
        "components": [file_component(entry["name"], f)
                       for p in entry["paths"] for f in files_below(p)],
        "pedigree": {"ancestors": [ancestor(a) for a in entry["ancestors"]],
                     "notes": entry["note"]},
    } for entry in DERIVED]


# ------------------------------------------------------------------------------

def create(version):
    machine = platform.machine()

    if platform.system() == "Linux":
        system = os_release()
        platform_name = "%s-%s" % (system["ID"], system.get("VERSION_ID", ""))
        linked = system_components_linux(system)
        phase = "build"
    else:
        platform_name = platform.system().lower()
        linked = system_components_other()
        phase = "pre-build"

    bundled = bundled_components()
    derived = derived_components(version)
    components = linked + bundled + derived
    root = "pkg:generic/openvocs@" + version
    commit = os.environ.get("CI_COMMIT_SHA") or run("git", "rev-parse", "HEAD")
    now = datetime.datetime.now(datetime.timezone.utc)

    bom = {
        "$schema": "http://cyclonedx.org/schema/bom-1.6.schema.json",
        "bomFormat": "CycloneDX",
        "specVersion": "1.6",
        "serialNumber": "urn:uuid:" + str(uuid.uuid4()),
        "version": 1,
        "metadata": {
            "timestamp": now.strftime("%Y-%m-%dT%H:%M:%SZ"),
            "lifecycles": [{"phase": phase}],
            "component": {
                "type": "application",
                "bom-ref": root,
                "name": "openvocs",
                "version": version,
                "description": "Voice communication and audio conferencing",
                "licenses": licenses("Apache-2.0"),
                "purl": root,
                "externalReferences": [
                    {"type": "website", "url": "https://openvocs.org"},
                    {"type": "vcs",
                     "url": "https://github.com/openvocs/openvocs"}],
                "properties": properties(commit=commit,
                                         platform=platform_name,
                                         architecture=machine),
            },
            "properties": properties(
                notListed="Tools to build and test, what tests download, and "
                          "the dependencies of the libraries of the system."),
        },
        "components": components,
        "dependencies": [
            {"ref": root, "dependsOn": [c["bom-ref"] for c in components]}],
        # what the libraries of the system depend on is not listed
        "compositions": [{"aggregate": "incomplete",
                          "dependencies": [c["bom-ref"] for c in linked]}],
    }

    path = os.path.join(ROOT, "build", "openvocs-%s-%s-%s.cdx.json"
                        % (version, platform_name, machine))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(bom, f, indent=2)
        f.write("\n")

    print("[SBOM   ] %d libraries linked, %d bundled, %d derived: %s"
          % (len(linked), len(bundled), len(derived),
             os.path.relpath(path, ROOT)))


def main():
    if len(sys.argv) != 2:
        print("usage: %s VERSION" % sys.argv[0], file=sys.stderr)
        return 1
    try:
        create(sys.argv[1])
    except SbomError as e:
        print("[SBOM   ] FAILED: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
