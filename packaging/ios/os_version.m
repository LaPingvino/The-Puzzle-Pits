// The check behind @available / __builtin_available (SDL's game-controller
// code uses it), which Xcode's clang finds in its own compiler-rt and the
// Linux toolchain has none of for iOS: is the system at least this
// version? NSProcessInfo says which it is from iOS 8 on.
#import <Foundation/Foundation.h>

static NSOperatingSystemVersion os_version(void) {
    static NSOperatingSystemVersion v;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        v = [[NSProcessInfo processInfo] operatingSystemVersion];
    });
    return v;
}

int32_t __isOSVersionAtLeast(int32_t major, int32_t minor, int32_t subminor) {
    NSOperatingSystemVersion v = os_version();
    if (v.majorVersion != major) return v.majorVersion > major;
    if (v.minorVersion != minor) return v.minorVersion > minor;
    return v.patchVersion >= subminor;
}

// platform: iOS, the only one this program runs on
int32_t __isPlatformVersionAtLeast(uint32_t platform, uint32_t major, uint32_t minor, uint32_t subminor) {
    (void)platform;
    return __isOSVersionAtLeast((int32_t)major, (int32_t)minor, (int32_t)subminor);
}
