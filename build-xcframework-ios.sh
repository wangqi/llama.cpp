#!/bin/bash
# wangqi 2026-05-22: fail fast and surface piped command failures (previously a
# tee on the build line could mask cmake/xcodebuild errors and produce an empty
# xcframework directory).
set -euo pipefail

#
# Options
# raised from 16.4 / 13.3: the precompiled metallib is compiled for these OS versions, and its bf16 kernels need
# Metal 3.1+ (iOS 17 / macOS 14); 18.0 / 15.0 give Metal 3.2. The app targets iOS 18.0+ and macOS 26.0+.
# wangqi modified 2026-11-27
IOS_MIN_OS_VERSION=18.0
MACOS_MIN_OS_VERSION=15.0
VISIONOS_MIN_OS_VERSION=1.0
TVOS_MIN_OS_VERSION=16.4

BUILD_SHARED_LIBS=OFF
LLAMA_BUILD_EXAMPLES=OFF
# wangqi exclude tools
LLAMA_BUILD_TOOLS=OFF
LLAMA_BUILD_TESTS=OFF
LLAMA_BUILD_SERVER=OFF
# wangqi 2026-05-22: b9279 introduced the unified llama app (PR #23296) which
# needs build-info.h and fails the framework build; disable it.
LLAMA_BUILD_APP=OFF
GGML_METAL=ON
# ship a precompiled default.metallib (+ ggml-tensor.metallib for M5 / A19 GPUs) inside llama.framework instead of
# embedded Metal source: the device no longer compiles every shader on the first model load (#28163)
# wangqi modified 2026-11-27
GGML_METAL_EMBED_LIBRARY=OFF
GGML_BLAS_DEFAULT=ON
# wangqi 2026-08-10: GGML_METAL_USE_BF16 removed upstream (b10333, PR #26604). The ggml-metal
# CMake option no longer exists, so passing it only produced an unused-variable warning.
GGML_OPENMP=OFF

COMMON_C_FLAGS="-O3 -fno-finite-math-only -Wno-macro-redefined -Wno-shorten-64-to-32 -Wno-unused-command-line-argument -g"
COMMON_CXX_FLAGS="-O3 -fno-finite-math-only -Wno-macro-redefined -Wno-shorten-64-to-32 -Wno-unused-command-line-argument -g"

# Common options for all builds
COMMON_CMAKE_ARGS=(
    -DCMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED=NO
    -DCMAKE_XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY=""
    -DCMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED=NO
    -DCMAKE_XCODE_ATTRIBUTE_DEBUG_INFORMATION_FORMAT="dwarf-with-dsym"
    -DCMAKE_XCODE_ATTRIBUTE_GCC_GENERATE_DEBUGGING_SYMBOLS=YES
    -DCMAKE_XCODE_ATTRIBUTE_COPY_PHASE_STRIP=NO
    -DCMAKE_XCODE_ATTRIBUTE_STRIP_INSTALLED_PRODUCT=NO
    -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=ggml
    -DBUILD_SHARED_LIBS=${BUILD_SHARED_LIBS}
    -DLLAMA_BUILD_EXAMPLES=${LLAMA_BUILD_EXAMPLES}
    -DLLAMA_BUILD_TOOLS=${LLAMA_BUILD_TOOLS}
    -DLLAMA_BUILD_TESTS=${LLAMA_BUILD_TESTS}
    -DLLAMA_BUILD_SERVER=${LLAMA_BUILD_SERVER}
    -DLLAMA_BUILD_APP=${LLAMA_BUILD_APP}
    -DGGML_METAL_EMBED_LIBRARY=${GGML_METAL_EMBED_LIBRARY}
    # precompiled metallib parity with the embedded path: bf16 kernels, and -mtargetos pinned to the deployment
    # target on every slice (macOS included) # wangqi modified 2026-11-27
    -DGGML_METAL_LIB_BF16=ON
    -DGGML_METAL_LIB_TARGETOS=ON
    -DGGML_BLAS_DEFAULT=${GGML_BLAS_DEFAULT}
    -DGGML_METAL=${GGML_METAL}
    -DGGML_NATIVE=OFF
    -DGGML_OPENMP=${GGML_OPENMP}
    -DCMAKE_C_FLAGS_RELEASE="-O3 -fno-finite-math-only -DNDEBUG"
    -DCMAKE_CXX_FLAGS_RELEASE="-O3 -fno-finite-math-only -DNDEBUG"
    -DLLAMA_OPENSSL=OFF
    # wangqi 2026-08-10: b10333 added common/subproc.cpp (PR #26102). Upstream only auto-disables
    # LLAMA_SUBPROCESS when CMAKE_SYSTEM_NAME is iOS; the Mac Catalyst builds configure with
    # CMAKE_OSX_SYSROOT=macosx (system name Darwin), so the option stayed ON and pulled in
    # vendor/sheredom/subprocess.h, which calls posix_spawn_file_actions_addchdir_np — marked
    # unavailable on macCatalyst by the SDK. We build with tools/server/app OFF and never spawn
    # processes, so turn it off everywhere. subproc.h has an #else stub, so subproc.cpp still
    # compiles; this also keeps MTMD_VIDEO (ffmpeg) off, which upstream ties to LLAMA_SUBPROCESS.
    -DLLAMA_SUBPROCESS=OFF
    # app bridge: a plain C shim over libcommon (TTS / ASR chat-template prompts) linked into the framework
    # wangqi modified 2026-11-24
    -DLLAMA_APP_BRIDGE=ON
    # build libmtmd with upstream's tools/mtmd/CMakeLists.txt (standalone, tools stay OFF) instead of compiling copied
    # mtmd sources into libllama; MTMD_VIDEO stays OFF (no ffmpeg / subprocess on iOS) # wangqi modified 2026-11-27
    -DLLAMA_BUILD_MTMD=ON
    -DMTMD_VIDEO=OFF
)

