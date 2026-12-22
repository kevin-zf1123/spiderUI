#import <AppKit/AppKit.h>
#include "../src/input_apple.hpp"
#include <iostream>

// Model the fields AppKit delivers to the application. Utilities can change
// the signed deltas without changing the device direction flag.
@interface ScrollSample : NSObject
@property BOOL hasPreciseScrollingDeltas;
@property(getter=isDirectionInvertedFromDevice) BOOL directionInvertedFromDevice;
@property NSEventPhase phase;
@property NSEventPhase momentumPhase;
@property CGFloat deltaX;
@property CGFloat deltaY;
@property CGFloat scrollingDeltaX;
@property CGFloat scrollingDeltaY;
@end
@implementation ScrollSample
@end

int main() {
    using namespace spiderui;
    @autoreleasepool {
        auto* sample = [ScrollSample new];
        auto check = [&](Input type, Device device, float x, float y) {
            Event event;
            detail::translate_scroll((NSEvent*)sample, event);
            if (event.device != device || event.type != type || event.wheel.x != x || event.wheel.y != y)
                throw std::runtime_error("Unexpected AppKit scroll direction, device or units");
        };
        for (bool flipped : {false, true}) {
            sample.directionInvertedFromDevice = flipped;
            for (float sign : {-1.f, 1.f}) {
                sample.hasPreciseScrollingDeltas = NO;
                sample.phase = sample.momentumPhase = NSEventPhaseNone;
                sample.deltaX = sign * .5;
                sample.deltaY = -sign * 1.25;
                check(Input::Wheel, Device::Mouse, -sign, -2 * sign);
                sample.hasPreciseScrollingDeltas = YES;
                sample.scrollingDeltaX = -sign * 2.5;
                sample.scrollingDeltaY = sign * 5.;
                check(Input::Wheel, Device::Mouse, sign * .25f, sign * .5f);
                sample.phase = NSEventPhaseChanged;
                check(Input::Pan, Device::Trackpad, -sign * 2.5f, sign * 5);
                sample.phase = NSEventPhaseNone;
                sample.momentumPhase = NSEventPhaseChanged;
                check(Input::Pan, Device::Trackpad, -sign * 2.5f, sign * 5);
            }
        }
        std::cout << "Wheel, precise wheel, trackpad and momentum deltas follow the delivered event\n";
    }
}
