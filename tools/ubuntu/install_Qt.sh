#!/usr/bin/env bash
# Build a native Ubuntu Qt SDK; Qt is static by default, system libraries may be shared.
# See README.md for scope, optional dependencies, and project setup.
set -Eeuo pipefail
trap 'printf "ERROR: line %s: %s\n" "$LINENO" "$BASH_COMMAND" >&2' ERR

script_dir=$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd -P)
cross=false
if [[ ${BASH_SOURCE[1]:-} == *install_windows.sh || ${QT_SDK_EMBEDDED_TARGET:-} == Win64 ]]; then cross=true; fi
deps_only=false
install_host=false
archive=
out=
version=6.12.1
build_type=Static
qt_root=${HOME}/Qt
jobs=${JOBS:-}
install_deps=true
creator=false
accept_license=false
with_webengine=false
extra_configure=()
usage() {
    cat <<'HELP'
Usage: install_Qt.sh or install_windows.sh [options] [-- extra Qt configure arguments]
  --version VERSION     Qt 6 release tag (default: 6.12.1; optional v prefix)
  --shared              Build shared release libraries instead of static
  --root PATH           SDK parent (default: $HOME/Qt)
  --jobs N              Parallel jobs (default: all available logical CPUs)
  --no-deps             Do not run apt (dependencies must already be installed)
  --deps-only           Install host prerequisites only
  --from-package FILE   Install a trusted SDK archive without compiling Qt
  --package-out DIR     Output directory (default: SDK packages/)
  --install-host        Cross only: install matching native Qt if missing
  --creator             Also install Ubuntu's Qt Creator package
  --with-webengine      Include WebEngine/PDF sources (shared builds only)
  -y, --accept-license  Accept Qt's open-source license without configure prompt
  -h, --help            Show help
After verification, interactive runs offer to delete build and source separately.
Press Enter to delete or enter N to keep a directory. Unattended runs delete both.
Changed configuration requires a new --root or manual relocation of the old build.
HELP
}
die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }
while (($#)); do
    case "$1" in
        --version|--root|--jobs|--from-package|--package-out)
            (($# >= 2)) || die "Missing value for $1"
            case "$1" in
                --version) version=${2#v} ;;
                --root) qt_root=$2 ;;
                --from-package) archive=$(realpath "$2") ;;
                --package-out) out=$2 ;;
                --jobs) jobs=$2 ;;
            esac
            shift 2 ;;
        --shared) build_type=Shared; shift ;;
        --deps-only) deps_only=true; shift ;;
        --install-host) install_host=true; shift ;;
        --no-deps) install_deps=false; shift ;;
        --creator) creator=true; shift ;;
        --with-webengine) with_webengine=true; shift ;;
        -y|--accept-license) accept_license=true; shift ;;
        -h|--help) usage; exit 0 ;;
        --) shift; extra_configure=("$@"); break ;;
        *) die "Unknown option: $1 (use --help)" ;;
    esac