# mtmd is built by upstream's own tools/mtmd/CMakeLists.txt (libmtmd.a, LLAMA_BUILD_MTMD=ON above) and merged into
# llama.framework by combine_static_libraries(); the copy_mtmd_files() step that copied tools/mtmd/ sources into src/
# (and had to list every new encoder in tools/mtmd/models/) is gone. wangqi modified 2026-11-27
# The script used to copy those sources into src/ and delete them on the next run; remove copies an older run left
# behind so they cannot shadow upstream's headers. wangqi modified 2026-11-27
rm -rf src/clip-models src/hash
rm -f src/mtmd*.cpp src/mtmd*.h

# wangqi 2026-06-07: use a single awk that reads to EOF instead of `head -n1 | awk`.
# Under `set -o pipefail`, `head` closing the pipe early makes xcodebuild get SIGPIPE,
# which propagated as exit 141 and aborted the whole build intermittently.
XCODE_VERSION=$(xcodebuild -version 2>/dev/null | awk 'NR==1 { print $2 }')
MAJOR_VERSION=$(echo $XCODE_VERSION | cut -d. -f1)
MINOR_VERSION=$(echo $XCODE_VERSION | cut -d. -f2)
echo "Detected Xcode version: $XCODE_VERSION"

check_required_tool() {
    local tool=$1
    local install_message=$2

    if ! command -v $tool &> /dev/null; then
        echo "Error: $tool is required but not found."
        echo "$install_message"
        exit 1
    fi
}
echo "Checking for required tools..."
check_required_tool "cmake" "Please install CMake 3.28.0 or later (brew install cmake)"
check_required_tool "xcrun" "Please install Xcode and Xcode Command Line Tools (xcode-select --install)"

# wangqi 2026-05-22: set -e is already active from the top of the script; the
# duplicate line below was a no-op leftover from before set -euo pipefail moved up.

## Clean up previous builds
rm -rf build-apple
rm -rf build-ios-sim
rm -rf build-ios-device
# wangqi modified 2026-12-22
rm -rf build-ios-device-cpu-dotprod
rm -rf build-macos
rm -rf build-maccatalyst
rm -rf build-maccatalyst-arm64
rm -rf build-maccatalyst-x86_64
# rm -rf build-visionos
# rm -rf build-visionos-sim
# rm -rf build-tvos-sim
# rm -rf build-tvos-device

