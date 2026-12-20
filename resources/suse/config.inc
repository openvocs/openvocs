# Macros for the specs of openvocs and of its modules, see makefile_rpm.mk.
#
# Up to 4.0.3 the configuration was part of the package of the software. rpm does
# not hand over a file to another package: if it was changed, it is renamed to
# .rpmsave, and replaced by the one of the package. The users of ov_cc would be
# the example ones again. So the software keeps its files for the update.

# Internal helper: copy one regular file $f into /var/lib/rpm-state/%1/ after
# verifying no symlink redirects its parent directory.
%define ov_config_keep_one() \
    case "$f" in /*) ;; *) continue ;; esac \
    dir=$(dirname -- "$f") \
    base=$(basename -- "$f") \
    case "$dir" in \
        /etc/openvocs|/etc/openvocs/*) top=/etc/openvocs ;; \
        /srv/openvocs|/srv/openvocs/*) top=/srv/openvocs ;; \
        /var/lib/openvocs|/var/lib/openvocs/*) top=/var/lib/openvocs ;; \
        /var/log/openvocs|/var/log/openvocs/*) top=/var/log/openvocs ;; \
        *) top="" ;; \
    esac \
    if [ -n "$top" ]; then \
        [ -d "$top" ] && [ ! -L "$top" ] || continue \
        top_real=$(cd -P -- "$top" && pwd -P) \
        expected="$top_real${dir#"$top"}" \
    else \
        expected="$dir" \
    fi \
    ( \
        cd -P -- "$dir" 2>/dev/null || exit 0 \
        if [ "$(pwd -P)" != "$expected" ]; then \
            echo "openvocs: $dir is not $expected (a link?), skipped" >&2 \
            exit 0 \
        fi \
        if [ -f "./$base" ] && [ ! -L "./$base" ]; then \
            install -d -- "/var/lib/rpm-state/%1$dir" \
            cp -a -T -- "./$base" "/var/lib/rpm-state/%1$dir/$base" \
        fi \
    ) \
%{nil}

# %%pre: ov_config_keep NAME FILES...
%define ov_config_keep() \
rm -rf /var/lib/rpm-state/%1 \
if [ "$1" -gt 1 ]; then \
    install -d /var/lib/rpm-state \
    install -d -m 0700 /var/lib/rpm-state/%1 \
    for f in %{*}; do \
        %{ov_config_keep_one %1} \
    done \
fi \
%{nil}

# %%pre: ov_config_keep_existing NAME FILES...
#
# The same for a package which takes over files of another one (openvocs-cc
# those of openvocs-config ...): it is no update of itself.
%define ov_config_keep_existing() \
rm -rf /var/lib/rpm-state/%1 \
install -d /var/lib/rpm-state \
install -d -m 0700 /var/lib/rpm-state/%1 \
for f in %{*}; do \
    %{ov_config_keep_one %1} \
done \
%{nil}

# %%posttrans: ov_config_restore NAME
#
# What was changed (there is a .rpmsave of it), or is gone, as the package of the
# configuration was not installed. A secret always.
%define ov_config_restore() \
if [ -d /var/lib/rpm-state/%1 ]; then \
    (cd /var/lib/rpm-state/%1 && find . -type f) | while read -r f; do \
        f="${f#.}" \
        kept="/var/lib/rpm-state/%1$f" \
        dir=$(dirname -- "$f") \
        base=$(basename -- "$f") \
        case "$dir" in \
            /etc/openvocs|/etc/openvocs/*) top=/etc/openvocs ;; \
            /srv/openvocs|/srv/openvocs/*) top=/srv/openvocs ;; \
            /var/lib/openvocs|/var/lib/openvocs/*) top=/var/lib/openvocs ;; \
            /var/log/openvocs|/var/log/openvocs/*) top=/var/log/openvocs ;; \
            *) top="" ;; \
        esac \
        if [ -n "$top" ]; then \
            if [ -L "$top" ]; then \
                echo "openvocs: $top is a link, skipping $f" >&2 \
                continue \
            fi \
            [ -d "$top" ] || install -d -- "$top" \
            top_real=$(cd -P -- "$top" && pwd -P) \
            rel="${dir#"$top"}" \
            expected="$top_real$rel" \
            cur="$top" \
            safe=1 \
            old_ifs=$IFS \
            set -f \
            IFS=/ \
            for part in $rel; do \
                [ -n "$part" ] || continue \
                cur="$cur/$part" \
                if [ -L "$cur" ] || { [ -e "$cur" ] && [ ! -d "$cur" ]; }; then \
                    echo "openvocs: $cur is not a real directory, skipping $f" >&2 \
                    safe=0 \
                    break \
                fi \
                [ -d "$cur" ] || mkdir -- "$cur" \
            done \
            IFS=$old_ifs \
            set +f \
            [ "$safe" -eq 1 ] || continue \
        else \
            expected="$dir" \
            [ -d "$dir" ] || install -d -- "$dir" \
        fi \
        ( \
            cd -P -- "$dir" 2>/dev/null || exit 0 \
            if [ "$(pwd -P)" != "$expected" ]; then \
                echo "openvocs: $dir is not $expected (a link?), skipping $f" >&2 \
                exit 0 \
            fi \
            if [ -e "./$base" ] && [ ! -L "./$base" ] && cmp -s "$kept" "./$base"; then \
                : \
            elif { [ ! -e "./$base" ] && [ ! -L "./$base" ]; } || [ "$base" = secret ] || \\\
                { [ ! -L "./$base.rpmsave" ] && cmp -s "$kept" "./$base.rpmsave"; } || \\\
                { [ ! -L "./$base.rpmorig" ] && cmp -s "$kept" "./$base.rpmorig"; }; then \
                if [ ! -d "./$base" ] || [ -L "./$base" ]; then \
                    cp -a -T --remove-destination -- "$kept" "./$base" \
                fi \
            fi \
            if [ ! -L "./$base" ] && [ ! -L "./$base.rpmsave" ] && cmp -s "./$base" "./$base.rpmsave"; then rm -f "./$base.rpmsave"; fi \
            if [ ! -L "./$base" ] && [ ! -L "./$base.rpmorig" ] && cmp -s "./$base" "./$base.rpmorig"; then rm -f "./$base.rpmorig"; fi \
        ) \
    done \
    rm -rf /var/lib/rpm-state/%1 \
    if [ -d /run/systemd/system ] && command -v systemctl >/dev/null 2>&1; then \
        systemctl daemon-reload || true \
    fi \
fi \
%{nil}
