// macOS only: the system "Reduce motion" accessibility setting (System Settings >
// Accessibility > Display). Read on demand; it is a cheap property read.
#include "Motion.h"

#import <AppKit/AppKit.h>

namespace vela::motion {

bool systemReducesMotion() {
    @autoreleasepool {
        return [[NSWorkspace sharedWorkspace] accessibilityDisplayShouldReduceMotion] == YES;
    }
}

}  // namespace vela::motion
