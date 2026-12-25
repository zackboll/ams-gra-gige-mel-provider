#!/usr/bin/env python3
"""Qualify a staged, relocated native deployment.

The build must enable both install components. SDK runtime files are supplied
externally (ideally from a different prefix than used at configure time).
The host's default linker search must not resolve all required native SDKs;
the deliberately missing-runtime test uses that search with no overrides.
By default no native device is opened. --agreement-admission (DEPLOY-003)
additionally opens only the in-process controlled loopback wire fixture to
qualify version 3 Float32 agreement admission; it never enables acquisition.
With --timestamp-blocker it also exercises native acquisition and checks that
the ordinary installed provider rejects unqualified time (DEPLOY-004).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path


SOURCE = Path(__file__).resolve().parents[1]
ARAVIS = "libaravis-0.8.so.0"
PLEORA = "libPvBase.so.6.5"
GENAPI = "libGenApi_gcc48_v3_4.so"
FACTORIES = {"getAPI_Manager", "getControl", "getBuffer"}
PROVIDER_API = {"buffer_for", "control_for", "make_api_manager", "parse_camera_config", "provider_statistics"}
SDK_NAME = re.compile(r"^lib(?:aravis|glib-|gobject-|gio-|gmodule-|Pv[A-Z]|GenApi|GCBase)")
QUALIFICATION_NAME = "libgige_mel_provider_native_qualification.so"
QUALIFICATION_SYMBOL = "gige_mel_select_qualification_time"
TRACEABILITY_SOURCE = Path("docs/traceability")
TRACEABILITY_INSTALL = Path("share/doc/ams-gra-gige-mel-provider") / TRACEABILITY_SOURCE
TRACEABILITY_EVIDENCE_FILES = {"buffer.json", "channel.json", "control.json", "factories.json", "image.json"}
QUALIFICATION_EVIDENCE = "tests/native_qualification_consumer/main.cpp"
QUALIFICATION_EVIDENCE_JSON = json.dumps(QUALIFICATION_EVIDENCE).encode("ascii")


def check(condition: bool, reason: str) -> None:
    if not condition:
        raise RuntimeError(reason)


def run(*args: str | Path, env: dict[str, str], cwd: Path, failure: bool = False,
        show: bool = False) -> str:
    command = list(map(str, args))
    result = subprocess.run(command, capture_output=True, text=True, env=env, cwd=cwd, timeout=90)
    output = result.stdout + result.stderr
    if (result.returncode != 0) != failure or show:
        print(f"$ {' '.join(command)}\n{output}", flush=True)
    check(result.returncode == (1 if failure else 0), f"unexpected exit status {result.returncode}: {command[0]}")
    return output


def inventory(prefix: Path) -> set[Path]:
    return {path.relative_to(prefix) for path in prefix.rglob("*") if path.is_file() or path.is_symlink()}


def traceability_evidence_copy(prefix: Path, relative: Path, content: bytes) -> bool:
    if relative.parent != TRACEABILITY_INSTALL or relative.name not in TRACEABILITY_EVIDENCE_FILES:
        return False
    path = prefix / relative
    mode = path.lstat().st_mode
    if not stat.S_ISREG(mode) or mode & 0o111 or path.resolve() != prefix.resolve() / relative:
        return False
    if content != (SOURCE / TRACEABILITY_SOURCE / relative.name).read_bytes():
        return False
    # The docs validators check the source inventory. Here, allow only the
    # cited path value, and only if every literal occurrence is an evidence path.
    try:
        record = json.loads(content)
        if record["schema"] != 1:
            return False
        citations = sum(evidence["path"] == QUALIFICATION_EVIDENCE
                        for operation in record["operations"] for evidence in operation["evidence"])
    except (ValueError, TypeError, KeyError):
        return False
    return citations > 0 and citations == content.count(QUALIFICATION_EVIDENCE_JSON)


def reject_qualification_leaks(prefix: Path) -> None:
    forbidden = re.compile(rb"native_qualification|qualification_time|controlled_(?:two|mono16)_gvsp|controlled-profiles")
    for relative in sorted(inventory(prefix)):
        # Historical documentation may mention the test target. It is not a
        # package export, executable, header, or example configuration.
        if relative.is_relative_to("share/doc") and relative.suffix == ".md":
            continue
        path = prefix / relative
        check(not forbidden.search(os.fsencode(relative)) and
              (not path.is_symlink() or not forbidden.search(os.fsencode(path.readlink()))),
              f"qualification leakage: {relative}")
        content = path.read_bytes()
        if forbidden.search(content):
            if traceability_evidence_copy(prefix, relative, content):
                content = content.replace(QUALIFICATION_EVIDENCE_JSON, b"")
            check(not forbidden.search(content), f"qualification leakage: {relative}")


def exports(binary: Path, env: dict[str, str], cwd: Path) -> set[str]:
    output = run("nm", "-D", "--defined-only", "--format=posix", "--demangle", binary, env=env, cwd=cwd)
    return {line.rsplit(maxsplit=3)[0] for line in output.splitlines()}


def runtime_entries(output: str) -> dict[str, Path]:
    return {name: Path(path).resolve(strict=True) for name, path in
            re.findall(r"^\s*(\S+) => (/.+) \(0x[0-9a-f]+\)$", output, re.MULTILINE)}


def cache_values(build: Path) -> dict[str, str]:
    return dict(re.findall(r"^([A-Za-z_0-9]+):[A-Z]+=(.*)$", (build / "CMakeCache.txt").read_text(), re.MULTILINE))


def profile_tool_preflight(sandbox: list[str], work: Path, clean: dict[str, str], compiler: str) -> None:
    """Check system tools, CMake data, and C++ compile/link support in the sandbox."""
    run(*sandbox, "/bin/sh", "-ec", '''
        for tool in /usr/bin/cmake /usr/bin/ninja "$1"; do
            if [ ! -x "$tool" ]; then
                echo "Missing isolated profile build prerequisite: $tool" >&2; exit 1
            fi
            "$tool" --version || { echo "Cannot execute isolated profile build prerequisite: $tool" >&2; exit 1; }
        done
    ''', "profile-tool-preflight", compiler, env=clean, cwd=work, show=True)
    source = work / "tool-preflight-source"
    source.mkdir()
    (source / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.24)
project(profile_tool_preflight LANGUAGES CXX)
add_executable(profile_tool_preflight main.cpp)
set_target_properties(profile_tool_preflight PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
''')
    (source / "main.cpp").write_text('''#include <iostream>
int main() { std::cout << "C++20 compiler, standard library and linker available\\n"; }
''')
    build = work / "tool-preflight-build"
    run(*sandbox, "/usr/bin/cmake", "-S", source, "-B", build, "-G", "Ninja",
        "-DCMAKE_MAKE_PROGRAM=/usr/bin/ninja", f"-DCMAKE_CXX_COMPILER={compiler}", env=clean, cwd=work, show=True)
    run(*sandbox, "/usr/bin/cmake", "--build", build, env=clean, cwd=work, show=True)
    run(*sandbox, build / "profile_tool_preflight", env=clean, cwd=work, show=True)


def profile_authoring(build: Path, installed: Path, work: Path, clean: dict[str, str],
                      *, negatives: bool) -> Path:
    """Build a copied project against the SDK with checkout and build unmounted."""
    cache = cache_values(build)
    configuration = cache["CMAKE_BUILD_TYPE"]
    compiler = cache["CMAKE_CXX_COMPILER"]
    source = work / "standalone-source"
    shutil.copytree(SOURCE / "examples/installed_camera_profile", source)
    probe = work / "inspect-import.cmake"
    probe.write_text('''function(inspect_profile_import)
  foreach(prop TYPE IMPORTED_CONFIGURATIONS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_COMPILE_FEATURES
      INTERFACE_LINK_LIBRARIES INTERFACE_LINK_OPTIONS)
    get_target_property(value gige_mel::profile_sdk ${prop})
    file(APPEND "${CMAKE_BINARY_DIR}/profile-import.txt" "${prop}=${value}\\n")
  endforeach()
  file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/profile-archive.txt" CONTENT "$<TARGET_FILE:gige_mel::profile_sdk>\\n")
endfunction()
cmake_language(DEFER CALL inspect_profile_import)
''')
    # Only system tools, the copied project and installed package are visible.
    # A fresh /tmp and /proc prevent references back to the outer workspace.
    # The CI job provisions bwrap; local callers must also have user namespaces.
    check(not any(work.is_relative_to(root) for root in (SOURCE, build)), "sandbox scratch must be external")
    sandbox = ["bwrap", "--unshare-pid", "--unshare-net", "--die-with-parent",
               "--ro-bind", "/usr", "/usr", "--ro-bind", "/etc", "/etc",
               "--dev", "/dev", "--proc", "/proc", "--tmpfs", "/tmp"]
    for name in ("/bin", "/sbin", "/lib", "/lib64"):
        path = Path(name)
        if path.is_symlink():
            sandbox += ["--symlink", str(path.readlink()), name]
        elif path.exists():
            sandbox += ["--ro-bind", name, name]
    sandbox += ["--bind", str(work), str(work), "--chdir", str(work), "--clearenv",
                "--setenv", "PATH", "/usr/bin:/bin", "--setenv", "HOME", "/tmp", "--setenv", "LC_ALL", "C"]
    run(*sandbox, "/bin/sh", "-ec", 'for path; do test ! -e "$path"; done', "isolation", SOURCE, build,
        env=clean, cwd=work)
    print(f"PASS: source and build not visible in external configuration/compiler namespace: {SOURCE}, {build}")
    profile_tool_preflight(sandbox, work, clean, compiler)

    def compile_module(prefix: Path, label: str, *, flag: str = "", config: str = configuration,
                       expect_mismatch: bool = False) -> tuple[Path, bytes] | None:
        out = work / label
        run(*sandbox, "/usr/bin/cmake", "-S", source, "-B", out, "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=/usr/bin/ninja",
            f"-DCMAKE_PREFIX_PATH={prefix}", f"-DCMAKE_CXX_COMPILER={compiler}",
            f"-DCMAKE_BUILD_TYPE={config}", f"-DCMAKE_CXX_FLAGS={cache['CMAKE_CXX_FLAGS']}{flag}",
            f"-DCMAKE_CXX_FLAGS_{config.upper()}={cache.get('CMAKE_CXX_FLAGS_' + config.upper(), '')}",
            f"-DGIGE_MEL_SANITIZERS={cache['GIGE_MEL_SANITIZERS']}", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
            f"-DCMAKE_PROJECT_INCLUDE={probe}", env=clean, cwd=work, show=True)
        build_options = ("--verbose",) if expect_mismatch else ()
        output = run(*sandbox, "/usr/bin/cmake", "--build", out, "--parallel", "2", *build_options, env=clean, cwd=work,
                     failure=expect_mismatch, show=True)
        imported = (out / "profile-import.txt").read_text()
        archive = Path((out / "profile-archive.txt").read_text().strip())
        include = Path(re.search(r"^INTERFACE_INCLUDE_DIRECTORIES=(.+)$", imported, re.MULTILINE)[1])
        check("TYPE=STATIC_LIBRARY\n" in imported and "INTERFACE_COMPILE_FEATURES=cxx_std_20\n" in imported and
              "INTERFACE_LINK_LIBRARIES=value-NOTFOUND\n" in imported and "INTERFACE_LINK_OPTIONS=value-NOTFOUND\n" in imported and
              archive.resolve(strict=True).is_relative_to(prefix) and include.resolve(strict=True).is_relative_to(prefix),
              f"unexpected profile SDK imported target metadata:\n{imported}{archive}")
        module = out / "libdemo_mono_profile.so"
        if expect_mismatch:
            undefined = re.findall(r"^.*undefined (?:reference|(?:hidden )?symbol).*$", output, re.MULTILINE)
            check(re.search(r"^FAILED: (?:\[code=\d+\] )?libdemo_mono_profile\.so(?: |$)", output, re.MULTILINE) and
                  undefined and all("require_matching_profile_archive" in line for line in undefined) and not module.exists(),
                  f"{label}: expected archive identity link failure, not an unrelated build error")
            print(f"PASS: {label} rejected at link before module admission: {archive}")
            return None
        db = json.loads((out / "compile_commands.json").read_text())
        guard, = prefix.glob("**/cmake/GigeMelProfileSDK/profile_archive_match.cpp")
        check(sorted(Path(entry["file"]) for entry in db) == sorted([source / "profile.cpp", guard]),
              "compiled sources other than the example and installed archive guard")
        deps = run("/usr/bin/ninja", "-C", out, "-t", "deps", env=clean, cwd=work, show=True)
        commands = run("/usr/bin/ninja", "-C", out, "-t", "commands", "demo_mono_profile", env=clean, cwd=work, show=True)
        allowed = (source, out, include / "gige_mel", Path("/usr"), Path("/lib"), Path("/lib64"))
        dep_paths = [out / line.strip() for line in deps.splitlines() if line.startswith("    ")]
        check(all(path in (archive, guard) or any(path.is_relative_to(root) for root in allowed) for path in dep_paths) and
              include / "gige_mel/profile/profile_module.hpp" in dep_paths and
              out / "profile-identity/demo_mono_profile/profile_build_identity.hpp" in dep_paths and
              str(archive) in commands and not any(str(path) in commands + imported for path in (SOURCE, build)),
              "unexpected source/build/SDK/include or link dependency in standalone build")
        elf = run("readelf", "-d", module, env=clean, cwd=work, show=True)
        needs = re.findall(r"Shared library: \[([^\]]+)\]", elf)
        check(not re.search(r"\((RUNPATH|RPATH)\)", elf) and
              not any("/" in name or name.startswith("libgige") or SDK_NAME.match(name) for name in needs) and
              exports(module, clean, work) == {"gige_mel_camera_profile_module_v1"}, "unexpected module ELF contract")
        print(f"PASS: {label} CMake imports, compiler/include evidence, link and ELF\n{imported}ARCHIVE={archive}")
        identity = out / "profile-identity/demo_mono_profile/profile_build_identity.hpp"
        return module, identity.read_bytes()

    matched = compile_module(installed, "standalone-build")
    assert matched is not None
    module, identity = matched
    check(identity == (build / "profile-include/profile_build_identity.hpp").read_bytes(),
          "independently generated profile identity differs after relocation")
    print(f"PASS: independently derived matching identity SHA-256 {hashlib.sha256(identity).hexdigest()}; "
          f"module SHA-256 {hashlib.sha256(module.read_bytes()).hexdigest()}")
    if not negatives:
        return module
    # Use the identity CMake detected for the compiler that just built the
    # matching module, not the compiler driver's name (which may be a symlink).
    compiler_metadata, = (module.parent / "CMakeFiles").glob("*/CMakeCXXCompiler.cmake")
    compiler_id = re.search(r'^set\(CMAKE_CXX_COMPILER_ID "([^"]+)"\)$', compiler_metadata.read_text(), re.MULTILINE)
    check(compiler_id is not None, "CMake did not record the standalone C++ compiler ID")
    mismatch_flags = {"GNU": "-fabi-version=11", "Clang": "-fno-aligned-allocation"}
    compiler_name = compiler_id[1]
    check(compiler_name in mismatch_flags, f"no archive mismatch control flag for CMake compiler ID {compiler_name}")
    flag = mismatch_flags[compiler_name]
    print(f"Standalone flag mismatch control: CMake compiler ID {compiler_name}, option {flag}", flush=True)
    compile_module(installed, "standalone-flags-mismatch", flag=f" {flag}", expect_mismatch=True)
    compile_module(installed, "standalone-config-mismatch", config="Debug" if configuration != "Debug" else "Release",
                   expect_mismatch=True)
    changed = work / "changed-closure"
    shutil.copytree(installed, changed, symlinks=True)
    header, = changed.glob("**/gige_mel/line_of_sight.hpp")
    with header.open("a") as file:
        file.write("\n// Qualification: different transitive interface header bytes.\n")
    compile_module(changed, "standalone-closure-mismatch", expect_mismatch=True)
    defects = work / "changed-static-defect-closure"
    shutil.copytree(installed, defects, symlinks=True)
    header, = defects.glob("**/gige_mel/static_defect_list.hpp")
    with header.open("a") as file:
        file.write("\n// Qualification: different static defect-list interface bytes.\n")
    compile_module(defects, "standalone-static-defect-closure-mismatch", expect_mismatch=True)
    unmarked = work / "archive-without-identity"
    shutil.copytree(installed, unmarked, symlinks=True)
    archive, = unmarked.glob("**/libgige_mel_profile_sdk.a")
    members = run("ar", "t", archive, env=clean, cwd=work).splitlines()
    marker, = (name for name in members if name.startswith("profile_archive_match.cpp."))
    run("ar", "d", archive, marker, env=clean, cwd=work)
    compile_module(unmarked, "standalone-archive-identity-missing", expect_mismatch=True)
    return module


def qualify(args: argparse.Namespace, work: Path) -> None:
    build = args.build.resolve(strict=True)
    stage = work / "stage"
    installed = work / "deployment"
    source = work / "consumer-source"
    consumer = work / "consumer-build"
    clean = {key: value for key, value in os.environ.items() if key not in {
        "CMAKE_PREFIX_PATH", "GigeMelProvider_DIR", "GigeMelProviderNative_DIR", "DESTDIR",
        "PKG_CONFIG_PATH", "PKG_CONFIG_LIBDIR", "GENICAM_ROOT_V3_4", "GENICAM_CACHE_V3_4",
        "GIGE_MEL_DEPLOYMENT_CONFIG", "LIBRARY_PATH", "CPATH", "CPLUS_INCLUDE_PATH",
    } and not key.startswith("LD_")}
    if args.profile_sdk_only:
        run("cmake", "--install", build, "--prefix", stage, env=clean, cwd=work)
        stage.rename(installed)
        reject_qualification_leaks(installed)
        profile_authoring(build, installed, work, clean, negatives=False)
        return
    runtime = clean.copy()
    sdk_paths = []
    expected = {}
    if args.aravis_library:
        lib = args.aravis_library.resolve(strict=True)
        sdk_paths.append(args.aravis_library.absolute().parent)
        expected[ARAVIS] = lib
    if args.pleora_root:
        root = args.pleora_root.resolve(strict=True)
        genicam = root / "lib/genicam"
        sdk_paths += [root / "lib", genicam / "bin/Linux64_x64"]
        runtime.update(GENICAM_ROOT_V3_4=str(genicam), GENICAM_CACHE_V3_4=str(work / "genicam-cache"))
        expected[PLEORA] = (sdk_paths[-2] / PLEORA).resolve(strict=True)
        expected[GENAPI] = (sdk_paths[-1] / GENAPI).resolve(strict=True)
    check(bool(sdk_paths), "specify an external runtime for each compiled adapter")
    check(all(not path.resolve().is_relative_to(build) for path in sdk_paths), "SDK runtime is in the provider build tree")
    runtime["LD_LIBRARY_PATH"] = os.pathsep.join(map(str, sdk_paths))

    def install(*options: str) -> None:
        run("cmake", "--install", build, "--prefix", stage, *options, env=clean, cwd=work)

    install()
    reject_qualification_leaks(stage)
    common_files = inventory(stage)
    install("--component", "NativeFactory")
    install("--component", "CognexProfile")
    stage.rename(installed)
    reject_qualification_leaks(installed)
    for example in sorted((SOURCE / "examples").glob("deployment*.json")):
        check(not re.search(r"qualification|test.clock", example.read_text()), f"qualification deployment example: {example}")
    libdir = Path(args.libdir)
    common = installed / libdir / "libgige_mel_provider.so"
    native = installed / libdir / "libgige_mel_provider_native.so"
    module = installed / libdir / "gige-mel/profiles/libcognex_cic_5000r.so"

    def provider_identity(library: Path, e: dict[str, str]) -> tuple[set[str], str]:
        soname = library.name + ".0"
        target = (library.parent / soname).readlink()
        check(library.readlink() == Path(soname) and target.parent == Path(".") and
              re.fullmatch(re.escape(library.name) + r"\.0\.\d+\.\d+", target.name) is not None and
              not (library.parent / target).is_symlink(), f"wrong version symlinks: {library}")
        elf = run("readelf", "-d", library, env=e, cwd=work, show=True)
        check(f"Library soname: [{soname}]" in elf and not re.search(r"\((RUNPATH|RPATH)\)", elf),
              f"incorrect installed SONAME or search path: {library}")
        needs = set(re.findall(r"Shared library: \[([^\]]+)\]", elf))
        check(all("/" not in name and "gige_mel_provider" not in name and "tsan" not in name for name in needs),
              f"unexpected provider, ThreadSanitizer or absolute dependency: {needs}")
        symbols = exports(library, e, work)
        check(FACTORIES <= symbols, f"missing MEL factory in {library}")
        print(f"nm: {library.name} factories: {', '.join(sorted(symbols & FACTORIES))}")
        if library == native:
            api = {match[1] for symbol in symbols - FACTORIES
                   if (match := re.match(r"^gige_mel::(\w+)\(", symbol))}
            check(api == PROVIDER_API and all(re.match(r"^gige_mel::(\w+)\(", symbol)
                                             for symbol in symbols - FACTORIES),
                  f"unexpected native exports: {sorted(symbols)}")
            print(f"nm: native defined exports: {', '.join(sorted(symbols))}")
        linkage = run("ldd", library, env=e, cwd=work, show=True)
        check("not found" not in linkage and str(build) not in linkage and str(stage) not in linkage,
              "unexpected/missing installed runtime dependency")
        return needs, linkage

    common_needs, common_ldd = provider_identity(common, clean)
    check(not any(SDK_NAME.match(name) for name in common_needs | runtime_entries(common_ldd).keys()),
          "common provider depends on camera SDK libraries")
    native_needs, native_ldd = provider_identity(native, runtime)
    qualification = build / QUALIFICATION_NAME
    if qualification.is_file():
        check(exports(qualification, runtime, work) == exports(native, runtime, work) | {QUALIFICATION_SYMBOL},
              "unexpected qualification exports")
        elf = run("readelf", "-d", qualification, env=runtime, cwd=work, show=True)
        check(f"Library soname: [{QUALIFICATION_NAME}.0]" in elf and f"Shared library: [{ARAVIS}]" in elf and
              not re.search(r"Shared library: \[libgige_mel", elf), "incorrect qualification artifact identity")
        ordinary = run("ninja", "-C", build, "-t", "commands", "gige_mel_provider_native", env=clean, cwd=work)
        qualified = run("ninja", "-C", build, "-t", "commands", "gige_mel_provider_native_qualification", env=clean, cwd=work)
        check("GIGE_MEL_NATIVE_QUALIFICATION_TIME" not in ordinary and "native_qualification_time.cpp" not in ordinary and
              "GIGE_MEL_NATIVE_QUALIFICATION_TIME" in qualified and "native_qualification_time.cpp" in qualified,
              "qualification source not confined to the qualification build graph")
        # Inject even a renamed DSO, to prove that filename checks alone are
        # not what rejects an accidental installation.
        mutation = work / "isolation-negative"
        mutation.mkdir()
        shutil.copyfile(qualification, mutation / "ordinary-looking.so")
        try:
            reject_qualification_leaks(mutation)
        except RuntimeError as error:
            check(str(error) == "qualification leakage: ordinary-looking.so", str(error))
        else:
            raise RuntimeError("renamed qualification artifact escaped production isolation check")
        (mutation / "ordinary-looking.so").unlink()
        (mutation / "config.json").write_text('{"qualification_time": true}')
        try:
            reject_qualification_leaks(mutation)
        except RuntimeError as error:
            check(str(error) == "qualification leakage: config.json", str(error))
        else:
            raise RuntimeError("qualification configuration escaped production isolation check")
        print(f"PASS: qualification ELF, build graph, normal installation, artifact/configuration negative controls; "
              f"SHA-256 {hashlib.sha256(qualification.read_bytes()).hexdigest()}")
    for soname in (ARAVIS, PLEORA):
        check((soname in native_needs) == (soname in expected), f"unexpected compiled runtime: {soname}")
    resolved = runtime_entries(native_ldd)
    check(not any("tsan" in name for name in resolved), "ThreadSanitizer runtime resolved in deployment")
    for name, path in expected.items():
        check(resolved.get(name) == path, f"wrong runtime resolved for {name}: {resolved.get(name)}")
        print(f"Resolved {name}: {path} SHA-256 {hashlib.sha256(path.read_bytes()).hexdigest()}")
    for name, path in resolved.items():
        if name.startswith(("libPv", "libGenApi", "libGCBase")):
            check(args.pleora_root is not None and path.is_relative_to(args.pleora_root.resolve()),
                  f"mixed Pleora/GenApi runtime: {path}")

    native_files = {path.relative_to(installed) for path in native.parent.glob(native.name + "*")}
    package = libdir / "cmake/GigeMelProviderNative"
    package_files = {path.relative_to(installed) for path in (installed / package).glob("*.cmake")}
    package_names = {path.name for path in package_files}
    check(len(native_files) == 3 and len(package_names) == 4 and
          {"GigeMelProviderNativeConfig.cmake", "GigeMelProviderNativeConfigVersion.cmake",
           "GigeMelProviderNativeTargets.cmake"} <= package_names and
          any(name.startswith("GigeMelProviderNativeTargets-") for name in package_names),
          "wrong native component layout")
    added = native_files | package_files | {module.relative_to(installed)}
    check(not common_files & added and inventory(installed) == common_files | added,
          "unexpected component files or native runtime in default install")
    check(not any(SDK_NAME.match(path.name) or path.name == "arv.h" or "native" in path.name
                  for path in common_files if not path.is_relative_to(Path("share/doc"))),
          "SDK or native artifact in the common install")
    for path in (installed / libdir / "cmake").rglob("*.cmake"):
        content = path.read_text()
        check(not any(str(root) in content for root in (build, SOURCE, stage, *sdk_paths)) and
              not re.search(r"PkgConfig|libaravis|libPv|libGenApi", content), f"SDK/build path leaked in {path}")
    module_elf = run("readelf", "-d", module, env=clean, cwd=work, show=True)
    check(not re.search(r"\((RUNPATH|RPATH)\)|Shared library: \[(?:/|libgige|libaravis|libPv)", module_elf) and
          exports(module, clean, work) == {"gige_mel_camera_profile_module_v1"}, "wrong installed module linkage/exports")

    shutil.copytree(SOURCE / "examples/installed_consumer", source)
    run("cmake", "-S", source, "-B", consumer, "-G", "Ninja", f"-DCMAKE_PREFIX_PATH={installed}",
        "-DGIGE_MEL_DYNAMIC_ONLY=ON", "-DGIGE_MEL_REQUIRE_NATIVE_PACKAGE=ON", env=clean, cwd=work)
    check(Path((consumer / "native-location.txt").read_text().strip()).resolve() == native.resolve(),
          "native imported target does not refer to relocated library")
    cache = (consumer / "CMakeCache.txt").read_text()
    check(not re.search(r"^(?!//|#)[^:\n]*(?:pkgconfig|pkg_config|aravis|pleora|genapi|glib)[^:\n]*:",
                        cache, re.IGNORECASE | re.MULTILINE), "consumer package searched for a camera SDK")
    run("cmake", "--build", consumer, "--parallel", "2", env=clean, cwd=work)
    exe = consumer / "capture_dynamic"
    dependencies = run("readelf", "-d", exe, env=clean, cwd=work)
    check(not re.search(r"gige_mel_provider|\((RUNPATH|RPATH)\)", dependencies),
          "consumer is not independent of the provider and its search path")

    def row(name: str, adapter: str, profile: str, device: str, **extra: str) -> dict[str, str]:
        return dict(instance=name, backend=adapter, profile=profile, device_id=device, **extra)

    config = work / "deploy.json"
    rows = [row("test", "synthetic", "mono_free_running_v1", "synthetic-0"),
            row("unavailable", "uncompiled", "mono_free_running_v1", "OFFLINE_ONLY")]
    for adapter in ("aravis", "pleora"):
        rows += [row(adapter, adapter, "mono_free_running_v1", "OFFLINE_ONLY"),
                 row(adapter + "-cognex", adapter, "cognex_cic_5000r_v1", "OFFLINE_ONLY", profile_module=str(module)),
                 row(adapter + "-wrong", adapter, "different_profile", "OFFLINE_ONLY", profile_module=str(module)),
                 row(adapter + "-stale", adapter, "cognex_cic_5000r_v1", "OFFLINE_ONLY",
                     profile_module=str(stage / module.relative_to(installed)))]
    config.write_text(json.dumps(dict(schema="gige-mel.deployment", version=2, instances=rows)))
    clean["GIGE_MEL_DEPLOYMENT_CONFIG"] = runtime["GIGE_MEL_DEPLOYMENT_CONFIG"] = str(config)
    for name, mode in (("synthetic", "capture-synthetic"), ("test", "capture-synthetic"),
                       ("aravis", "reject"), ("aravis-cognex", "reject"),
                       ("pleora", "reject"), ("pleora-cognex", "reject")):
        run(exe, common, name, mode, env=clean, cwd=work, show=True)
    run(exe, native, "test", "capture-synthetic", env=runtime, cwd=work, show=True)
    run(exe, native, "unavailable", "reject", env=runtime, cwd=work, show=True)
    for adapter, enabled in (("aravis", bool(args.aravis_library)), ("pleora", bool(args.pleora_root))):
        mode = "offline" if enabled else "reject"
        run(exe, native, adapter, mode, env=runtime, cwd=work, show=True)
        traced = run(exe, native, adapter + "-cognex", mode, env=dict(runtime, LD_DEBUG="libs"), cwd=work)
        print("\n".join(line for line in traced.splitlines() if line.startswith(("Resolved", "Selected", "Rejected"))))
        check(str(build) not in traced and str(stage) not in traced, "loader used original build/stage artifacts")
        initialized = {Path(name).resolve() for name in re.findall(r"calling init:\s*(/[^\n]+)", traced)}
        check(native.resolve() in initialized and common.resolve() not in initialized and
              set(expected.values()) <= initialized and (module.resolve() in initialized) == enabled,
              "unexpected loader identities for provider, profile or SDKs")
        print(f"LD_DEBUG {adapter}-cognex: " + ", ".join(str(path) for path in
              sorted(initialized & ({native.resolve(), module.resolve()} | set(expected.values())))))
        for suffix in ("-wrong", "-stale"):
            run(exe, native, adapter + suffix, "reject", env=runtime, cwd=work, show=True)

    if args.agreement_admission:
        # GIGE-MEL-DEPLOY-003: a standalone consumer built against the relocated
        # prefix initializes the relocated native DSO from version 3 files over
        # the controlled loopback wire fixture. The test-only modules are built
        # here, outside the install, and never packaged. Admission only.
        check(bool(args.aravis_library), "--agreement-admission requires --aravis-library")
        # Matched-C++ identity: configure the test-only modules with exactly the
        # provider build's compiler, configuration, flags and sanitizer setting.
        cache = cache_values(build)
        configuration = cache.get("CMAKE_BUILD_TYPE", "")
        profiles = work / "controlled-profiles"
        run("cmake", "-S", SOURCE / "tests/controlled_profile_module", "-B", profiles, "-G", "Ninja",
            f"-DGIGE_MEL_SOURCE_ROOT={SOURCE}", f"-DCMAKE_CXX_COMPILER={cache['CMAKE_CXX_COMPILER']}",
            f"-DCMAKE_BUILD_TYPE={configuration}", f"-DCMAKE_CXX_FLAGS={cache.get('CMAKE_CXX_FLAGS', '')}",
            f"-DCMAKE_CXX_FLAGS_{configuration.upper()}={cache.get('CMAKE_CXX_FLAGS_' + configuration.upper(), '')}",
            f"-DGIGE_MEL_SANITIZERS={cache.get('GIGE_MEL_SANITIZERS', '')}", env=clean, cwd=work)
        run("cmake", "--build", profiles, "--parallel", "2", env=clean, cwd=work)
        agreement_source, agreement_build = work / "agreement-source", work / "agreement-build"
        shutil.copytree(SOURCE / "tests/native_agreement_consumer", agreement_source)
        run("cmake", "-S", agreement_source, "-B", agreement_build, "-G", "Ninja", f"-DCMAKE_PREFIX_PATH={installed}",
            f"-DGIGE_MEL_SOURCE_ROOT={SOURCE}", env=clean, cwd=work)
        run("cmake", "--build", agreement_build, "--parallel", "2", env=clean, cwd=work)
        agreement = agreement_build / "native_agreement_consumer"
        linkage = run("readelf", "-d", agreement, env=clean, cwd=work)
        check(not re.search(r"gige_mel_provider|libaravis|\((RUNPATH|RPATH)\)", linkage),
              "agreement consumer is not independent of the provider and SDK")
        traced = run(agreement, native, profiles, env=dict(runtime, LD_DEBUG="libs"), cwd=work)
        print("\n".join(line for line in traced.splitlines()
                        if line.startswith(("Resolved", "Loaded", "Mapped", "PASS", "  ", "DEPLOY003"))))
        check("DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE" in traced, "native agreement admission did not complete")
        check(str(build) not in traced and str(stage) not in traced and "libgige_mel_provider.so" not in traced,
              "agreement consumer loaded an original build/stage or common provider")
        initialized = {Path(name).resolve() for name in re.findall(r"calling init:\s*(/[^\n]+)", traced)}
        check(native.resolve() in initialized and set(expected.values()) <= initialized and
              (profiles / "libcontrolled_two_gvsp_profile.so").resolve() in initialized,
              "unexpected loader identities for the agreement consumer")
        print("LD_DEBUG agreement consumer: " + ", ".join(sorted(str(path) for path in initialized
              if path == native.resolve() or path in expected.values() or path.is_relative_to(profiles))))
        if args.timestamp_blocker:
            repro_build = work / "blocker-build"
            run("cmake", "-S", SOURCE / "tests/repro/native_factory_image_timestamp", "-B", repro_build, "-G", "Ninja",
                f"-DCMAKE_PREFIX_PATH={installed}", env=clean, cwd=work)
            run("cmake", "--build", repro_build, "--parallel", "2", env=clean, cwd=work)
            traced = run(repro_build / "native_factory_image_timestamp_repro", native, profiles, expected[ARAVIS],
                         env=dict(runtime, LD_DEBUG="libs"), cwd=work)
            check(traced.count("BLOCKER OBSERVED") == 4 and "DEPLOY004_TIMESTAMP_BLOCKER_CONFIRMED" in traced and
                  str(build) not in traced and QUALIFICATION_NAME not in traced,
                  "relocated production publication did not reproduce DEPLOY-004")
            print("\n".join(line for line in traced.splitlines() if line.startswith(("Provider:", "Aravis:", "BLOCKER", "DEPLOY004"))))

    if args.installed_profile:
        module = profile_authoring(build, installed, work, clean, negatives=True)
        witness_source = work / "witness-source"
        shutil.copytree(SOURCE / "tests/installed_profile_consumer", witness_source / "consumer")
        (witness_source / "support").mkdir()
        for name in ("aravis_multistream_wire.cpp", "aravis_multistream_wire.hpp", "deployment_fixture.hpp", "float32_bits.hpp"):
            shutil.copyfile(SOURCE / "tests/support" / name, witness_source / "support" / name)
        witness_build = work / "witness-build"
        run("cmake", "-S", witness_source / "consumer", "-B", witness_build, "-G", "Ninja",
            f"-DCMAKE_PREFIX_PATH={installed}", env=clean, cwd=work)
        run("cmake", "--build", witness_build, "--parallel", "2", env=clean, cwd=work, show=True)
        witness = witness_build / "installed_profile_consumer"
        linkage = run("readelf", "-d", witness, env=clean, cwd=work)
        check(not re.search(r"gige_mel_provider|libaravis|\((RUNPATH|RPATH)\)", linkage),
              "profile witness depends on provider/SDK or embedded paths")
        traced = run(witness, native, module, env=dict(runtime, LD_DEBUG="libs"), cwd=work)
        print("\n".join(line for line in traced.splitlines() if re.match(r"^(PASS|INTEGRATE001|gige-mel)", line)))
        initialized = {Path(path).resolve() for path in re.findall(r"calling init:\s*(/[^\n]+)", traced)}
        required = {native.resolve(), module.resolve(), *expected.values()}
        foreign = initialized - required
        check(required <= initialized and common.resolve() not in initialized and
              not any(path.is_relative_to(root) for path in foreign for root in (build, SOURCE, stage)) and
              QUALIFICATION_NAME not in traced,
              f"unexpected installed profile loader identities: missing={required - initialized}, initialized={initialized}")
        print("LD_DEBUG installed profile: " + ", ".join(map(str, sorted(required))))
        check(traced.count("could not admit the selected deployment profile module") == 1 and
              "deployment profile module ID does not match the selected profile" in traced and
              "external deployment profiles cannot replace a built-in profile" in traced and
              "Expected the InstalledProfileDemo model" in traced and "TriggerMode is 'On'" in traced and
              "INTEGRATE001_INSTALLED_FACTORY_COMPLETE" in traced, "unexpected installed profile selection/admission result")
        print(f"PASS: relocated native factory and independent modules (provider SHA-256 {hashlib.sha256(native.read_bytes()).hexdigest()})")

    # dlopen must fail, before factory lookup (even synthetic), without the
    # explicit SDK environment. A loader error is not a fallback path.
    missing = run(exe, native, "test", "capture-synthetic", env=clean, cwd=work, failure=True, show=True)
    sdk_missing = any(soname in missing for soname in expected) or (
        args.pleora_root is not None and re.search(r"lib(?:Pv[A-Z]|GenApi|GCBase)\w*", missing))
    check("cannot open shared object file" in missing and bool(sdk_missing) and
          "Resolved all factories" not in missing, "expected missing SDK at dlopen, not a factory failure")
    scope = "native admission and publication rejection" if args.timestamp_blocker or args.installed_profile else \
        "offline native selection only"
    print(f"PASS: relocated native deployment and common isolation ({scope})")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--libdir", default="lib", help="provider CMAKE_INSTALL_LIBDIR")
    parser.add_argument("--aravis-library", type=Path, help="external libaravis-0.8.so.0")
    parser.add_argument("--pleora-root", type=Path, help="external licensed eBUS SDK root")
    parser.add_argument("--agreement-admission", action="store_true",
                        help="also build matched test-only controlled modules and qualify version 3 "
                             "Float32 agreement admission through the relocated native factory (DEPLOY-003)")
    parser.add_argument("--timestamp-blocker", action="store_true",
                        help="also reproduce the relocated production DEPLOY-004 blocker using the loopback fixture")
    parser.add_argument("--installed-profile", action="store_true",
                        help="qualify sandboxed installed-profile authoring and ordinary Aravis factory integration")
    parser.add_argument("--profile-sdk-only", action="store_true",
                        help="only build the standalone example against a relocated SDK-free install")
    parser.add_argument("--work", type=Path, help="retain evidence and artifacts in this new external directory")
    args = parser.parse_args()
    if args.timestamp_blocker and not args.agreement_admission:
        parser.error("--timestamp-blocker requires --agreement-admission")
    if args.installed_profile and (not args.aravis_library or args.profile_sdk_only):
        parser.error("--installed-profile requires --aravis-library and native installation")
    try:
        if args.work:
            args.work.mkdir()
            qualify(args, args.work.resolve())
        else:
            with tempfile.TemporaryDirectory(prefix="gige-mel-native-install-") as directory:
                qualify(args, Path(directory))
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())