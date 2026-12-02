#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Dedicated MediaTek / Mali-kbase (Zink -> PanVK -> /dev/mali0) launcher.
# Leaves all default Snapdragon / Adreno KGSL profiles untouched.
# See doc/UserManual/mali.md.
set -euo pipefail

DEFAULT_KBASE_ICD="/usr/share/vulkan/icd.d/panfrost_kbase_icd.aarch64.json"

usage() {
    printf '%s\n' \
        'Usage: mali.sh [--icd /path/to/panvk-kbase.json] [--legacy-workarounds] -- COMMAND [ARG...]' \
        "Defaults to $DEFAULT_KBASE_ICD if readable, or ANLAND_MALI_ICD." \
        'Requires a PanVK/kbase Vulkan driver + Zink compatible with this Linux environment.'
}

icd=${ANLAND_MALI_ICD:-}
legacy_workarounds=0
while (($#)); do
    case $1 in
        --help|-h) usage; exit 0 ;;
        --icd)
            [[ $# -ge 2 ]] || { usage >&2; exit 2; }
            icd=$2; shift 2 ;;
        --legacy-workarounds)
            legacy_workarounds=1; shift ;;
        --) shift; break ;;
        *) usage >&2; exit 2 ;;
    esac
done
[[ $# -gt 0 ]] || { usage >&2; exit 2; }

if [[ -z $icd && -f $DEFAULT_KBASE_ICD && -r $DEFAULT_KBASE_ICD ]]; then
    icd=$DEFAULT_KBASE_ICD
fi

# Require one explicit, readable absolute PanVK/kbase ICD manifest.
[[ $icd == /* && $icd != *:* && -f $icd && -r $icd ]] || {
    printf 'A readable absolute PanVK/kbase ICD path is required: %s\n' "$icd" >&2
    exit 2
}

unset TURNIP_KMD FD_FORCE_KGSL FD_DEV_FEATURES FD_KGSL_ENABLE_DMABUF \
    MESA_VK_DEVICE_SELECT_FORCE_DEFAULT_DEVICE MESA_VK_WSI_PRESENT_MODE \
    LIBGL_ALWAYS_SOFTWARE LIBGL_ALWAYS_INDIRECT LIBGL_DRI3_DISABLE \
    ZINK_DESCRIPTORS TU_DEBUG VTEST_SOCKET

export ANLAND_GPU_FAMILY=mali-kbase
export ANLAND_MALI_ICD="$icd"
export VK_DRIVER_FILES="$icd"
export VK_ICD_FILENAMES="$icd"
export PANVK_KBASE_DEVICE="${PANVK_KBASE_DEVICE:-/dev/mali0}"
export PAN_KMOD_RESTRICT_TO_BACKENDS="${PAN_KMOD_RESTRICT_TO_BACKENDS:-kbase}"
export PANVK_KBASE_WSI_NATIVE="${PANVK_KBASE_WSI_NATIVE:-1}"
export MESA_LOADER_DRIVER_OVERRIDE=zink
export GALLIUM_DRIVER=zink

# Optional legacy workarounds for older Bifrost/Husk PanVK builds only.
# Modern Valhall CSF PanVK 1.4 + Zink (OpenGL 4.6 / GLES 3.2) runs GPU-accelerated
# without forcing CPU Cairo rendering or GLES version overrides.
if ((legacy_workarounds)); then
    export PANVK_DXVK_COMPAT="${PANVK_DXVK_COMPAT:-0}"
    export MESA_GLES_VERSION_OVERRIDE="${MESA_GLES_VERSION_OVERRIDE:-3.2}"
    export GSK_RENDERER="${GSK_RENDERER:-cairo}"
    export GJS_DISABLE_JIT="${GJS_DISABLE_JIT:-1}"
fi

exec "$@"