# Setup the xcframework build directory structure
setup_framework_structure() {
    local build_dir=$1
    local min_os_version=$2
    local platform=$3  # "ios", "macos", "maccatalyst", "visionos", or "tvos"
    local framework_name="llama"

    echo "Creating ${platform}-style framework structure for ${build_dir}"

    if [[ "$platform" == "macos" ]]; then
        # macOS versioned structure uses versioned directories
        mkdir -p ${build_dir}/framework/${framework_name}.framework/Versions/A/Headers
        mkdir -p ${build_dir}/framework/${framework_name}.framework/Versions/A/Modules
        mkdir -p ${build_dir}/framework/${framework_name}.framework/Versions/A/Resources

        # Create symbolic links
        ln -sf A ${build_dir}/framework/${framework_name}.framework/Versions/Current
        ln -sf Versions/Current/Headers ${build_dir}/framework/${framework_name}.framework/Headers
        ln -sf Versions/Current/Modules ${build_dir}/framework/${framework_name}.framework/Modules
        ln -sf Versions/Current/Resources ${build_dir}/framework/${framework_name}.framework/Resources
        ln -sf Versions/Current/${framework_name} ${build_dir}/framework/${framework_name}.framework/${framework_name}

        # Set header and module paths
        local header_path=${build_dir}/framework/${framework_name}.framework/Versions/A/Headers/
        local module_path=${build_dir}/framework/${framework_name}.framework/Versions/A/Modules/
    else
        # iOS/VisionOS/tvOS use a flat structure
        mkdir -p ${build_dir}/framework/${framework_name}.framework/Headers
        mkdir -p ${build_dir}/framework/${framework_name}.framework/Modules

        # Remove any existing structure to ensure clean build
        rm -rf ${build_dir}/framework/${framework_name}.framework/Versions

        # Set header and module paths
        local header_path=${build_dir}/framework/${framework_name}.framework/Headers/
        local module_path=${build_dir}/framework/${framework_name}.framework/Modules/
    fi

    # Copy all required headers (common for all platforms)
    cp include/llama.h             ${header_path}
    cp ggml/include/ggml.h         ${header_path}
    cp ggml/include/ggml-alloc.h   ${header_path}
    cp ggml/include/ggml-backend.h ${header_path}
    cp ggml/include/ggml-metal.h   ${header_path}
    cp ggml/include/ggml-cpu.h     ${header_path}
    cp ggml/include/ggml-blas.h    ${header_path}
    cp ggml/include/ggml-opt.h     ${header_path}
    cp ggml/include/gguf.h         ${header_path}
    # wangqi
    # clip.h was removed upstream in #31865 and was never exposed in the module map
    # wangqi modified 2026-11-13
    cp tools/mtmd/mtmd.h           ${header_path}
    # from tools/mtmd/ now that nothing is copied into src/ # wangqi modified 2026-11-27
    cp tools/mtmd/mtmd-helper.h    ${header_path}
    # app bridge C header (lab_* entry points) # wangqi modified 2026-11-24
    cp tools/app-bridge/llama-app-bridge.h ${header_path}

    # precompiled Metal libraries: default.metallib and, with a 26+ SDK, ggml-tensor.metallib. ggml finds them with
    # [NSBundle bundleForClass:GGMLMetalClass] pathForResource:, so they go where the bundle keeps resources
    # (macOS: Versions/A/Resources, iOS: the flat framework root) # wangqi modified 2026-11-27
    if [[ "$GGML_METAL_EMBED_LIBRARY" == "OFF" ]]; then
        local metal_res_dir=${build_dir}/framework/${framework_name}.framework
        if [[ "$platform" == "macos" ]]; then
            metal_res_dir=${build_dir}/framework/${framework_name}.framework/Versions/A/Resources
        fi
        if [[ ! -f ${build_dir}/bin/default.metallib ]]; then
            echo "ERROR: ${build_dir}/bin/default.metallib was not built"
            exit 1
        fi
        cp ${build_dir}/bin/*.metallib ${metal_res_dir}/
    fi

    # Create module map (common for all platforms)
    # clip.h is marked "Internal header, to be used by mtmd only" and uses
    # `#include <map>` unconditionally; exposing it in the framework module
    # breaks Clang dependency scanning for any Swift caller because the
    # framework module isn't declared `requires cplusplus`. Drop clip.h here.
    # wangqi modified 2026-05-22
    # llama-app-bridge.h added to the module (lab_* entry points) # wangqi modified 2026-11-24
    cat > ${module_path}module.modulemap << EOF
framework module llama {
    header "llama.h"
    header "ggml.h"
    header "ggml-alloc.h"
    header "ggml-backend.h"
    header "ggml-metal.h"
    header "ggml-cpu.h"
    header "ggml-blas.h"
    header "ggml-opt.h"
    header "gguf.h"
    header "mtmd.h"
    header "mtmd-helper.h"
    header "llama-app-bridge.h"

    link "c++"
    link framework "Accelerate"
    link framework "Metal"
    link framework "Foundation"

    export *
}
EOF

    # Platform-specific settings for Info.plist
    local platform_name=""
    local sdk_name=""
    local supported_platform=""

    case "$platform" in
        "ios")
            platform_name="iphoneos"
            sdk_name="iphoneos${min_os_version}"
            supported_platform="iPhoneOS"
            local plist_path="${build_dir}/framework/${framework_name}.framework/Info.plist"
            local device_family='    <key>UIDeviceFamily</key>
    <array>
        <integer>1</integer>
        <integer>2</integer>
    </array>'
            ;;
        "maccatalyst")
            platform_name="macosx"
            sdk_name="macosx${MACOS_MIN_OS_VERSION}"
            supported_platform="MacOSX"
            local plist_path="${build_dir}/framework/${framework_name}.framework/Info.plist"
            local device_family='    <key>UIDeviceFamily</key>
    <array>
        <integer>1</integer>
        <integer>2</integer>
    </array>'
            ;;
        "macos")
            platform_name="macosx"
            sdk_name="macosx${min_os_version}"
            supported_platform="MacOSX"
            local plist_path="${build_dir}/framework/${framework_name}.framework/Versions/A/Resources/Info.plist"
            local device_family=""
            ;;
        "visionos")
            platform_name="xros"
            sdk_name="xros${min_os_version}"
            supported_platform="XRPlatform"
            local plist_path="${build_dir}/framework/${framework_name}.framework/Info.plist"
            local device_family=""
            ;;
        "tvos")
            platform_name="appletvos"
            sdk_name="appletvos${min_os_version}"
            supported_platform="AppleTVOS"
            local plist_path="${build_dir}/framework/${framework_name}.framework/Info.plist"
            local device_family='    <key>UIDeviceFamily</key>
    <array>
        <integer>3</integer>
    </array>'
            ;;
    esac

    # Create Info.plist
    cat > ${plist_path} << EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>en</string>
    <key>CFBundleExecutable</key>
    <string>llama</string>
    <key>CFBundleIdentifier</key>
    <string>org.ggml.llama</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>llama</string>
    <key>CFBundlePackageType</key>
    <string>FMWK</string>
    <key>CFBundleShortVersionString</key>
    <string>1.0</string>
    <key>CFBundleVersion</key>
    <string>1</string>
    <key>MinimumOSVersion</key>
    <string>${min_os_version}</string>
    <key>CFBundleSupportedPlatforms</key>
    <array>
        <string>${supported_platform}</string>
    </array>${device_family}
    <key>DTPlatformName</key>
    <string>${platform_name}</string>
    <key>DTSDKName</key>
    <string>${sdk_name}</string>
</dict>
</plist>
EOF
}

# Create dynamic libraries from static libraries.
combine_static_libraries() {
    local build_dir="$1"
    local release_dir="$2"
    local platform="$3"  # "ios", "macos", "maccatalyst", "visionos", or "tvos"
    local is_simulator="$4"
    local base_dir="$(pwd)"
    local framework_name="llama"

    # Determine output path based on platform
    local output_lib=""
    if [[ "$platform" == "macos" ]]; then
        # macOS uses versioned structure
        output_lib="${build_dir}/framework/${framework_name}.framework/Versions/A/${framework_name}"
    else
        # iOS, Mac Catalyst, visionOS, and tvOS use a directory flat structure
        output_lib="${build_dir}/framework/${framework_name}.framework/${framework_name}"
    fi

    local libs=(
        "${base_dir}/${build_dir}/src/${release_dir}/libllama.a"
        "${base_dir}/${build_dir}/ggml/src/${release_dir}/libggml.a"
        "${base_dir}/${build_dir}/ggml/src/${release_dir}/libggml-base.a"
        "${base_dir}/${build_dir}/ggml/src/${release_dir}/libggml-cpu.a"
        "${base_dir}/${build_dir}/ggml/src/ggml-metal/${release_dir}/libggml-metal.a"
        "${base_dir}/${build_dir}/ggml/src/ggml-blas/${release_dir}/libggml-blas.a"
        # upstream's libmtmd (mtmd_*, mtmd_helper_*, every encoder) and the vendor::hash library it links privately
        # (sha256 / xxhash input hashing), as upstream's build-xcframework.sh merges them # wangqi modified 2026-11-27
        "${base_dir}/${build_dir}/tools/mtmd/${release_dir}/libmtmd.a"
        "${base_dir}/${build_dir}/vendor/hash/${release_dir}/libvendor-hash.a"
        # upstream b13605 decodes images with vendor::wuffs (a compiled library, it replaced header-only stb);
        # libmtmd links it privately, as upstream's build-xcframework.sh merges it (#34654) # wangqi modified 2026-12-22
        "${base_dir}/${build_dir}/vendor/wuffs/${release_dir}/libvendor-wuffs.a"
        # app bridge: force-loaded so every lab_* entry point is exported # wangqi modified 2026-11-24
        "${base_dir}/${build_dir}/tools/app-bridge/${release_dir}/libllama-app-bridge.a"
    )

    # iOS device only: the pre-linked CPU variant (build_ios_cpu_variant) # wangqi modified 2026-12-22
    if [[ "$platform" == "ios" && "$is_simulator" == "false" ]]; then
        libs+=(
            "${base_dir}/build-ios-device-cpu-dotprod/ggml-cpu-dotprod.o"
        )
    fi

    # libcommon for the app bridge: linked WITHOUT -force_load and with -dead_strip, so only the objects the
    # bridge references reach the dylib (plan 2.9: +2.2 MB stripped on iOS, no httplib symbol)
    # wangqi modified 2026-11-24
    local common_libs=(
        "${base_dir}/${build_dir}/common/${release_dir}/libllama-common.a"
        "${base_dir}/${build_dir}/common/${release_dir}/libllama-common-base.a"
    )
    for lib in "${libs[@]}" "${common_libs[@]}"; do
        if [ ! -f "$lib" ]; then
            echo "ERROR: missing static library $lib"
            exit 1
        fi
    done
    # libcpp-httplib.a is optional: the shim's objects never reference it (P0a: links with no undefined
    # symbol without it), and the Xcode generator leaves it unbuilt for the simulator
    local httplib="${base_dir}/${build_dir}/vendor/cpp-httplib/${release_dir}/libcpp-httplib.a"
    if [ -f "$httplib" ]; then
        common_libs+=("$httplib")
    else
        echo "Note: $httplib not built, linking without it"
    fi

    # Create temporary directory for processing
    local temp_dir="${base_dir}/${build_dir}/temp"
    mkdir -p "${temp_dir}"

    # Since we have multiple architectures libtool will find object files that do not
    # match the target architecture. We suppress these warnings.
    xcrun libtool -static -o "${temp_dir}/combined.a" "${libs[@]}" 2> /dev/null

    # Determine SDK, architectures, and install_name based on platform and simulator flag.
    local sdk=""
    local archs=""
    local min_version_flag=""
    local install_name=""

    case "$platform" in
        "ios")
            if [[ "$is_simulator" == "true" ]]; then
                sdk="iphonesimulator"
                archs="arm64 x86_64"
                min_version_flag="-mios-simulator-version-min=${IOS_MIN_OS_VERSION}"
            else
                sdk="iphoneos"
                archs="arm64"
                min_version_flag="-mios-version-min=${IOS_MIN_OS_VERSION}"
            fi
            install_name="@rpath/llama.framework/llama"
            ;;
        "maccatalyst")
            sdk="macosx"
            archs="arm64 x86_64"
            # Mac Catalyst: will build each arch separately and lipo them
            min_version_flag=""
            install_name="@rpath/llama.framework/llama"
            ;;
        "macos")
            sdk="macosx"
            archs="arm64 x86_64"
            min_version_flag="-mmacosx-version-min=${MACOS_MIN_OS_VERSION}"
            install_name="@rpath/llama.framework/Versions/Current/llama"
            ;;
        "visionos")
            if [[ "$is_simulator" == "true" ]]; then
                sdk="xrsimulator"
                archs="arm64 x86_64"
                min_version_flag="-mtargetos=xros${VISIONOS_MIN_OS_VERSION}-simulator"
            else
                sdk="xros"
                archs="arm64"
                min_version_flag="-mtargetos=xros${VISIONOS_MIN_OS_VERSION}"
            fi
            # Use flat structure for visionOS, same as iOS
            install_name="@rpath/llama.framework/llama"
            ;;
        "tvos")
            if [[ "$is_simulator" == "true" ]]; then
                sdk="appletvsimulator"
                archs="arm64 x86_64"
                min_version_flag="-mtvos-simulator-version-min=${TVOS_MIN_OS_VERSION}"
            else
                sdk="appletvos"
                archs="arm64"
                min_version_flag="-mtvos-version-min=${TVOS_MIN_OS_VERSION}"
            fi
            install_name="@rpath/llama.framework/llama"
            ;;
    esac

    # Build architecture flags
    local arch_flags=""
    for arch in $archs; do
        arch_flags+=" -arch $arch"
    done
    echo "arch flags: $arch_flags"

    # Create dynamic library
    echo "Creating dynamic library for ${platform}."

    # Mac Catalyst requires special handling: libraries are already universal (built separately)
    if [[ "$platform" == "maccatalyst" ]]; then
        echo "Creating Mac Catalyst universal binary (libraries already contain both architectures)..."
        # The static libraries were already built with -macabi flags and combined with lipo
        # Need to link with -target flags for each architecture
        local catalyst_arm64_lib="${temp_dir}/libllama_arm64.dylib"
        local catalyst_x86_64_lib="${temp_dir}/libllama_x86_64.dylib"

        echo "Linking arm64 Mac Catalyst binary..."
        xcrun -sdk $sdk clang++ -dynamiclib \
            -isysroot $(xcrun --sdk $sdk --show-sdk-path) \
            -arch arm64 \
            -target arm64-apple-ios${IOS_MIN_OS_VERSION}-macabi \
            -Wl,-force_load,"${temp_dir}/combined.a" \
            -framework Foundation -framework Metal -framework Accelerate \
            -install_name "$install_name" \
            -o "${catalyst_arm64_lib}"

        echo "Linking x86_64 Mac Catalyst binary..."
        xcrun -sdk $sdk clang++ -dynamiclib \
            -isysroot $(xcrun --sdk $sdk --show-sdk-path) \
            -arch x86_64 \
            -target x86_64-apple-ios${IOS_MIN_OS_VERSION}-macabi \
            -Wl,-force_load,"${temp_dir}/combined.a" \
            -framework Foundation -framework Metal -framework Accelerate \
            -install_name "$install_name" \
            -o "${catalyst_x86_64_lib}"

        echo "Creating universal Mac Catalyst binary with lipo..."
        xcrun lipo -create "${catalyst_arm64_lib}" "${catalyst_x86_64_lib}" -output "${base_dir}/${output_lib}"
    else
        # Standard build for other platforms
        # libcommon archives after the force-loaded combined.a, with -dead_strip (app bridge)
        # wangqi modified 2026-11-24
        xcrun -sdk $sdk clang++ -dynamiclib \
            -isysroot $(xcrun --sdk $sdk --show-sdk-path) \
            $arch_flags \
            $min_version_flag \
            -Wl,-force_load,"${temp_dir}/combined.a" \
            "${common_libs[@]}" \
            -Wl,-dead_strip \
            -framework Foundation -framework Metal -framework Accelerate \
            -install_name "$install_name" \
            -o "${base_dir}/${output_lib}"
    fi

    # Platform-specific post-processing for device builds
    if [[ "$is_simulator" == "false" ]] || [[ "$platform" == "maccatalyst" ]]; then
        if xcrun -f vtool &>/dev/null; then
            case "$platform" in
                "ios")
                    echo "Marking binary as a framework binary for iOS..."
                    xcrun vtool -set-build-version ios ${IOS_MIN_OS_VERSION} ${IOS_MIN_OS_VERSION} -replace \
                        -output "${base_dir}/${output_lib}" "${base_dir}/${output_lib}"
                    ;;
                "maccatalyst")
                    echo "Marking binary as a framework binary for Mac Catalyst..."
                    xcrun vtool -set-build-version maccatalyst ${IOS_MIN_OS_VERSION} ${IOS_MIN_OS_VERSION} -replace \
                        -output "${base_dir}/${output_lib}" "${base_dir}/${output_lib}"
                    ;;
                "visionos")
                    echo "Marking binary as a framework binary for visionOS..."
                    if [[ "$MAJOR_VERSION" -gt 16 ]] || [[ "$MAJOR_VERSION" -eq 16 && "$MINOR_VERSION" -gt 2 ]]; then
                        echo "Xcode version greater than 16.2, using visionOS."
                        VISION_OS_BUILD_VERSION="visionos"
                    else
                        echo "Xcode version less than or equal to 16.2, using xros."
                        VISION_OS_BUILD_VERSION="xros"
                    fi
                    xcrun vtool -set-build-version ${VISION_OS_BUILD_VERSION} ${VISIONOS_MIN_OS_VERSION} ${VISIONOS_MIN_OS_VERSION} -replace \
                        -output "${base_dir}/${output_lib}" "${base_dir}/${output_lib}"
                    ;;
                "tvos")
                    echo "Marking binary as a framework binary for tvOS..."
                    xcrun vtool -set-build-version tvos ${TVOS_MIN_OS_VERSION} ${TVOS_MIN_OS_VERSION} -replace \
                        -output "${base_dir}/${output_lib}" "${base_dir}/${output_lib}"
                    ;;
            esac
        else
            echo "Warning: vtool not found. Binary may not pass App Store validation."
        fi
    fi

    echo "Creating properly formatted dSYM..."
    # Create a separate directory for dSYMs for all platforms
    mkdir -p "${base_dir}/${build_dir}/dSYMs"

    # iOS, Mac Catalyst, visionOS and tvOS style dSYM (flat structure)
    if [[ "$platform" == "ios" || "$platform" == "maccatalyst" || "$platform" == "visionos" || "$platform" == "tvos" ]]; then
        # Generate dSYM in the dSYMs directory
        xcrun dsymutil "${base_dir}/${output_lib}" -o "${base_dir}/${build_dir}/dSYMs/llama.dSYM"

        # Create a copy of the binary that will be stripped
        cp "${base_dir}/${output_lib}" "${temp_dir}/binary_to_strip"

        # Strip debug symbols from the copy
        xcrun strip -S "${temp_dir}/binary_to_strip" -o "${temp_dir}/stripped_lib"

        # Replace the original with the stripped version
        mv "${temp_dir}/stripped_lib" "${base_dir}/${output_lib}"
    else
        # macOS style dSYM
        # First strip debug info to a separate file
        xcrun strip -S "${base_dir}/${output_lib}" -o "${temp_dir}/stripped_lib"

        # Generate dSYM in the dSYMs directory
        xcrun dsymutil "${base_dir}/${output_lib}" -o "${base_dir}/${build_dir}/dSYMs/llama.dSYM"

        # Replace original binary with stripped version
        mv "${temp_dir}/stripped_lib" "${base_dir}/${output_lib}"
    fi

    # Remove any automatically generated dSYM files in the framework structure as they will
    # otherwise case Invalid Bundle Structure validation errors.
    if [ -d "${base_dir}/${output_lib}.dSYM" ]; then
        echo "Removing generated dSYM file in framework structure: ${base_dir}/${output_lib}.dSYM"
        rm -rf "${base_dir}/${output_lib}.dSYM"
    fi

    # Clean up
    rm -rf "${temp_dir}"
}

echo "Building for iOS simulator..."
cmake -B build-ios-sim -G Xcode \
    "${COMMON_CMAKE_ARGS[@]}" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=${IOS_MIN_OS_VERSION} \
    -DIOS=ON \
    -DCMAKE_SYSTEM_NAME=iOS \
    -DCMAKE_OSX_SYSROOT=iphonesimulator \
    -DGGML_METAL_TARGET_OS=ios \
    -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
    -DCMAKE_XCODE_ATTRIBUTE_SUPPORTED_PLATFORMS=iphonesimulator \
    -DCMAKE_C_FLAGS="${COMMON_C_FLAGS}" \
    -DCMAKE_CXX_FLAGS="${COMMON_CXX_FLAGS}" \
    -S .
cmake --build build-ios-sim --config Release -- -quiet

# CPU variants: the iOS device framework holds two copies of the CPU backend. libggml-cpu.a of the normal device build
# is the baseline for A10-A12; the copy below uses dotprod + fp16 (A13, M1 and later), and ggml-cpu.cpp picks
# one at run time (GGML_CPU_APPLE_VARIANTS). Simulator and macOS slices are unchanged. No i8mm copy: on an iPhone Duo
# it was no faster than dotprod. The device arguments are shared so the copies differ only in the lines below.
# wangqi modified 2026-12-22
IOS_DEVICE_CMAKE_ARGS=(
    -DCMAKE_OSX_DEPLOYMENT_TARGET=${IOS_MIN_OS_VERSION}
    -DCMAKE_SYSTEM_NAME=iOS
    -DCMAKE_OSX_SYSROOT=iphoneos
    -DGGML_METAL_TARGET_OS=ios
    -DCMAKE_OSX_ARCHITECTURES="arm64"
    -DCMAKE_XCODE_ATTRIBUTE_SUPPORTED_PLATFORMS=iphoneos
)

# build_ios_cpu_variant <name> <-march value>: writes build-ios-device-cpu-<name>/ggml-cpu-<name>.o
# The pre-link (ld -r with an export list) is what makes this safe: it turns every symbol except
# ggml_backend_cpu_reg_<name> into a local one. Without it the linker could merge a C++ template compiled for dotprod
# into the baseline code and crash an old iPhone. -fno-common: ld -r cannot hide C tentative definitions
# (ggml_table_f32_f16 and three more). wangqi modified 2026-12-22
build_ios_cpu_variant() {
    local name=$1
    local arch=$2
    local dir="build-ios-device-cpu-${name}"
    local reg="ggml_backend_cpu_reg_${name}"
    local obj="${dir}/ggml-cpu-${name}.o"
    local flags="-fno-common -Dggml_backend_cpu_reg=${reg}"

    echo "Building CPU variant ${name} (${arch}) for iOS devices..."
    cmake -B "${dir}" -G Xcode \
        "${COMMON_CMAKE_ARGS[@]}" \
        "${IOS_DEVICE_CMAKE_ARGS[@]}" \
        -DGGML_CPU_ARM_ARCH="${arch}" \
        -DCMAKE_C_FLAGS="${COMMON_C_FLAGS} ${flags}" \
        -DCMAKE_CXX_FLAGS="${COMMON_CXX_FLAGS} ${flags}" \
        -S .
    cmake --build "${dir}" --config Release --target ggml-cpu -- -quiet

    echo "_${reg}" > "${dir}/exports.txt"
    xcrun ld -r -arch arm64 \
        -platform_version ios ${IOS_MIN_OS_VERSION} "$(xcrun --sdk iphoneos --show-sdk-version)" \
        -force_load "${dir}/ggml/src/Release-iphoneos/libggml-cpu.a" \
        -exported_symbols_list "${dir}/exports.txt" \
        -o "${obj}"

    # nm -gU lists every defined symbol the final link could still merge
    local exported
    exported=$(xcrun nm -gU "${obj}" | awk 'NF { print $NF }')
    if [[ "${exported}" != "_${reg}" ]]; then
        echo "ERROR: ${obj} must export only _${reg}, but exports:"
        echo "${exported}"
        exit 1
    fi
}

echo "Building for iOS devices..."
cmake -B build-ios-device -G Xcode \
    "${COMMON_CMAKE_ARGS[@]}" \
    "${IOS_DEVICE_CMAKE_ARGS[@]}" \
    -DCMAKE_C_FLAGS="${COMMON_C_FLAGS} -DGGML_CPU_APPLE_VARIANTS" \
    -DCMAKE_CXX_FLAGS="${COMMON_CXX_FLAGS} -DGGML_CPU_APPLE_VARIANTS" \
    -S .
cmake --build build-ios-device --config Release -- -quiet
build_ios_cpu_variant dotprod "armv8.2-a+dotprod+fp16"

echo "Building for macOS..."
cmake -B build-macos -G Xcode \
   "${COMMON_CMAKE_ARGS[@]}" \
   -DCMAKE_OSX_DEPLOYMENT_TARGET=${MACOS_MIN_OS_VERSION} \
   -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
   -DCMAKE_C_FLAGS="${COMMON_C_FLAGS}" \
   -DCMAKE_CXX_FLAGS="${COMMON_CXX_FLAGS}" \
   -S .
cmake --build build-macos --config Release -- -quiet

# Mac Catalyst slice dropped: no app target supports Catalyst, and the slice does not link the app bridge # wangqi modified 2026-11-24
# echo "Building for Mac Catalyst..."
# # Mac Catalyst requires special handling - use Unix Makefiles and set target at build time

# # Build for arm64 Catalyst
# export CFLAGS="${COMMON_C_FLAGS} -target arm64-apple-ios${IOS_MIN_OS_VERSION}-macabi"
# export CXXFLAGS="${COMMON_CXX_FLAGS} -target arm64-apple-ios${IOS_MIN_OS_VERSION}-macabi"
# export ASMFLAGS="-target arm64-apple-ios${IOS_MIN_OS_VERSION}-macabi"

# cmake -B build-maccatalyst-arm64 -G "Unix Makefiles" \
#     -DCMAKE_BUILD_TYPE=Release \
#     -DCMAKE_OSX_SYSROOT=macosx \
#     -DCMAKE_OSX_ARCHITECTURES="arm64" \
#     -DCMAKE_ASM_FLAGS="-target arm64-apple-ios${IOS_MIN_OS_VERSION}-macabi" \
#     -DCMAKE_CODE_SIGNING_REQUIRED=NO \
#     -DCMAKE_CODE_SIGN_IDENTITY="" \
#     -DCMAKE_CODE_SIGNING_ALLOWED=NO \
#     -DBUILD_SHARED_LIBS=OFF \
#     -DLLAMA_BUILD_EXAMPLES=OFF \
#     -DLLAMA_BUILD_TOOLS=OFF \
#     -DLLAMA_BUILD_TESTS=OFF \
#     -DLLAMA_BUILD_SERVER=OFF \
#     -DLLAMA_BUILD_APP=OFF \
#     -DGGML_METAL_EMBED_LIBRARY=ON \
#     -DGGML_BLAS_DEFAULT=ON \
#     -DGGML_METAL=ON \
#     -DGGML_NATIVE=OFF \
#     -DGGML_OPENMP=OFF \
#     -DLLAMA_OPENSSL=OFF \
#     -DLLAMA_SUBPROCESS=OFF \
#     -S .
# cmake --build build-maccatalyst-arm64 --config Release

# # Build for x86_64 Catalyst
# export CFLAGS="${COMMON_C_FLAGS} -target x86_64-apple-ios${IOS_MIN_OS_VERSION}-macabi"
# export CXXFLAGS="${COMMON_CXX_FLAGS} -target x86_64-apple-ios${IOS_MIN_OS_VERSION}-macabi"
# export ASMFLAGS="-target x86_64-apple-ios${IOS_MIN_OS_VERSION}-macabi"

# cmake -B build-maccatalyst-x86_64 -G "Unix Makefiles" \
#     -DCMAKE_BUILD_TYPE=Release \
#     -DCMAKE_OSX_SYSROOT=macosx \
#     -DCMAKE_OSX_ARCHITECTURES="x86_64" \
#     -DCMAKE_ASM_FLAGS="-target x86_64-apple-ios${IOS_MIN_OS_VERSION}-macabi" \
#     -DCMAKE_CODE_SIGNING_REQUIRED=NO \
#     -DCMAKE_CODE_SIGN_IDENTITY="" \
#     -DCMAKE_CODE_SIGNING_ALLOWED=NO \
#     -DBUILD_SHARED_LIBS=OFF \
#     -DLLAMA_BUILD_EXAMPLES=OFF \
#     -DLLAMA_BUILD_TOOLS=OFF \
#     -DLLAMA_BUILD_TESTS=OFF \
#     -DLLAMA_BUILD_SERVER=OFF \
#     -DLLAMA_BUILD_APP=OFF \
#     -DGGML_METAL_EMBED_LIBRARY=ON \
#     -DGGML_BLAS_DEFAULT=ON \
#     -DGGML_METAL=ON \
#     -DGGML_NATIVE=OFF \
#     -DGGML_OPENMP=OFF \
#     -DLLAMA_OPENSSL=OFF \
#     -DLLAMA_SUBPROCESS=OFF \
#     -S .
# cmake --build build-maccatalyst-x86_64 --config Release

# unset CFLAGS
# unset CXXFLAGS
# unset ASMFLAGS

# # Combine the two architectures using lipo
# # Unix Makefiles puts libraries directly in src/ not src/Release/
# mkdir -p build-maccatalyst/src/Release
# mkdir -p build-maccatalyst/ggml/src/Release
# mkdir -p build-maccatalyst/ggml/src/ggml-metal/Release
# mkdir -p build-maccatalyst/ggml/src/ggml-blas/Release

# lipo -create \
#     build-maccatalyst-arm64/src/libllama.a \
#     build-maccatalyst-x86_64/src/libllama.a \
#     -output build-maccatalyst/src/Release/libllama.a

# lipo -create \
#     build-maccatalyst-arm64/ggml/src/libggml.a \
#     build-maccatalyst-x86_64/ggml/src/libggml.a \
#     -output build-maccatalyst/ggml/src/Release/libggml.a

# lipo -create \
#     build-maccatalyst-arm64/ggml/src/libggml-base.a \
#     build-maccatalyst-x86_64/ggml/src/libggml-base.a \
#     -output build-maccatalyst/ggml/src/Release/libggml-base.a

# lipo -create \
#     build-maccatalyst-arm64/ggml/src/libggml-cpu.a \
#     build-maccatalyst-x86_64/ggml/src/libggml-cpu.a \
#     -output build-maccatalyst/ggml/src/Release/libggml-cpu.a

# lipo -create \
#     build-maccatalyst-arm64/ggml/src/ggml-metal/libggml-metal.a \
#     build-maccatalyst-x86_64/ggml/src/ggml-metal/libggml-metal.a \
#     -output build-maccatalyst/ggml/src/ggml-metal/Release/libggml-metal.a

# lipo -create \
#     build-maccatalyst-arm64/ggml/src/ggml-blas/libggml-blas.a \
#     build-maccatalyst-x86_64/ggml/src/ggml-blas/libggml-blas.a \
#     -output build-maccatalyst/ggml/src/ggml-blas/Release/libggml-blas.a

# echo "Building for visionOS..."
# cmake -B build-visionos -G Xcode \
#     "${COMMON_CMAKE_ARGS[@]}" \
#     -DCMAKE_OSX_DEPLOYMENT_TARGET=${VISIONOS_MIN_OS_VERSION} \
#     -DCMAKE_OSX_ARCHITECTURES="arm64" \
#     -DCMAKE_SYSTEM_NAME=visionOS \
#     -DCMAKE_OSX_SYSROOT=xros \
#     -DCMAKE_XCODE_ATTRIBUTE_SUPPORTED_PLATFORMS=xros \
#     -DCMAKE_C_FLAGS="-D_XOPEN_SOURCE=700 -Du_int=unsigned\ int -Du_char=unsigned\ char -Du_short=unsigned\ short ${COMMON_C_FLAGS}" \
#     -DCMAKE_CXX_FLAGS="-D_XOPEN_SOURCE=700 -Du_int=unsigned\ int -Du_char=unsigned\ char -Du_short=unsigned\ short ${COMMON_CXX_FLAGS}" \
#     -S .
# cmake --build build-visionos --config Release -- -quiet

# echo "Building for visionOS simulator..."
# cmake -B build-visionos-sim -G Xcode \
#     "${COMMON_CMAKE_ARGS[@]}" \
#     -DCMAKE_OSX_DEPLOYMENT_TARGET=${VISIONOS_MIN_OS_VERSION} \
#     -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
#     -DCMAKE_SYSTEM_NAME=visionOS \
#     -DCMAKE_OSX_SYSROOT=xrsimulator \
#     -DCMAKE_XCODE_ATTRIBUTE_SUPPORTED_PLATFORMS=xrsimulator \
#     -DCMAKE_C_FLAGS="-D_XOPEN_SOURCE=700 -Du_int=unsigned\ int -Du_char=unsigned\ char -Du_short=unsigned\ short ${COMMON_C_FLAGS}" \
#     -DCMAKE_CXX_FLAGS="-D_XOPEN_SOURCE=700 -Du_int=unsigned\ int -Du_char=unsigned\ char -Du_short=unsigned\ short ${COMMON_CXX_FLAGS}" \
#     -S .
# cmake --build build-visionos-sim --config Release -- -quiet

# # Add tvOS builds (might need the same u_int definitions as watchOS and visionOS)
# echo "Building for tvOS simulator..."
# cmake -B build-tvos-sim -G Xcode \
#     "${COMMON_CMAKE_ARGS[@]}" \
#     -DCMAKE_OSX_DEPLOYMENT_TARGET=${TVOS_MIN_OS_VERSION} \
#     -DCMAKE_SYSTEM_NAME=tvOS \
#     -DCMAKE_OSX_SYSROOT=appletvsimulator \
#     -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
#     -DGGML_METAL=ON \
#     -DCMAKE_XCODE_ATTRIBUTE_SUPPORTED_PLATFORMS=appletvsimulator \
#     -DCMAKE_C_FLAGS="${COMMON_C_FLAGS}" \
#     -DCMAKE_CXX_FLAGS="${COMMON_CXX_FLAGS}" \
#     -S .
# cmake --build build-tvos-sim --config Release -- -quiet

# echo "Building for tvOS devices..."
# cmake -B build-tvos-device -G Xcode \
#     "${COMMON_CMAKE_ARGS[@]}" \
#     -DCMAKE_OSX_DEPLOYMENT_TARGET=${TVOS_MIN_OS_VERSION} \
#     -DCMAKE_SYSTEM_NAME=tvOS \
#     -DCMAKE_OSX_SYSROOT=appletvos \
#     -DCMAKE_OSX_ARCHITECTURES="arm64" \
#     -DGGML_METAL=ON \
#     -DCMAKE_XCODE_ATTRIBUTE_SUPPORTED_PLATFORMS=appletvos \
#     -DCMAKE_C_FLAGS="${COMMON_C_FLAGS}" \
#     -DCMAKE_CXX_FLAGS="${COMMON_CXX_FLAGS}" \
#     -S .
# cmake --build build-tvos-device --config Release -- -quiet

# Setup frameworks and copy binaries and headers
echo "Setting up framework structures..."
setup_framework_structure "build-ios-sim" ${IOS_MIN_OS_VERSION} "ios"
setup_framework_structure "build-ios-device" ${IOS_MIN_OS_VERSION} "ios"
setup_framework_structure "build-macos" ${MACOS_MIN_OS_VERSION} "macos"
# Mac Catalyst slice dropped: no app target supports Catalyst, and the slice does not link the app bridge # wangqi modified 2026-11-24
# setup_framework_structure "build-maccatalyst" ${IOS_MIN_OS_VERSION} "maccatalyst"
#setup_framework_structure "build-visionos" ${VISIONOS_MIN_OS_VERSION} "visionos"
#setup_framework_structure "build-visionos-sim" ${VISIONOS_MIN_OS_VERSION} "visionos"
#setup_framework_structure "build-tvos-sim" ${TVOS_MIN_OS_VERSION} "tvos"
#setup_framework_structure "build-tvos-device" ${TVOS_MIN_OS_VERSION} "tvos"

# Create dynamic libraries from static libraries
echo "Creating dynamic libraries from static libraries..."
combine_static_libraries "build-ios-sim" "Release-iphonesimulator" "ios" "true"
combine_static_libraries "build-ios-device" "Release-iphoneos" "ios" "false"
combine_static_libraries "build-macos" "Release" "macos" "false"
# Mac Catalyst slice dropped: no app target supports Catalyst, and the slice does not link the app bridge # wangqi modified 2026-11-24
# combine_static_libraries "build-maccatalyst" "Release" "maccatalyst" "false"
#combine_static_libraries "build-visionos" "Release-xros" "visionos" "false"
#combine_static_libraries "build-visionos-sim" "Release-xrsimulator" "visionos" "true"
#combine_static_libraries "build-tvos-sim" "Release-appletvsimulator" "tvos" "true"
#combine_static_libraries "build-tvos-device" "Release-appletvos" "tvos" "false"

# Create XCFramework with correct debug symbols paths
echo "Creating XCFramework..."
# Mac Catalyst slice dropped: no app target supports Catalyst, and the slice does not link the app bridge # wangqi modified 2026-11-24
# (removed from both commands below:)
#     -framework $(pwd)/build-maccatalyst/framework/llama.framework \
#     -debug-symbols $(pwd)/build-maccatalyst/dSYMs/llama.dSYM \
echo xcodebuild -create-xcframework \
    -framework $(pwd)/build-ios-sim/framework/llama.framework \
    -debug-symbols $(pwd)/build-ios-sim/dSYMs/llama.dSYM \
    -framework $(pwd)/build-ios-device/framework/llama.framework \
    -debug-symbols $(pwd)/build-ios-device/dSYMs/llama.dSYM \
    -framework $(pwd)/build-macos/framework/llama.framework \
    -debug-symbols $(pwd)/build-macos/dSYMs/llama.dSYM \
    -output $(pwd)/build-apple/llama.xcframework
xcodebuild -create-xcframework \
    -framework $(pwd)/build-ios-sim/framework/llama.framework \
    -debug-symbols $(pwd)/build-ios-sim/dSYMs/llama.dSYM \
    -framework $(pwd)/build-ios-device/framework/llama.framework \
    -debug-symbols $(pwd)/build-ios-device/dSYMs/llama.dSYM \
    -framework $(pwd)/build-macos/framework/llama.framework \
    -debug-symbols $(pwd)/build-macos/dSYMs/llama.dSYM \
    -output $(pwd)/build-apple/llama.xcframework

# wangqi 2026-05-22: explicit success check. xcodebuild can occasionally report
# success on stderr while producing an empty xcframework; this catches it.
if [ ! -d "$(pwd)/build-apple/llama.xcframework/ios-arm64" ]; then
    echo "ERROR: xcframework was not produced at build-apple/llama.xcframework/ios-arm64"
    exit 1
fi
echo "Verified: build-apple/llama.xcframework/ios-arm64 present"

# every slice must ship the precompiled Metal library # wangqi modified 2026-11-27
if [[ "$GGML_METAL_EMBED_LIBRARY" == "OFF" ]]; then
    for slice in ios-arm64 ios-arm64_x86_64-simulator macos-arm64_x86_64; do
        if [ -z "$(find "$(pwd)/build-apple/llama.xcframework/${slice}" -name default.metallib -print -quit)" ]; then
            echo "ERROR: default.metallib missing from build-apple/llama.xcframework/${slice}"
            exit 1
        fi
    done
    echo "Verified: default.metallib present in every slice"
fi

echo "Done"
