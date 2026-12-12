#!/usr/bin/env bash
# Explicit, opt-in provisioning of ThreadSanitizer-INSTRUMENTED open-source
# dependencies for native Aravis TSan qualification (GIGE-MEL-QA-001).
# Normal CMake configuration, builds, CTest and CI never call this script.
#
# Usage:
#   scripts/provision_tsan_dependencies.sh PREFIX --glib-archive PATH --aravis-archive PATH
#
# Builds, with the host GCC and -fsanitize=thread, into PREFIX only:
#   - GLib/GIO/GObject/GModule 2.84.4 from the upstream release archive
#     (glib-2.84.4.tar.xz, or the byte-identical Debian orig tarball);
#   - Aravis 0.8.36 from the official release archive, against that GLib.
# Both archives are SHA-256 verified. Nothing is downloaded, installed
# system-wide, committed or redistributed. Production dependency pins and the
# uninstrumented scripts/provision_aravis.sh baseline are unchanged.
# Afterwards configure a TSan build with:
#   PKG_CONFIG_PATH=PREFIX/lib/pkgconfig cmake ... -DGIGE_MEL_SANITIZERS=thread
# so that executables carry PREFIX/lib in RUNPATH and load these libraries.
# Always verify the actually loaded libraries (LD_DEBUG=libs); a search path
# alone does not prove selection. See docs/tasks/GIGE-MEL-QA-001-validation.md.
#
# Build prerequisites (not installed by this script): gcc with libtsan, meson
# (>= 1.4), ninja, pkg-config, and the GLib build dependencies (libffi, pcre2,
# zlib) plus libxml2 for Aravis.
set -euo pipefail

readonly GLIB_VERSION="2.84.4"
readonly GLIB_SHA256="8a9ea10943c36fc117e253f80c91e477b673525ae45762942858aef57631bb90"
readonly ARAVIS_VERSION="0.8.36"
readonly ARAVIS_SHA256="246deaa0042a387ff1bc00332d0fb80537ce14abde2c28d1a54c91f17adc51bf"

usage() {
    sed -n '2,24p' "$0" | sed 's/^# \{0,1\}//'
}

if [[ $# -lt 1 || "$1" == "-h" || "$1" == "--help" ]]; then
    usage
    [[ $# -lt 1 ]] && exit 2
    exit 0
fi

prefix="$1"
shift
glib_archive=""
aravis_archive=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --glib-archive) glib_archive="${2:?--glib-archive needs a path}"; shift 2 ;;
        --aravis-archive) aravis_archive="${2:?--aravis-archive needs a path}"; shift 2 ;;
        *) echo "provision_tsan_dependencies: unknown argument '$1'" >&2; exit 2 ;;
    esac
done
[[ -n "$glib_archive" && -n "$aravis_archive" ]] || {
    echo "provision_tsan_dependencies: --glib-archive and --aravis-archive are required" >&2
    exit 2
}
for tool in gcc meson ninja pkg-config sha256sum tar; do
    command -v "$tool" >/dev/null || { echo "provision_tsan_dependencies: '$tool' is required" >&2; exit 1; }
done

echo "${GLIB_SHA256}  ${glib_archive}" | sha256sum --check --status || {
    echo "provision_tsan_dependencies: SHA-256 mismatch for $glib_archive (expected $GLIB_SHA256)" >&2
    exit 1
}
echo "${ARAVIS_SHA256}  ${aravis_archive}" | sha256sum --check --status || {
    echo "provision_tsan_dependencies: SHA-256 mismatch for $aravis_archive (expected $ARAVIS_SHA256)" >&2
    exit 1
}

mkdir -p "$prefix"
prefix="$(cd "$prefix" && pwd)"
work="$(mktemp -d "${TMPDIR:-/tmp}/tsan-deps.XXXXXX")"
trap 'rm -rf "$work"' EXIT
export CC=gcc

tar -xJf "$glib_archive" -C "$work"
glib_src="$work/glib-${GLIB_VERSION}"
grep -q "version : '${GLIB_VERSION}'" "$glib_src/meson.build" || {
    echo "provision_tsan_dependencies: extracted GLib source does not declare $GLIB_VERSION" >&2
    exit 1
}
meson setup "$work/build-glib" "$glib_src" --prefix "$prefix" --libdir lib --buildtype debugoptimized \
    -Db_sanitize=thread -Db_lundef=false -Dtests=false -Dinstalled_tests=false -Ddocumentation=false \
    -Dman-pages=disabled -Dintrospection=disabled -Dlibmount=disabled -Dselinux=disabled \
    -Dsysprof=disabled -Ddtrace=disabled -Dsystemtap=disabled -Dglib_debug=disabled \
    -Dlibelf=disabled -Dnls=disabled
ninja -C "$work/build-glib" -j "${TSAN_DEPS_JOBS:-4}"
ninja -C "$work/build-glib" install

export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
[[ "$(pkg-config --modversion glib-2.0)" == "$GLIB_VERSION" ]] || {
    echo "provision_tsan_dependencies: pkg-config does not select the instrumented GLib $GLIB_VERSION" >&2
    exit 1
}

tar -xJf "$aravis_archive" -C "$work"
aravis_src="$work/aravis-${ARAVIS_VERSION}"
grep -q "version: '${ARAVIS_VERSION}'" "$aravis_src/meson.build" || {
    echo "provision_tsan_dependencies: extracted Aravis source does not declare $ARAVIS_VERSION" >&2
    exit 1
}
meson setup "$work/build-aravis" "$aravis_src" --prefix "$prefix" --libdir lib --buildtype release \
    -Ddebug=true -Db_sanitize=thread -Db_lundef=false \
    -Dviewer=disabled -Dgst-plugin=disabled -Dusb=disabled -Dpacket-socket=disabled \
    -Dintrospection=disabled -Ddocumentation=disabled -Dtests=false
ninja -C "$work/build-aravis" -j "${TSAN_DEPS_JOBS:-4}"
ninja -C "$work/build-aravis" install
pkg-config --exact-version="$ARAVIS_VERSION" aravis-0.8

for library in libglib-2.0.so.0 libgio-2.0.so.0 libgobject-2.0.so.0 libaravis-0.8.so.0; do
    nm -D --undefined-only "$prefix/lib/$library" | grep -q '__tsan_func_entry' || {
        echo "provision_tsan_dependencies: $library is not TSan-instrumented" >&2
        exit 1
    }
done

{
    echo "EXPERIMENTAL ThreadSanitizer-instrumented dependencies (GIGE-MEL-QA-001); not for distribution"
    echo "glib: ${GLIB_VERSION} sha256 ${GLIB_SHA256} (upstream release archive)"
    echo "aravis: ${ARAVIS_VERSION} sha256 ${ARAVIS_SHA256} (official release archive)"
    echo "compiler: $(gcc --version | head -n 1)"
    echo "tsan runtime: $(gcc -print-file-name=libtsan.so.2)"
    for library in libglib-2.0.so.0 libgio-2.0.so.0 libgobject-2.0.so.0 libgmodule-2.0.so.0 libaravis-0.8.so.0; do
        echo "$library $(sha256sum "$(readlink -f "$prefix/lib/$library")" | cut -d' ' -f1)"
    done
} > "$prefix/PROVENANCE.txt"
echo "provision_tsan_dependencies: instrumented GLib ${GLIB_VERSION} and Aravis ${ARAVIS_VERSION} in $prefix"