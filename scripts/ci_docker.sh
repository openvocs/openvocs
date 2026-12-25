#!/usr/bin/env bash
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
#       This file is part of the openvocs project. https://openvocs.org
#
#       ------------------------------------------------------------------------
#
#       The jobs distro and package of .gitlab-ci.yml by hand: builds openvocs,
#       runs all tests and the services, and installs the package, each
#       distribution within a container of its own.
#
#       scripts/ci_docker.sh                        all distributions
#       scripts/ci_docker.sh debian:13 ubuntu:24.04 these ones
#
#       scripts/ci_docker.sh --abi-baseline         see below
#
#       The working tree is used as it is, and not changed: each container gets a
#       copy of it. The logs are written to build/ci_docker.
#
#       --abi-baseline writes the baseline of the ABI to abi/x86_64, once for the
#       .0 release of a line with long term support (RELEASE_POLICY.md, section
#       7): by the image and the step of the job abi, for x86_64 on each host
#       (another one emulates it, which takes long).
#
#       CI_ENGINE       docker, podman or nerdctl (default: the first one found)
#       CI_STEPS        what to do (default "plain smoke package"), each one a
#                       step of scripts/ci.sh, or package
#       CI_JOBS         processes used to build and to run tests (default 4)
#
#       ------------------------------------------------------------------------

set -u

cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 1

# pinned by digest, as in .gitlab-ci.yml
IMAGES=(
    ubuntu:24.04@sha256:b70dd3c4c01054b2d52f59986b17a9b070612a0a8eee1bc8a8dde885bd120e18
    ubuntu:26.04@sha256:a8417def3fc37c2d8cf513fe69ef871d415a45a27847779fae461c5047710edd
    debian:13@sha256:a6a49c76a9f57125e5351d1fabd20e68b6ee5a0d4a2346dc95e793f240f081c9
    opensuse/leap:16.0@sha256:4aabe81160354b70500ec91944ae99f8cbc6686a1846b58691e10995baeda9f8
)
BASELINE=0
if [ "${1:-}" = "--abi-baseline" ]; then
    BASELINE=1
    IMAGES=("${IMAGES[0]}")
elif [ $# -gt 0 ]; then
    IMAGES=("$@")
fi

ENGINE="${CI_ENGINE:-}"
for engine in docker podman nerdctl; do
    [ -z "$ENGINE" ] && command -v $engine > /dev/null 2>&1 && ENGINE=$engine
done

if [ -z "$ENGINE" ]; then
    echo "neither docker nor podman nor nerdctl found"
    exit 1
fi

mkdir -p build/ci_docker
failed=0

# the containers get no .git: the time of the commit for ci_package.sh
epoch="${SOURCE_DATE_EPOCH:-$(git log -1 --format=%ct 2> /dev/null)}"

if [ "$BASELINE" -eq 1 ]; then

    version="$(awk '/^OV_VERSION_(MAJOR|MINOR|PATCH) / { v = v s $3; s = "." }
        END { print v }' makefiles/makefile_version.mk)"
    if ! scripts/lts_line.sh "$version" || [ "${version##*.}" != 0 ]; then
        echo "[CI     ] $version is no .0 release of a line of abi/lts_lines"
        exit 1
    fi
    if [ -e abi/x86_64 ]; then
        echo "[CI     ] abi/x86_64 is there: git rm -r abi/x86_64 before"
        exit 1
    fi

    out="$PWD/build/ci_docker/abi"
    rm -rf -- "${out:?}"
    mkdir -p "$out"
    log=build/ci_docker/abi-baseline.log
    platform=(--platform linux/amd64)

    echo "[CI     ] baseline of $version: building, see $log"
    if ! "$ENGINE" build "${platform[@]}" -f resources/docker/Dockerfile.ci \
        --build-arg BASE="${IMAGES[0]}" --build-arg PACKAGES=all \
        -t openvocs-ci:abi-baseline . > "$log" 2>&1 ||
        ! "$ENGINE" run --rm "${platform[@]}" -e CI=true \
            -e CI_JOBS="${CI_JOBS:-4}" -v "$PWD:/source:ro" -v "$out:/out" \
            openvocs-ci:abi-baseline bash -c "mkdir /openvocs &&
                tar -C /source --exclude=./build --exclude=./.git -cf - . |
                tar -C /openvocs --no-same-owner -xf - &&
                cd /openvocs && scripts/ci.sh abi &&
                cp -r build/ci/abi/x86_64 /out/ &&
                chmod -R a+rwX /out/x86_64" >> "$log" 2>&1 ||
        [ ! -s "$out/x86_64/BASELINE" ]; then
        tail -n 15 "$log"
        echo "[FAIL   ] baseline of $version, see $log"
        exit 1
    fi
    cp -R "$out/x86_64" abi/x86_64
    echo "[PASS   ] abi/x86_64: baseline of $version, to be committed"
    exit 0
fi

for image in "${IMAGES[@]}"; do

    name="$(echo "${image%%@*}" | tr '/:' '--')"
    tag="openvocs-ci:$name"
    log="build/ci_docker/$name"

    echo "[CI     ] $image: installing packages"
    if ! "$ENGINE" build -f resources/docker/Dockerfile.ci \
        --build-arg BASE="$image" --build-arg PACKAGES=build \
        -t "$tag" . > "$log.image.log" 2>&1; then
        tail -n 15 "$log.image.log"
        echo "[FAIL   ] $image: packages, see $log.image.log"
        failed=1
        continue
    fi

    for step in ${CI_STEPS:-plain smoke package}; do

        command="scripts/ci.sh $step"
        [ "$step" = "package" ] && command="scripts/ci_package.sh"

        if "$ENGINE" run --rm -e CI=true -e CI_JOBS="${CI_JOBS:-4}" \
            ${epoch:+-e "SOURCE_DATE_EPOCH=$epoch"} \
            -v "$PWD:/source:ro" "$tag" bash -c "mkdir /openvocs &&
                tar -C /source --exclude=./build --exclude=./.git -cf - . |
                tar -C /openvocs --no-same-owner -xf - &&
                cd /openvocs && $command" > "$log.$step.log" 2>&1; then
            echo "[PASS   ] $image: $step"
        else
            tail -n 15 "$log.$step.log"
            echo "[FAIL   ] $image: $step, see $log.$step.log"
            failed=1
        fi
    done
done

exit $failed
