#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Every interface and error YAML must generate with sdbus++ (the same tool
# phosphor-dbus-interfaces uses), so upstreaming is a copy, not a rewrite.
set -euo pipefail
root=${1:-.}
cd "$root/yaml"
rc=0
while IFS= read -r f; do
    item=$(echo "${f#./}" | sed -E 's/\.(interface|errors)\.yaml$//; s|/|.|g')
    kind=interface proc=common-header
    [[ $f == *.errors.yaml ]] && kind=error proc=exception-header
    if sdbus++ -r . "$kind" "$proc" "$item" >/dev/null 2>/tmp/sdbus-$$.err; then
        echo "ok   $item"
    else
        echo "FAIL $item"; tail -3 /tmp/sdbus-$$.err; rc=1
    fi
done < <(find . -name '*.interface.yaml' -o -name '*.errors.yaml' | sort)
rm -f /tmp/sdbus-$$.err
exit $rc
