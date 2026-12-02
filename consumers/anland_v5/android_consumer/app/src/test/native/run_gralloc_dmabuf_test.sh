#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
cache=${XDG_CACHE_HOME:-$HOME/.cache}
mkdir -p -- "$cache"
work=$(mktemp -d "$cache/anland-gralloc-test.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror \
    -I"$here/../../main/jni" "$here/gralloc_dmabuf_test.c" \
    -Wl,--wrap=readlink -o "$work/gralloc_dmabuf_test"
"$work/gralloc_dmabuf_test"