#!/bin/sh
# The Puzzle Pits for iOS: armv7, iOS 8.0 and newer (an iPad 2 and up),
# built on Linux, as dist/puzzle-pits-VERSION-ios-armv7.ipa, fake-signed
# with ldid (for a jailbroken device: install it with AppSync, Filza or
# similar).
#
#   sh packaging/ios/build.sh          (from the repository; or zig build ios)
#
# Zig cannot target 32-bit iOS, so this drives an iOS toolchain's clang and
# ld64 itself. The first run fetches, into IOS_TOOLCHAIN (default: a folder
# .ios-toolchain beside the repository), each pinned:
#   - the Theos project's Linux iOS toolchain (L1ghtmann/llvm-project): clang
#     19, ld64 956.6 (cctools-port), libtapi, ldid
#   - the iPhoneOS 11.2 SDK, as Xcode 9.2 had it (xybp888/iOS-SDKs): its
#     .tbd stubs still have armv7 (theos/sdks' copies keep only the symbols
#     all their archs share, without armv7's own such as __divsi3), and SDL
#     2.0.22 needs an SDK of iOS 11 or newer; what is newer than iOS 8 in it
#     is checked below. Under Apple's Xcode and SDKs Agreement: fetched,
#     never kept in the repository
#   - SDL 2.0.22, the last SDL2 whose iOS deployment target is 8.0 (2.24.0
#     moved it to 9.0), built here into a static library once
# Needs: curl, git, xz, zip, glibc 2.38+ (the toolchain
# was built on Ubuntu 24.04).
set -eu

repo=$(cd "$(dirname "$0")/../.." && pwd)
tc=${IOS_TOOLCHAIN:-$(dirname "$repo")/.ios-toolchain}
version=${VERSION:-$(git -C "$repo" describe --tags 2>/dev/null | sed 's/^v//' || true)}
version=${version:-0.0}

TOOLCHAIN_TAG=main-update_3-eabca92
TOOLCHAIN_SHA256=cc9fbc7f8a3f9336f926cd4fb7cc2233a17b2ba40504cc8c0ff3211bd9df27e3
SDKS_REPO=https://github.com/xybp888/iOS-SDKs.git
SDKS_COMMIT=4a48e5409f8ea6ac422c44d91b86fa0f8ae010ff
SDK_NAME=iPhoneOS11.2.sdk
SDL_VERSION=2.0.22
SDL_SHA256=fe7cbf3127882e3fc7259a75a0cb585620272c51745d3852ab9dd87960697f2e
MIN_IOS=8.0

mkdir -p "$tc"
check() { # file sha256
    echo "$2  $1" | sha256sum -c --quiet - || { echo "$1: not the file expected" >&2; rm -f "$1"; exit 1; }
}