done
[[ $version =~ ^6\.[0-9]+\.[0-9]+$ ]] || die 'Expected a Qt 6 release such as 6.12.1'
[[ -z $jobs || $jobs =~ ^[1-9][0-9]*$ ]] || die '--jobs must be a positive integer'
[[ $qt_root = /* && $qt_root != / ]] || die '--root must be an absolute directory other than /'
if [[ $build_type = Static ]] && $with_webengine; then
    die 'Qt WebEngine does not support static builds; use --shared --with-webengine'
fi
((EUID != 0)) || die 'Run as a normal user; only package installation uses sudo'
if $cross && { $with_webengine || $creator; }; then die 'WebEngine and Creator are native-only options'; fi
if ! $accept_license && ! $deps_only && [[ -z $archive && ! -t 0 ]]; then
    die 'Noninteractive builds require --accept-license after reviewing the Qt licenses'
fi

# Explicit package names: no shell/apt wildcards and no unrelated system upgrade.
if $install_deps; then
    command -v apt-get >/dev/null || die 'apt-get is required; use --no-deps on other distributions'
    sudo apt-get update
    packages=(
        build-essential cmake ninja-build git perl python3 python3-html5lib
        bison flex gperf pkg-config clang libclang-dev llvm-dev ca-certificates
        libfontconfig1-dev libfreetype-dev libgtk-3-dev libatspi2.0-dev
        libx11-dev libx11-xcb-dev libxext-dev libxfixes-dev libxi-dev libxrender-dev
        libxrandr-dev libxcursor-dev libxss-dev libxtst-dev
        libxcb1-dev libxcb-cursor-dev libxcb-glx0-dev libxcb-keysyms1-dev
        libxcb-image0-dev libxcb-shm0-dev libxcb-icccm4-dev libxcb-sync-dev
        libxcb-xfixes0-dev libxcb-shape0-dev libxcb-randr0-dev libxcb-render0-dev
        libxcb-render-util0-dev libxcb-util-dev libxcb-xinerama0-dev libxcb-xkb-dev
        libxkbcommon-dev libxkbcommon-x11-dev libsm-dev libice-dev
        libgl-dev libegl-dev libglu1-mesa-dev libgbm-dev libdrm-dev libvulkan-dev
        libwayland-dev wayland-protocols libinput-dev libudev-dev libmtdev-dev
        libssl-dev libdbus-1-dev libicu-dev libglib2.0-dev zlib1g-dev
        libjpeg-dev libpng-dev libtiff-dev libwebp-dev libmng-dev
        libharfbuzz-dev libdouble-conversion-dev libpcre2-dev libzstd-dev
        libsqlite3-dev libpq-dev default-libmysqlclient-dev unixodbc-dev
        libasound2-dev libpulse-dev libsndfile1-dev libpipewire-0.3-dev
        libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libavcodec-dev
        libavformat-dev libavutil-dev libswresample-dev libswscale-dev
        libbluetooth-dev libpcsclite-dev libusb-1.0-0-dev
        libspeechd-dev flite1-dev libhunspell-dev libprotobuf-dev
        protobuf-compiler libgrpc++-dev protobuf-compiler-grpc
    )
    if $with_webengine; then
        packages+=(nodejs libnss3-dev libnspr4-dev libxcomposite-dev libxcursor-dev
            libxdamage-dev libxrandr-dev libxshmfence-dev libxss-dev libxtst-dev
            libxkbfile-dev libcups2-dev libcap-dev libpci-dev)
    fi
    if $creator; then packages+=(qtcreator); fi
    if $cross; then
        packages=(mingw-w64 build-essential cmake ninja-build git perl python3 python3-html5lib
            bison flex gperf pkg-config ca-certificates)
    fi
    packages+=(zstd xz-utils)
    sudo apt-get install -y "${packages[@]}"
elif $creator; then
    die '--creator requires package installation; remove --no-deps'
fi
if $cross; then
    # Ubuntu alternatives often default to win32 threads. Select POSIX explicitly.
    x86_64-w64-mingw32-g++-posix -v 2>&1 | grep 'Thread model: posix' ||
        die 'Install the POSIX-thread MinGW-w64 x64 compiler'
fi
if $deps_only; then exit 0; fi
for tool in cmake ninja git perl python3 pkg-config c++; do
    command -v "$tool" >/dev/null || die "Missing build tool: $tool"
done
if [[ -z $jobs ]]; then
    jobs=$(nproc)
fi
sdk_root="$qt_root/$build_type/v$version"
platform=Linux-x64
if $cross; then
    sdk_root="$qt_root/Win64-$build_type/v$version"
    platform=Win64Cross-LinuxHost
fi
mkdir -p "$sdk_root"
sdk_root=$(cd "$sdk_root" && pwd -P)
src_dir="$sdk_root/src"
build_dir="$sdk_root/build"
install_dir="$sdk_root/install"
# Serialize runs targeting the same SDK (flock comes with Ubuntu's util-linux).
exec 9>"$sdk_root/.installer.lock"
flock -n 9 || die "Another installer is using $sdk_root"
mkdir -p "$sdk_root/logs"
exec > >(tee -a "$sdk_root/logs/install-$(date +%Y%m%d-%H%M%S).log") 2>&1
from_package=$archive
if [[ -n $archive && -e $install_dir ]]; then die "Move existing $install_dir aside before importing"; fi
build_sdk() {
    printf 'Building Qt %s (%s), jobs=%s, prefix=%s\n' "$version" "$build_type" "$jobs" "$install_dir"

    if [[ ! -e $src_dir ]]; then
        git clone --branch "v$version" --single-branch https://code.qt.io/qt/qt5.git "$src_dir"
    fi
    [[ -e $src_dir/.git ]] || die "Source directory is not a Git checkout: $src_dir (relocate it and retry)"
    # Never reset, clean, or force-switch a user's sources.
    actual_commit=$(git -C "$src_dir" rev-parse HEAD)
    expected_commit=$(git -C "$src_dir" rev-parse "refs/tags/v$version^{commit}")
    [[ $actual_commit = "$expected_commit" ]] || die 'Source HEAD differs from requested tag; use a separate --root'
    [[ -z $(git -C "$src_dir" status --porcelain --untracked-files=no --ignore-submodules=all) ]] || die 'Tracked source files have local changes'
    # Check existing submodules before initialization can update their worktrees.
    [[ -z $(git -C "$src_dir" submodule foreach --quiet --recursive 'git status --porcelain --untracked-files=no') ]] || die 'Submodules have tracked local modifications'
    # all includes add-ons and preview/deprecated modules omitted by default.
    subset=all
    if $cross && grep -q 'submodule "qtwayland"' "$src_dir/.gitmodules"; then subset+=,-qtwayland; fi
    if ! $with_webengine; then subset+=,-qtwebengine; fi
    # -f is required by Qt for repeat initialization, including interrupted runs.
    # Reject changed checked-out commits before asking its initializer to proceed.
    if git -C "$src_dir" submodule status --recursive | grep -Eq '^[+U]'; then
        die 'Existing submodules differ from release commits or have conflicts'
    fi
    (cd "$src_dir" && ./init-repository -f --module-subset="$subset")
    git -C "$src_dir" submodule status --recursive > "$sdk_root/source-modules.txt"
    if grep -Eq '^[+U]' "$sdk_root/source-modules.txt"; then
        die 'Submodules differ from release commits or have conflicts; inspect source-modules.txt'
    fi
    [[ -z $(git -C "$src_dir" submodule foreach --quiet --recursive 'git status --porcelain --untracked-files=no') ]] || die 'Submodules have tracked local modifications'

    flags=(-release -opensource -prefix "$install_dir" -nomake examples -nomake tests)
    if [[ $build_type = Static ]]; then flags+=(-static); else flags+=(-shared); fi
    if $accept_license; then flags+=(-confirm-license); fi
    if ! $with_webengine; then flags+=(-skip qtwebengine); fi
    if $cross; then
        host=
        for kind in Static Shared; do
            candidate="$qt_root/$kind/v$version/install"
            if [[ -x $candidate/libexec/moc && -f $candidate/lib/cmake/Qt6/Qt6Config.cmake ]] &&
                [[ $("$candidate/libexec/moc" -v 2>&1) == "moc $version" ]]; then
                host=$candidate
                break
            fi
        done
        if [[ -z $host ]] && $install_host; then
            native_args=(--root "$qt_root" --version "$version" --jobs "$jobs")
            if $accept_license; then native_args+=(-y); fi
            if ! $install_deps; then native_args+=(--no-deps); fi
            bash "$script_dir/install_Qt.sh" "${native_args[@]}"
            host="$qt_root/Static/v$version/install"
        fi
        if [[ -z $host ]]; then
            host="$sdk_root/host-tools"
            host_flags=(-release -opensource -prefix "$host" -nomake examples -nomake tests
                -no-gui -no-opengl -no-dbus -no-feature-icu)
            if $accept_license; then host_flags+=(-confirm-license); fi
            mkdir -p "$build_dir/host"
            (cd "$build_dir/host" && "$src_dir/qtbase/configure" "${host_flags[@]}")
            cmake --build "$build_dir/host" --parallel "$jobs"
            cmake --install "$build_dir/host"
        fi
        flags+=(-qt-host-path "$host" -xplatform win32-g++ -schannel -no-openssl
            -qt-zlib -qt-libpng -qt-libjpeg -qt-freetype -qt-harfbuzz -qt-pcre)
        # Keep configure options before the single CMake argument separator.
        for ((i=0; i<${#extra_configure[@]}; ++i)); do
            if [[ ${extra_configure[i]} == -- ]]; then break; fi
            flags+=("${extra_configure[i]}")
        done
        flags+=(-- "-DCMAKE_TOOLCHAIN_FILE=$script_dir/toolchain-mingw64.cmake" -DQT_BUILD_TOOLS_WHEN_CROSSCOMPILING=ON)
        if ((i < ${#extra_configure[@]})); then flags+=("${extra_configure[@]:i+1}"); fi
        toolchain_id="$(sha256sum "$script_dir/toolchain-mingw64.cmake") $(x86_64-w64-mingw32-g++-posix --version)"
    else
        flags+=(-xcb -openssl-runtime "${extra_configure[@]}")
    fi
    mkdir -p "$build_dir"
    # Refuse stale cache reuse when source/configuration/toolchain inputs change.
    request=$(printf '%s\n'  'installer-schema=3' "${toolchain_id:-}" "$actual_commit" "$subset" "${flags[@]}" \
        "CC=${CC:-}" "CXX=${CXX:-}" "CFLAGS=${CFLAGS:-}" "CXXFLAGS=${CXXFLAGS:-}" \
        "LDFLAGS=${LDFLAGS:-}" "PATH=$PATH" "CMAKE_PREFIX_PATH=${CMAKE_PREFIX_PATH:-}" \
        "PKG_CONFIG_PATH=${PKG_CONFIG_PATH:-}" "$(cmake --version)" "$(c++ --version)" | sha256sum)
    if [[ -f $build_dir/CMakeCache.txt || -f $build_dir/.installer-request ]]; then
        [[ -f $build_dir/.installer-request && $(cat "$build_dir/.installer-request") = "$request" ]] ||
            die "Build configuration changed or cache is from an older installer. Relocate $build_dir (and use a fresh install prefix) or choose another --root."
    elif [[ -e $install_dir ]]; then
        [[ -f $sdk_root/.installed-request && $(cat "$sdk_root/.installed-request") = "$request" ]] ||
            die 'Existing install has no matching build record. Choose another --root or relocate the old install.'
    fi
    # Always configure/build/install: CMake/Ninja handle incremental work and interrupted runs.
    printf '%s\n' "$request" > "$build_dir/.installer-request"
    (cd "$build_dir" && "$src_dir/configure" "${flags[@]}")
    cmake --build "$build_dir" --parallel "$jobs"
}
if [[ -z $archive ]]; then build_sdk; fi

# Staging is private to this locked SDK. Never merge two different SDKs.
stage="$sdk_root/stage"
[[ ! -e $stage && ! -L $stage ]] || die "Inspect and relocate stale staging directory $stage"
mkdir "$stage"
cleanup_stage() {
    if [[ -d $stage/previous ]]; then
        if [[ -e $install_dir ]]; then mv "$install_dir" "$stage/failed" || return; fi
        mv "$stage/previous" "$install_dir" || return
    elif [[ -f $stage/publishing && -d $install_dir ]]; then
        mv "$install_dir" "$stage/failed" || return
    fi
    rm -rf -- "$stage"
}
trap cleanup_stage EXIT
if [[ -z $archive ]]; then
    cmake --install "$build_dir" --prefix "$stage/install"
    if $cross; then
        cp "$script_dir/toolchain-mingw64.cmake" "$stage/install/"
        # Cross consumers must run matching Linux tools even on a clean host.
        cp -a "$host/." "$stage/install/host"
    fi
    mkdir -p "$stage/install/bin"
    printf '[Paths]\nPrefix = ..\n' > "$stage/install/bin/qt.conf"
    python3 - "$stage/install" "$install_dir" "$build_dir" "$src_dir" "${host:-}" <<'PY'
import pathlib, sys, os
root = pathlib.Path(sys.argv[1])
for ext in ('*.pc', '*.prl'):
    for path in root.rglob(ext):
        if path.is_symlink():
            continue
        prefix = root / 'host' if 'host' == path.relative_to(root).parts[0] else root
        relative = '${pcfiledir}/' + os.path.relpath(prefix, path.parent) if path.suffix == '.pc' else '$$[QT_INSTALL_PREFIX]'
        text = path.read_text()
        for old in [str(root), *sys.argv[2:]]:
            if old:
                text = text.replace(old, relative)
        path.write_text(text)
PY
    out=${out:-"$sdk_root/packages"}
    mkdir -p "$out"
    out=$(realpath "$out")
    case "$out/" in "$stage/"*|"$src_dir/"*|"$build_dir/"*|"$install_dir/"*) die 'Choose a persistent package directory' ;; esac
    base="$out/Qt-$version-$platform-$build_type"
    if command -v zstd >/dev/null; then
        archive="$base.tar.zst"
        tar --zstd -cf "$archive" -C "$stage" install
    else
        archive="$base.tar.xz"
        tar -cJf "$archive" -C "$stage" install
    fi
    (cd "$out" && sha256sum "$(basename "$archive")") > "$archive.sha256"
    # Embed this script in package-only mode followed by the exact archive bytes.
    {
        printf '#!/usr/bin/env bash\nset -Eeuo pipefail\n'
        printf 'cross=%q\nversion=%q\nbuild_type=%q\nsize=%q\nchecksum=%q\n' \
            "$cross" "$version" "$build_type" "$(stat -c%s "$archive")" "$(cut -d' ' -f1 "$archive.sha256")"
        cat <<'RUN'
root="$HOME/Qt"
if [[ $# == 2 && $1 == --root ]]; then root=$2
elif [[ $# != 0 ]]; then echo 'Usage: installer.run [--root /absolute/path]'; exit 2
fi
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
tail -c "$size" "$0" > "$tmp/sdk.tar"
printf '%s  sdk.tar\n' "$checksum" > "$tmp/sdk.tar.sha256"
if $cross; then export QT_SDK_EMBEDDED_TARGET=Win64; fi
args=(--version "$version" --root "$root" --no-deps --from-package "$tmp/sdk.tar")
if [[ $build_type == Shared ]]; then args+=(--shared); fi
bash -s -- "${args[@]}" <<'INSTALL_SCRIPT'
RUN
        cat "$script_dir/install_Qt.sh"
        printf '\nINSTALL_SCRIPT\nexit 0\n'
        cat "$archive"
    } > "$base.run"
    chmod +x "$base.run"
    rm -rf -- "$stage/install"
fi
[[ -f $archive ]] || die "Missing archive: $archive"
if [[ -f $archive.sha256 ]]; then
    expected=$(awk 'NR==1 {print $1}' "$archive.sha256")
    [[ $expected =~ ^[0-9a-fA-F]{64}$ && $(sha256sum < "$archive" | cut -d' ' -f1) == "$expected" ]] ||
        die 'Package SHA-256 mismatch'
fi
tar --no-same-owner -xf "$archive" -C "$stage"
[[ -f $stage/install/lib/cmake/Qt6/Qt6Config.cmake && ! -L $stage/install ]] || die 'Invalid Qt archive'
if $cross; then
    [[ -f $stage/install/toolchain-mingw64.cmake ]] || die 'Expected a Windows cross SDK'
else
    [[ ! -e $stage/install/toolchain-mingw64.cmake ]] || die 'Use install_windows.sh for a Windows SDK'
fi
if [[ -e $install_dir ]]; then mv "$install_dir" "$stage/previous"; fi
touch "$stage/publishing"
mv "$stage/install" "$install_dir"
# A real consumer configure verifies module packages, static transitive dependencies,
# and plugin targets against the installed prefix instead of trusting marker files.
mkdir -p "$sdk_root/verify"
cat > "$sdk_root/verify/CMakeLists.txt" <<'CMAKE'
cmake_minimum_required(VERSION 3.22)
project(QtSdkCheck LANGUAGES CXX)
find_package(Qt6 ${SDK_VERSION} EXACT REQUIRED COMPONENTS Core Gui Widgets Network SerialPort Location)
set(plugins QXcbIntegrationPlugin QTlsBackendOpenSSLPlugin)
if(WIN32)
    set(plugins QWindowsIntegrationPlugin QSchannelBackendPlugin)
    if(TARGET Qt6::QTlsBackendSchannelPlugin)
        set(plugins QWindowsIntegrationPlugin QTlsBackendSchannelPlugin)
    endif()
endif()
foreach(plugin IN LISTS plugins)
    if(NOT TARGET Qt6::${plugin})
        message(FATAL_ERROR "Desktop SDK validation requires Qt6::${plugin}")
    endif()
    list(APPEND targets Qt6::${plugin})
endforeach()
get_target_property(core_type Qt6::Core TYPE)
if((EXPECT_STATIC AND NOT core_type STREQUAL "STATIC_LIBRARY") OR (NOT EXPECT_STATIC AND NOT core_type STREQUAL "SHARED_LIBRARY"))
    message(FATAL_ERROR "Unexpected Qt Core type, got ${core_type}")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp" "#include <QApplication>\n#include <QSslSocket>\n#include <QSerialPort>\nint main(int argc,char**argv){QApplication app(argc,argv);QSerialPort port;return QSslSocket::supportsSsl()?0:1;}\n")
qt_add_executable(qt-sdk-check "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(qt-sdk-check PRIVATE Qt6::Widgets Qt6::Network Qt6::SerialPort Qt6::Location)
if(EXPECT_STATIC)
    qt_import_plugins(qt-sdk-check NO_DEFAULT INCLUDE ${targets})
endif()
CMAKE
expect_static=OFF
if [[ $build_type = Static ]]; then expect_static=ON; fi
verify_args=(-DSDK_VERSION="$version" -DCMAKE_BUILD_TYPE=Release)
if $cross; then verify_args+=("-DCMAKE_TOOLCHAIN_FILE=$install_dir/toolchain-mingw64.cmake"); fi
cmake "${verify_args[@]}" -S "$sdk_root/verify" -B "$sdk_root/verify/build" -G Ninja \
    -DCMAKE_PREFIX_PATH="$install_dir" -DQt6_DIR="$install_dir/lib/cmake/Qt6" \
    -DEXPECT_STATIC="$expect_static"
cmake --build "$sdk_root/verify/build" --parallel "$jobs"
if $cross && [[ $build_type = Static ]]; then
    x86_64-w64-mingw32-objdump -p "$sdk_root/verify/build/qt-sdk-check.exe" > "$sdk_root/verify/imports.txt"
    mapfile -t imports < <(awk '/DLL Name:/ {print tolower($3)}' "$sdk_root/verify/imports.txt")
    ((${#imports[@]})) || die 'No Windows imports found'
    for dll in "${imports[@]}"; do
        case "$dll" in
            api-ms-win-*.dll|ext-ms-win-*.dll|advapi32.dll|bcrypt*.dll|cfgmgr32.dll|comctl32.dll|comdlg32.dll|crypt32.dll|d2d1.dll|d3d*.dll|dwrite.dll|dwmapi.dll|dxgi.dll|dnsapi.dll|gdi32.dll|hid.dll|imm32.dll|iphlpapi.dll|kernel32.dll|mpr.dll|msimg32.dll|msvcrt.dll|ncrypt.dll|netapi32.dll|normaliz.dll|ntdll.dll|ole32.dll|oleaut32.dll|opengl32.dll|powrprof.dll|propsys.dll|psapi.dll|rpcrt4.dll|secur32.dll|setupapi.dll|shell32.dll|shcore.dll|shlwapi.dll|ucrtbase.dll|user32.dll|userenv.dll|usp10.dll|uxtheme.dll|version.dll|winhttp.dll|wininet.dll|winmm.dll|winspool.drv|wintrust.dll|wldap32.dll|ws2_32.dll|wsock32.dll|wtsapi32.dll) ;;
            *) die "Review unexpected Windows dependency: $dll" ;;
        esac
    done
fi
trap - EXIT
rm -rf -- "$stage"
find "$install_dir/lib/cmake" -name 'Qt6*Config.cmake' -print | sort > "$sdk_root/installed-modules.txt"
printf '\nSDK installed and consumer link verified: %s\nModule inventory: %s\n' "$install_dir" "$sdk_root/installed-modules.txt"
if [[ -n $from_package ]]; then exit 0; fi
printf 'Review %s/config.summary for optional features disabled by dependency detection.\n' "$build_dir"

for directory in build src; do
    target="$sdk_root/$directory"
    if ! $accept_license && [[ -t 0 ]]; then
        printf 'Delete %s? [Y/n] ' "$target"
        if ! read -r answer; then break; fi
        case $answer in
            ''|[Yy]|[Yy][Ee][Ss]) ;;
            *) continue ;;
        esac
    fi
    if [[ ! -d $target || -L $target || $(cd -- "$target" && pwd -P) != "$target" ]] ||
        mountpoint -q -- "$target"; then
        printf 'WARNING: Keeping %s because it is not the expected SDK subdirectory.\n' "$target" >&2
        continue
    fi
    if [[ $directory == build ]] &&
        ! cp --remove-destination -- "$build_dir/.installer-request" "$sdk_root/.installed-request"; then
        printf 'WARNING: Keeping %s because its build record could not be saved.\n' "$target" >&2
        continue
    fi
    if rm -rf --one-file-system -- "$target"; then
        printf 'Removed %s\n' "$target"
    else
        printf 'WARNING: Could not finish removing %s. The SDK is installed.\n' "$target" >&2
    fi
done
