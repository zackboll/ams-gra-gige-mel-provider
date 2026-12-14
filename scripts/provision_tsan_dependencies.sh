#!/usr/bin/env bash
# Explicit, opt-in provisioning of ThreadSanitizer-INSTRUMENTED open-source
# dependencies for native Aravis TSan qualification (GIGE-MEL-QA-001; hosted
# CI since GIGE-MEL-QA-004). Normal CMake configuration, builds and CTest
# never call this script.
#
# Usage:
#   scripts/provision_tsan_dependencies.sh PREFIX --glib-archive PATH --aravis-archive PATH
#   scripts/provision_tsan_dependencies.sh PREFIX --download-dir DIR [--log-dir DIR]
#
# Builds, with $CC/$CXX (default gcc/g++) and -fsanitize=thread, into PREFIX only:
#   - GLib/GIO/GObject/GModule 2.84.4 from the upstream release archive
#     (glib-2.84.4.tar.xz, or the byte-identical Debian orig tarball);
#   - Aravis 0.8.36 from the official release archive, against that GLib.
# With --download-dir, any archive missing from DIR is first downloaded there
# from its official upstream source (download.gnome.org, the Aravis GitHub
# release). Both archives are SHA-256 verified before extraction. Nothing is
# installed system-wide, committed or redistributed. --log-dir keeps the Meson
# logs, pass or fail. Production dependency pins and the uninstrumented
# scripts/provision_aravis.sh baseline are unchanged.
# Afterwards configure a TSan build with the SAME compiler family:
#   PKG_CONFIG_PATH=PREFIX/lib/pkgconfig cmake ... -DGIGE_MEL_SANITIZERS=thread
# so that executables carry PREFIX/lib in RUNPATH and load these libraries.
# Always verify the actually loaded libraries (LD_DEBUG=libs); a search path
# alone does not prove selection. See docs/tasks/GIGE-MEL-QA-001-validation.md
# and docs/tasks/GIGE-MEL-QA-004-design.md.
#
# Build prerequisites (not installed by this script): gcc/g++ with libtsan,
# meson (>= 1.4, required by GLib 2.84), ninja, pkg-config, curl (download
# only), the GLib build dependencies (libffi, pcre2, zlib) and libxml2 for Aravis.
set -euo pipefail

readonly GLIB_VERSION="2.84.4"
readonly GLIB_SHA256="8a9ea10943c36fc117e253f80c91e477b673525ae45762942858aef57631bb90"
readonly GLIB_URL="https://download.gnome.org/sources/glib/2.84/glib-${GLIB_VERSION}.tar.xz"
readonly ARAVIS_VERSION="0.8.36"
readonly ARAVIS_SHA256="246deaa0042a387ff1bc00332d0fb80537ce14abde2c28d1a54c91f17adc51bf"
readonly ARAVIS_URL="https://github.com/AravisProject/aravis/releases/download/${ARAVIS_VERSION}/aravis-${ARAVIS_VERSION}.tar.xz"
readonly MESON_MINIMUM="1.4.0"
readonly GLIB_OPTIONS=(--buildtype debugoptimized -Db_sanitize=thread -Db_lundef=false -Dtests=false
    -Dinstalled_tests=false -Ddocumentation=false -Dman-pages=disabled -Dintrospection=disabled
    -Dlibmount=disabled -Dselinux=disabled -Dsysprof=disabled -Ddtrace=disabled -Dsystemtap=disabled
    -Dglib_debug=disabled -Dlibelf=disabled -Dnls=disabled)
readonly ARAVIS_OPTIONS=(--buildtype release -Ddebug=true -Db_sanitize=thread -Db_lundef=false
    -Dviewer=disabled -Dgst-plugin=disabled -Dusb=disabled -Dpacket-socket=disabled
    -Dintrospection=disabled -Ddocumentation=disabled -Dtests=false)

usage() {
    sed -n '2,30p' "$0" | sed 's/^# \{0,1\}//'
}
fail() {
    echo "provision_tsan_dependencies: $*" >&2
    exit 1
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
download_dir=""
log_dir=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --glib-archive) glib_archive="${2:?--glib-archive needs a path}"; shift 2 ;;
        --aravis-archive) aravis_archive="${2:?--aravis-archive needs a path}"; shift 2 ;;
        --download-dir) download_dir="${2:?--download-dir needs a directory}"; shift 2 ;;
        --log-dir) log_dir="${2:?--log-dir needs a directory}"; shift 2 ;;
        *) echo "provision_tsan_dependencies: unknown argument '$1'" >&2; exit 2 ;;
    esac
