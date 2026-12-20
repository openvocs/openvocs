#!/bin/sh
#
#       Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)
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
#       ------------------------------------------------------------------------
#
#       ov_relink_units.sh UNIT...
#
#       Run by the package of a service (postinst, %posttrans) once its former
#       files are gone. Up to 4.5.4 the units of systemd were in
#       /etc/systemd/system, now they are in /usr/lib/systemd/system. The links
#       of a unit which was enabled (systemctl enable) still point to the former
#       file: such a unit is enabled again, its links point to the new one then.
#       Any other unit is left as it is, a unit of the admin in /etc as well.
#
#       A template (name@.service) is enabled per instance: each link
#       */name@INSTANCE.service in a .wants or .requires directory of
#       /etc/systemd/system which points to the former /etc/.../name@.service
#       is renewed with systemctl reenable name@INSTANCE.service. Instances
#       which were not enabled are left alone.
#
#       It never fails: the package is installed in any case.
#
#       ------------------------------------------------------------------------

OLD="/etc/systemd/system"

command -v systemctl > /dev/null 2>&1 || exit 0

# reenable UNIT: its links point to the units of the package then
reenable() {

    systemctl reenable -q "$1" > /dev/null 2>&1 ||
        echo "openvocs: $1 was enabled, enable it again:" \
            "systemctl reenable $1" >&2
}

for UNIT in "$@"; do

    # (the file of the admin there is the unit in use, its links are fine)
    [ ! -e "$OLD/$UNIT" ] || continue

    case "$UNIT" in

        *@.*)
            # a template: each enabled instance links to the template file
            NAME="${UNIT%%@*}"
            TYPE="${UNIT#*@}"
            DONE=" "

            for LINK in "$OLD"/*.wants/"$NAME"@?*"$TYPE" \
                "$OLD"/*.requires/"$NAME"@?*"$TYPE"; do

                [ -L "$LINK" ] &&
                    [ "$(readlink "$LINK")" = "$OLD/$UNIT" ] || continue

                INSTANCE="${LINK##*/}"

                # (an instance enabled for several targets once)
                case "$DONE" in *" $INSTANCE "*) continue ;; esac
                DONE="$DONE$INSTANCE "

                reenable "$INSTANCE"
            done
            ;;

        *)
            for LINK in "$OLD"/*.wants/"$UNIT" "$OLD"/*.requires/"$UNIT"; do

                [ -L "$LINK" ] &&
                    [ "$(readlink "$LINK")" = "$OLD/$UNIT" ] || continue

                reenable "$UNIT"
                break
            done
            ;;
    esac
done

exit 0