# ---- the toolchain
bin=$tc/linux/iphone/bin
if [ ! -x "$bin/ld" ]; then
    echo "fetching the iOS toolchain ($TOOLCHAIN_TAG)"
    curl -fL --retry 3 -o "$tc/iOSToolchain.tar.xz" \
        "https://github.com/L1ghtmann/llvm-project/releases/download/$TOOLCHAIN_TAG/iOSToolchain-x86_64.tar.xz"
    check "$tc/iOSToolchain.tar.xz" $TOOLCHAIN_SHA256
    tar xJf "$tc/iOSToolchain.tar.xz" -C "$tc"
    rm "$tc/iOSToolchain.tar.xz"
    # LLVM's own libraries and headers, for building against it: not needed
    rm -rf "$tc"/linux/iphone/lib/*.a "$tc/linux/iphone/include"
fi

# ---- the SDK
sdk=$tc/sdks/$SDK_NAME
if [ ! -d "$sdk/usr/lib" ]; then
    echo "fetching the $SDK_NAME ($SDKS_REPO $SDKS_COMMIT)"
    rm -rf "$tc/sdks"
    git init -q "$tc/sdks"
    git -C "$tc/sdks" remote add origin $SDKS_REPO
    git -C "$tc/sdks" sparse-checkout set "$SDK_NAME"
    git -C "$tc/sdks" fetch -q --depth 1 --filter=blob:none origin $SDKS_COMMIT
    git -C "$tc/sdks" checkout -q FETCH_HEAD
fi

target="-target armv7-apple-ios$MIN_IOS -isysroot $sdk"
cc="$bin/clang $target"
# what the SDK has that iOS 8 lacks, used without a check, is an error in
# the game; SDL checks at run time in ways the compiler cannot see
# (respondsToSelector:), so its warnings are kept to read, in
# $sdl/availability.txt
avail="-Werror=unguarded-availability -Werror=unguarded-availability-new"

# ---- SDL2, static, for armv7
sdl=$tc/sdl-$SDL_VERSION-armv7-ios$MIN_IOS
if [ ! -f "$sdl/lib/libSDL2.a" ]; then
    echo "building SDL $SDL_VERSION"
    src=$tc/SDL2-$SDL_VERSION
    if [ ! -d "$src" ]; then
        curl -fL --retry 3 -o "$tc/SDL2-$SDL_VERSION.tar.gz" \
            "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/SDL2-$SDL_VERSION.tar.gz"
        check "$tc/SDL2-$SDL_VERSION.tar.gz" $SDL_SHA256
        tar xzf "$tc/SDL2-$SDL_VERSION.tar.gz" -C "$tc"
    fi
    obj=$sdl/obj
    rm -rf "$sdl"
    mkdir -p "$obj" "$sdl/lib" "$sdl/include"
    # the folders of SDL_config_iphoneos.h's drivers (its Xcode project's
    # iOS library); every file in them is guarded by its driver's setting
    dirs="src src/atomic src/audio src/audio/coreaudio src/audio/dummy src/audio/disk
        src/cpuinfo src/dynapi src/events src/file src/file/cocoa src/filesystem/cocoa
        src/haptic src/haptic/dummy src/joystick src/joystick/iphoneos src/joystick/virtual
        src/joystick/hidapi src/joystick/steam src/hidapi src/libm src/loadso/dlopen
        src/locale src/locale/macosx src/misc src/misc/ios src/power src/power/uikit
        src/render src/render/opengles src/render/opengles2 src/render/software
        src/sensor src/sensor/coremotion src/sensor/dummy src/stdlib src/thread
        src/thread/pthread src/timer src/timer/unix src/video src/video/uikit
        src/video/dummy src/video/yuv2rgb"
    n=0 pids="" failed=0
    for d in $dirs; do
        for f in "$src/$d"/*.c "$src/$d"/*.m; do
            [ -f "$f" ] || continue
            n=$((n + 1))
            o=$obj/$(echo "${f#$src/}" | tr / _).o
            case $f in *.m) lang="-fobjc-arc";; *) lang="";; esac
            $cc -O2 -DNDEBUG -I"$src/include" $lang -Wunguarded-availability -Wno-deprecated-declarations \
                -c "$f" -o "$o" 2>"$o.log" || { cat "$o.log" >&2; false; } &
            pids="$pids $!"
            if [ $((n % 8)) -eq 0 ]; then
                for p in $pids; do wait $p || failed=1; done
                pids=""
            fi
        done
    done
    for p in $pids; do wait $p || failed=1; done
    [ $failed = 0 ] || { echo "SDL did not compile" >&2; exit 1; }
    grep -h "only available on" "$obj"/*.log | sort -u > "$sdl/availability.txt" || true
    echo "SDL: $(wc -l < "$sdl/availability.txt") uses of what is newer than iOS $MIN_IOS, each to be checked at run time ($sdl/availability.txt)"
    # SDL's main for iOS: UIKit's app delegate, which calls the game's
    # main (SDL_main)
    $cc -O2 -I"$src/include" -c "$src/src/main/uikit/SDL_uikit_main.c" -o "$sdl/lib/SDL_uikit_main.o"
    "$bin/llvm-ar" rcs "$sdl/lib/libSDL2.a" "$obj"/*.o
    # the game includes <SDL2/SDL.h>
    mkdir -p "$sdl/include/SDL2"
    cp "$src"/include/*.h "$sdl/include/SDL2/"
    rm -rf "$obj"
fi

# ---- the game
out=$repo/zig-out/ios
rm -rf "$out"
mkdir -p "$out"
flags="-std=gnu11 -I$repo -I$sdl/include -funsigned-char -fno-strict-aliasing -Wno-pointer-sign
    -Wno-unknown-pragmas -Wno-unused-variable -Wno-unused-but-set-variable -DUSE_SDL -D_GNU_SOURCE=1"
for f in ENV.C FILE.C GFX.C LOAD.C PITS.C sdl_compat.c sdl_touch.c; do
    # no SDL_MAIN_HANDLED: SDL's UIKit main starts the app and calls main
    $cc -O2 $flags $avail -x c -c "$repo/$f" -o "$out/$f.o" 2>"$out/$f.log" || { cat "$out/$f.log" >&2; exit 1; }
done
$cc -O2 -fobjc-arc $avail -c "$repo/packaging/ios/os_version.m" -o "$out/os_version.o"
# ld64 reads this SDK's .tbd stubs (which also list the simulator's
# archs) as a simulator's and says so for each: true for them, not for
# armv7, so those lines are left out
$cc -fuse-ld="$bin/ld" -o "$out/PuzzlePits" "$out"/*.o "$sdl/lib/SDL_uikit_main.o" "$sdl/lib/libSDL2.a" \
    -framework AudioToolbox -framework AVFoundation -framework CoreAudio -framework CoreGraphics \
    -framework CoreMotion -framework Foundation -framework GameController -framework OpenGLES \
    -framework QuartzCore -framework UIKit -liconv -lm -dead_strip \
    2>&1 | grep -v "built for iOS Simulator" >&2 || true
[ -x "$out/PuzzlePits" ] || { echo "linking failed" >&2; exit 1; }

# ---- the app: the program, its data, Info.plist, the icons; fake-signed
app=$out/Payload/PuzzlePits.app
mkdir -p "$app"
cp "$out/PuzzlePits" "$app/"
cp -R "$repo"/PITS95/* "$app/"
rm -f "$app/PITS.EXE" # the DOS game, not needed here
cp "$repo"/packaging/ios/Icon-*.png "$app/"
build=$(git -C "$repo" rev-list --count HEAD 2>/dev/null || echo 1)
short=$(echo "$version" | sed 's/[^0-9.].*//'); short=${short:-0.0}
sed -e "s/@VERSION@/$short/" -e "s/@BUILD@/$build/" "$repo/packaging/ios/Info.plist" > "$app/Info.plist"
printf 'APPL????' > "$app/PkgInfo"
"$bin/ldid" -S "$app/PuzzlePits"

mkdir -p "$repo/dist"
ipa=$repo/dist/puzzle-pits-$version-ios-armv7.ipa
rm -f "$ipa"
(cd "$out" && zip -qr -X "$ipa" Payload)
echo "$ipa"