done
if [[ -n "$download_dir" ]]; then
    [[ -z "$glib_archive$aravis_archive" ]] || {
        echo "provision_tsan_dependencies: use either --download-dir or both archive paths" >&2
        exit 2
    }
elif [[ -z "$glib_archive" || -z "$aravis_archive" ]]; then
    echo "provision_tsan_dependencies: --glib-archive and --aravis-archive (or --download-dir) are required" >&2
    exit 2
fi
export CC="${CC:-gcc}" CXX="${CXX:-g++}"
for tool in "$CC" "$CXX" meson ninja pkg-config sha256sum tar nm; do
    command -v "$tool" >/dev/null || fail "'$tool' is required"
done
meson_version="$(meson --version)"
[[ "$(printf '%s\n%s\n' "$MESON_MINIMUM" "$meson_version" | sort -V | head -n 1)" == "$MESON_MINIMUM" ]] ||
    fail "meson $meson_version is too old; GLib $GLIB_VERSION requires meson >= $MESON_MINIMUM"

# Official upstream archives into DIR (a missing file only; a present file is
# never trusted without the checksum below).
fetch() {
    local url="$1" destination="$2"
    [[ -f "$destination" ]] && return 0
    command -v curl >/dev/null || fail "'curl' is required to download $url"
    echo "provision_tsan_dependencies: downloading $url"
    curl --fail --location --silent --show-error --retry 3 --max-time 300 -o "$destination.part" "$url"
    mv "$destination.part" "$destination"
}
glib_source="local archive"
aravis_source="local archive"
if [[ -n "$download_dir" ]]; then
    mkdir -p "$download_dir"
    glib_archive="$download_dir/glib-${GLIB_VERSION}.tar.xz"
    aravis_archive="$download_dir/aravis-${ARAVIS_VERSION}.tar.xz"
    fetch "$GLIB_URL" "$glib_archive"
    fetch "$ARAVIS_URL" "$aravis_archive"
    glib_source="$GLIB_URL"
    aravis_source="$ARAVIS_URL"
fi

echo "${GLIB_SHA256}  ${glib_archive}" | sha256sum --check --status ||
    fail "SHA-256 mismatch for $glib_archive (expected $GLIB_SHA256)"
echo "${ARAVIS_SHA256}  ${aravis_archive}" | sha256sum --check --status ||
    fail "SHA-256 mismatch for $aravis_archive (expected $ARAVIS_SHA256)"
echo "provision_tsan_dependencies: verified GLib $GLIB_SHA256 and Aravis $ARAVIS_SHA256"

mkdir -p "$prefix"
prefix="$(cd "$prefix" && pwd)"
work="$(mktemp -d "${TMPDIR:-/tmp}/tsan-deps.XXXXXX")"
retain_logs() {
    if [[ -n "$log_dir" ]]; then
        mkdir -p "$log_dir"
        for build in build-glib build-aravis; do
            [[ -f "$work/$build/meson-logs/meson-log.txt" ]] &&
                cp "$work/$build/meson-logs/meson-log.txt" "$log_dir/$build-meson-log.txt"
        done
    fi
    rm -rf "$work"
}
trap retain_logs EXIT

tar -xJf "$glib_archive" -C "$work"
glib_src="$work/glib-${GLIB_VERSION}"
grep -q "version : '${GLIB_VERSION}'" "$glib_src/meson.build" || fail "extracted GLib source does not declare $GLIB_VERSION"
meson setup "$work/build-glib" "$glib_src" --prefix "$prefix" --libdir lib "${GLIB_OPTIONS[@]}"
ninja -C "$work/build-glib" -j "${TSAN_DEPS_JOBS:-4}"
ninja -C "$work/build-glib" install

export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
[[ "$(pkg-config --modversion glib-2.0)" == "$GLIB_VERSION" ]] ||
    fail "pkg-config does not select the instrumented GLib $GLIB_VERSION"

tar -xJf "$aravis_archive" -C "$work"
aravis_src="$work/aravis-${ARAVIS_VERSION}"
grep -q "version: '${ARAVIS_VERSION}'" "$aravis_src/meson.build" ||
    fail "extracted Aravis source does not declare $ARAVIS_VERSION"
