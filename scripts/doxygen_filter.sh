#!/bin/sh
#
#       Input filter of doxygen (Doxyfile): a header without @file gets one,
#       in its first line, so its functions are documented - or reported as
#       undocumented - too. The lines keep their numbers.
#
#       In README.md links to other files are text: they are no part of the
#       documentation.
#
case "$1" in
    *.md)
        sed 's/\[\([^]]*\)\]([A-Za-z0-9_.\/-]*\.md)/`\1`/g' "$1"
        exit
        ;;
esac

if grep -qE '[@\\]file' "$1"; then
    cat "$1"
else
    awk 'NR == 1 { printf "/** @file */ " } { print }' "$1"
fi
