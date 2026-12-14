#!/bin/sh
set -eu
cd "$(dirname "$0")"
work=$(mktemp -d "${TMPDIR:-/tmp}/ibmsc.XXXXXXXX")
trap 'rm -f "$work/model"; rmdir "$work"' EXIT
for opt in '' -DIBMSC_HD4; do
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -O2 ${CFLAGS:-} $opt model.c -o "$work/model"
    "$work/model"
done