# Aravis runs the installed GLib tools (glib-compile-resources, ...). They
# carry no RUNPATH, so without this they load whatever libgio the HOST has (a
# different GLib on Ubuntu 24.04, none on a minimal image). Scoped to the
# Aravis build only (GIGE-MEL-QA-004 hosted compatibility; no source change).
aravis_env=(env "LD_LIBRARY_PATH=$prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}")
"${aravis_env[@]}" meson setup "$work/build-aravis" "$aravis_src" --prefix "$prefix" --libdir lib "${ARAVIS_OPTIONS[@]}"
"${aravis_env[@]}" ninja -C "$work/build-aravis" -j "${TSAN_DEPS_JOBS:-4}"
"${aravis_env[@]}" ninja -C "$work/build-aravis" install
pkg-config --exact-version="$ARAVIS_VERSION" aravis-0.8
[[ "$(pkg-config --variable=prefix aravis-0.8)" == "$prefix" ]] || fail "pkg-config does not select $prefix"

for library in libglib-2.0.so.0 libgio-2.0.so.0 libgobject-2.0.so.0 libgmodule-2.0.so.0 libaravis-0.8.so.0; do
    # No pipe into `grep -q`: under pipefail, grep's early exit can kill nm
    # with SIGPIPE (status 141), which would report an instrumented library
    # as uninstrumented. QA-004-R1 measured this with Ubuntu 24.04's
    # binutils 2.42 (251 of 300 trials). nm's own failure is still fatal.
    symbols="$(nm -D --undefined-only "$prefix/lib/$library")" || fail "nm failed on $library"
    [[ $'\n'"$symbols" == *[[:space:]]__tsan_func_entry* ]] || fail "$library is not TSan-instrumented"
done

tsan_runtime="$("$CC" -print-file-name=libtsan.so.2)"
[[ -f "$tsan_runtime" ]] || fail "$CC has no libtsan.so.2 runtime ($tsan_runtime)"
[[ "$("$CXX" -print-file-name=libtsan.so.2 | xargs readlink -f)" == "$(readlink -f "$tsan_runtime")" ]] ||
    fail "$CC and $CXX use different TSan runtimes"
{
    echo "EXPERIMENTAL ThreadSanitizer-instrumented dependencies (GIGE-MEL-QA-001); not for distribution"
    echo "glib: ${GLIB_VERSION} sha256 ${GLIB_SHA256} (upstream release archive)"
    echo "aravis: ${ARAVIS_VERSION} sha256 ${ARAVIS_SHA256} (official release archive)"
    echo "compiler: $("$CC" --version | head -n 1)"
    echo "tsan runtime: ${tsan_runtime}"
    for library in libglib-2.0.so.0 libgio-2.0.so.0 libgobject-2.0.so.0 libgmodule-2.0.so.0 libaravis-0.8.so.0; do
        echo "$library $(sha256sum "$(readlink -f "$prefix/lib/$library")" | cut -d' ' -f1)"
    done
    # GIGE-MEL-QA-004 identity record (informational; the runner reads only
    # the library fingerprints and the runtime path above).
    echo "identity: glib source ${glib_source}"
    echo "identity: aravis source ${aravis_source}"
    echo "identity: cc $(command -v "$CC") ($("$CC" -dumpfullversion))"
    echo "identity: cxx $(command -v "$CXX") ($("$CXX" --version | head -n 1))"
    echo "identity: tsan runtime $(readlink -f "$tsan_runtime") sha256 $(sha256sum "$(readlink -f "$tsan_runtime")" | cut -d' ' -f1)"
    echo "identity: meson ${meson_version} ($(command -v meson))"
    echo "identity: ninja $(ninja --version)"
    echo "identity: pkg-config $(pkg-config --version)"
    echo "identity: host $(uname -srm); $(. /etc/os-release 2>/dev/null && echo "${PRETTY_NAME:-unknown}")"
    echo "identity: glib options ${GLIB_OPTIONS[*]}"
    echo "identity: aravis options ${ARAVIS_OPTIONS[*]}"
} > "$prefix/PROVENANCE.txt"
echo "provision_tsan_dependencies: instrumented GLib ${GLIB_VERSION} and Aravis ${ARAVIS_VERSION} in $prefix"
