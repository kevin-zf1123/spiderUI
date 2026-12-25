#include "input_apple.hpp"
#import <AppKit/AppKit.h>
#import <IOKit/hidsystem/IOLLEvent.h>
#import <QuartzCore/QuartzCore.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace {
unsigned mods(NSEventModifierFlags flags) {
    using namespace spiderui;
    return ((flags & NSEventModifierFlagCommand) ? unsigned(Command) : 0) |
           ((flags & NSEventModifierFlagControl) ? unsigned(Control) : 0) |
           ((flags & NSEventModifierFlagShift) ? unsigned(Shift) : 0) |
           ((flags & NSEventModifierFlagOption) ? unsigned(Alt) : 0);
}
spiderui::Point localPoint(NSView* view, NSPoint at) {
    const auto b = view.bounds;
    return {float(at.x - NSMinX(b)), float(view.isFlipped ? at.y - NSMinY(b) : NSMaxY(b) - at.y)};
}
} // namespace

// Sidecar direct touches never pass through NSEvent monitors. Keep the
// AppKit recognizer alive until the last finger leaves, and let Scene apply
// the same pen priority, tap counts and transforms as on iPad.
@interface SpiderDirectTouches : NSGestureRecognizer <NSGestureRecognizerDelegate> {
    NSMutableDictionary<id<NSCopying>, NSNumber*>* identities_;
    std::map<std::uint64_t, spiderui::Event> active_;
    std::function<bool(spiderui::Event)> emit_;
}
- (instancetype)initWithEmitter:(std::function<bool(spiderui::Event)>)emit;
- (void)detach;
@end

@implementation SpiderDirectTouches
- (instancetype)initWithEmitter:(std::function<bool(spiderui::Event)>)emit {
    if ((self = [super initWithTarget:nil action:nil])) {
        identities_ = [NSMutableDictionary new];
        emit_ = std::move(emit);
        self.delegate = self;
        self.allowedTouchTypes = NSTouchTypeMaskDirect;
    }
    return self;
}
- (BOOL)gestureRecognizer:(NSGestureRecognizer*)recognizer shouldAttemptToRecognizeWithEvent:(NSEvent*)event {
    // This delegate method is for mouse sequences only.
    return NO;
}
- (BOOL)gestureRecognizer:(NSGestureRecognizer*)recognizer shouldReceiveTouch:(NSTouch*)touch {
    return touch.type == NSTouchTypeDirect;
}
- (void)forward:(NSEvent*)event phase:(NSTouchPhase)phase input:(spiderui::Input)type {
    using namespace spiderui;
    NSView* view = self.view;
    if (!view || !emit_)
        return;
    for (NSTouch* touch in [event touchesMatchingPhase:phase inView:view]) {
        if (touch.type != NSTouchTypeDirect)
            continue;
        NSNumber* number = identities_[touch.identity];
        if (type == Input::Down) {
            if (number)
                continue;
            static std::uint64_t next = 0; // AppKit thread, unique across panel windows.
            number = @(++next);
            identities_[touch.identity] = number;
        } else if (!number) {
            continue;
        }
        const auto key = number.unsignedLongLongValue;
        auto& packet = active_[key];
        packet.type = type;
        packet.device = Device::Touch;
        packet.pointer = key;
        packet.position = localPoint(view, [touch locationInView:view]);
        packet.modifiers = mods(event.modifierFlags);
        packet.time_ns = std::uint64_t(std::llround(event.timestamp * 1e9));
        emit_(packet);
        if (type == Input::Up || type == Input::Cancel) {
            [identities_ removeObjectForKey:touch.identity];
            active_.erase(key);
        }
    }
    if (active_.empty()) {
        if (self.state == NSGestureRecognizerStateBegan || self.state == NSGestureRecognizerStateChanged)
            self.state = type == Input::Cancel ? NSGestureRecognizerStateCancelled : NSGestureRecognizerStateEnded;
    } else {
        self.state = self.state == NSGestureRecognizerStatePossible ? NSGestureRecognizerStateBegan
                                                                     : NSGestureRecognizerStateChanged;
    }
}
- (void)touchesBeganWithEvent:(NSEvent*)event {
    [super touchesBeganWithEvent:event];
    [self forward:event phase:NSTouchPhaseBegan input:spiderui::Input::Down];
}
- (void)touchesMovedWithEvent:(NSEvent*)event {
    [super touchesMovedWithEvent:event];
    [self forward:event phase:NSTouchPhaseMoved input:spiderui::Input::Move];
}
- (void)touchesEndedWithEvent:(NSEvent*)event {
    [super touchesEndedWithEvent:event];
    [self forward:event phase:NSTouchPhaseEnded input:spiderui::Input::Up];
}
- (void)touchesCancelledWithEvent:(NSEvent*)event {
    [super touchesCancelledWithEvent:event];
    [self forward:event phase:NSTouchPhaseCancelled input:spiderui::Input::Cancel];
}
- (void)reset {
    if (emit_)
        for (auto& [_, packet] : active_) {
            packet.type = spiderui::Input::Cancel;
            emit_(packet);
        }
    active_.clear();
    [identities_ removeAllObjects];
    [super reset];
}
- (void)detach {
    emit_ = {};
    [self.view removeGestureRecognizer:self];
}
@end

// NSView follows a window when it moves between displays. Pulse delivery
// runs on the AppKit thread, just like the local NSEvent monitor.
// This view supplies only the background. SDL owns all pointer events.
@interface SpiderPanelMaterial : NSVisualEffectView
@end
@implementation SpiderPanelMaterial
- (NSView*)hitTest:(NSPoint)point { return nil; }
@end

@interface SpiderFramePulse : NSObject
@property(nonatomic) BOOL ready;
@property(nonatomic) CFTimeInterval lastPresented;
- (void)tick:(CADisplayLink*)link;
@end
@implementation SpiderFramePulse
- (void)tick:(CADisplayLink*)link {
    if (_ready) {
        link.paused = YES;
    }
    _ready = YES;
}
@end
namespace spiderui::detail {
void translate_scroll(NSEvent* ns, Event& event) {
    // AppKit and scroll utilities have already chosen the direction. Phases
    // distinguish two-finger pans (including inertia) from wheel input.
    if (ns.hasPreciseScrollingDeltas &&
        (ns.phase != NSEventPhaseNone || ns.momentumPhase != NSEventPhaseNone)) {
        event.device = Device::Trackpad;
        event.type = Input::Pan;
        event.wheel = {float(ns.scrollingDeltaX), float(ns.scrollingDeltaY)};
        return;
    }
    event.device = Device::Mouse;
    event.type = Input::Wheel;
    // Use the same axes and units as SDL's Cocoa fallback. A smooth wheel
    // may send many fractional steps for a single physical notch.
    if (ns.hasPreciseScrollingDeltas) {
        event.wheel = {-float(ns.scrollingDeltaX) * .1f, float(ns.scrollingDeltaY) * .1f};
    } else {
        auto tick = [](double d) { return float(d < 0 ? std::floor(d) : std::ceil(d)); };
        event.wheel = {-tick(ns.deltaX), tick(ns.deltaY)};
    }
}
namespace {
// This monitor belongs to the app's own window. Preserve chronological order
// with key presses by enqueueing one SDL user event per complete AppKit packet.
class WindowInput final : public AppleInput {
    struct Tip {
        bool eraser{}, down{};
        unsigned buttons{};
        std::uint64_t packet{};
        unsigned vendor{}, tablet{};
        bool rotation{}, contact_eraser{};
        Point point{};
    };
    std::map<NSUInteger, Tip> tips_;
    NSCursor* active_cursor_;
    Picture pointer_, retina_;
    bool suspended_rects_{};
    int hotspot_x_{}, hotspot_y_{};
    void release_cursor() {
        if (!active_cursor_ && !suspended_rects_)
            return;
        if (suspended_rects_) {
            [owner_ enableCursorRects];
            [owner_ invalidateCursorRectsForView:owner_.contentView];
            suspended_rects_ = false;
        }
        if (NSApp.isActive && NSCursor.currentCursor == active_cursor_)
            [NSCursor.arrowCursor set];
        active_cursor_ = nil;
        pointer_.reset();
        retina_.reset();
    }
    NSWindow* owner_;
    id monitor_, foreground_;
    ActivationContact activation_;
    bool mouse_press_{};
    std::function<bool(Event)> emit_;
    std::function<void()> pencil_tap_;
    SpiderDirectTouches* direct_;
    bool moved_events_;
    bool coalescing_;
    SpiderFramePulse* pulse_;
    CADisplayLink* clock_;
    double magnification_{1};
    bool handle(NSEvent* ns) {
        const auto type = ns.type;
        if (type == NSEventTypeChangeMode) {
            if (!pencil_tap_ || !NSApp.isActive || (ns.window ? ns.window != owner_ : !owner_.isKeyWindow))
                return false;
            pencil_tap_();
            return true;
        }
        const bool press = type == NSEventTypeLeftMouseDown || type == NSEventTypeRightMouseDown ||
                           type == NSEventTypeOtherMouseDown;
        const bool release = type == NSEventTypeLeftMouseUp || type == NSEventTypeRightMouseUp ||
                             type == NSEventTypeOtherMouseUp;
        const bool primary = type == NSEventTypeLeftMouseDown || type == NSEventTypeLeftMouseUp ||
                             type == NSEventTypeLeftMouseDragged;
        if (owner_ && (ns.window == owner_ || (!ns.window && owner_.isKeyWindow)) &&
            (primary || type == NSEventTypeTabletPoint ||
             (type == NSEventTypeMouseMoved && ns.subtype == NSEventSubtypeTabletPoint))) {
            const bool down = primary ? type != NSEventTypeLeftMouseUp : (ns.buttonMask & NSEventButtonMaskPenTip);
            const bool active = NSApp.isActive;
            if (activation_.ignore(ns.timestamp, active, type == NSEventTypeLeftMouseDown, down)) {
                // Let AppKit make the inactive window key. Consume only the
                // continuation once the application is already active.
                if (!down)
                    mouse_press_ = false;
                return active && owner_.isKeyWindow;
            }
        }
        if ((press || release) && owner_ && ns.window == owner_ &&
            ns.subtype != NSEventSubtypeTabletPoint && ns.subtype != NSEventSubtypeTabletProximity) {
            if (type == NSEventTypeLeftMouseDown)
                mouse_press_ = true;
            if (type == NSEventTypeLeftMouseUp && !std::exchange(mouse_press_, false)) {
                // Some tablet drivers strip the tablet subtype from the
                // release. Only pair an unmatched left release to a unique
                // pen contact. An independent mouse click stays independent.
                auto hit = tips_.end();
                for (auto i = tips_.begin(); i != tips_.end(); ++i) {
                    if (!i->second.down)
                        continue;
                    if (hit != tips_.end()) {
                        hit = tips_.end();
                        break;
                    }
                    hit = i;
                }
                if (hit != tips_.end()) {
                    auto& tip = hit->second;
                    Event lift{};
                    lift.type = Input::Up;
                    lift.device = tip.contact_eraser ? Device::Eraser : Device::Pen;
                    lift.pointer = hit->first;
                    lift.position = tip.point;
                    lift.time_ns = std::uint64_t(std::llround(ns.timestamp * 1e9));
                    lift.modifiers = mods(ns.modifierFlags);
                    lift.pressure = 0;
                    lift.button = 1;
                    lift.buttons = tip.buttons;
                    lift.pen_packet = ++tip.packet;
                    lift.pen_vendor = tip.vendor;
                    lift.pen_tablet = tip.tablet;
                    if (emit_(std::move(lift))) {
                        tip.down = false;
                        return true;
                    }
                }
            }
            // SDL button packets use the last motion position. A click can
            // arrive with no preceding motion, particularly on focus changes.
            auto* view = owner_.contentView;
            const auto at = [view convertPoint:ns.locationInWindow fromView:nil];
            const auto b = view.bounds;
            if (!press || NSPointInRect(at, b)) {
                Event edge{};
                edge.type = press ? Input::Down : Input::Up;
                edge.device = Device::Mouse;
                edge.position = localPoint(view, at);
                edge.modifiers = mods(ns.modifierFlags);
                edge.button = ns.buttonNumber == 1 ? SDL_BUTTON_RIGHT :
                              ns.buttonNumber == 2 ? SDL_BUTTON_MIDDLE : unsigned(ns.buttonNumber + 1);
                emit_(std::move(edge));
            }
            return false;
        }
        const bool pad = type == NSEventTypeMagnify || type == NSEventTypeSmartMagnify ||
                         type == NSEventTypeRotate || type == NSEventTypeSwipe || type == NSEventTypeScrollWheel;
        const bool proximity =
            !pad && (type == NSEventTypeTabletProximity ||
                     (type != NSEventTypeTabletPoint && ns.subtype == NSEventSubtypeTabletProximity));
        if (!owner_ || (!owner_.isKeyWindow && !(pad && NSApp.isActive && ns.window==owner_)) ||
            (ns.window && ns.window != owner_))
            return false;
        if (!pad && !proximity && type != NSEventTypeTabletPoint && ns.subtype != NSEventSubtypeTabletPoint)
            return false;
        Event e;
        const bool scroll = type == NSEventTypeScrollWheel;
        if (scroll)
            translate_scroll(ns, e);
        e.modifiers = mods(ns.modifierFlags);
        e.time_ns = std::uint64_t(std::llround(ns.timestamp * 1e9));
        auto* view = owner_.contentView;
        // Wacom may deliver proximity and then tablet points without an
        // NSWindow. Their screen coordinates must be projected to this view.
        NSPoint location = (proximity || (scroll && e.type == Input::Wheel)) ? owner_.mouseLocationOutsideOfEventStream
                           : ns.window          ? ns.locationInWindow
                                                : [owner_ convertPointFromScreen:ns.locationInWindow];
        auto at = [view convertPoint:location fromView:nil];
        const auto b = view.bounds;
        e.position = localPoint(view, at);
        if (proximity) {
            e.pointer = ns.deviceID;
            e.pressure = 0;
            if (ns.enteringProximity) {
                auto& tip = tips_[ns.deviceID];
                // A repeated proximity report while the tip is down is not a new stroke.
                if (!tip.down)
                    tip = {};
                tip.vendor = e.pen_vendor = unsigned(ns.vendorID);
                tip.tablet = e.pen_tablet = unsigned(ns.tabletID);
                tip.rotation = e.pen_rotation = (ns.capabilityMask & NX_TABLET_CAPABILITY_ROTATIONMASK)!=0;
                tip.eraser = ns.pointingDeviceType == NSPointingDeviceTypeEraser;
                tip.point = e.position;
                e.type = Input::ProximityIn;
                e.device = tip.eraser ? Device::Eraser : Device::Pen;
                if (NSPointInRect(at, b))
                    emit_(e);
            } else {
                auto it = tips_.find(ns.deviceID);
                e.type = Input::ProximityOut;
                e.device = it != tips_.end() && it->second.eraser ? Device::Eraser : Device::Pen;
                if (it != tips_.end()) {
                    e.position = it->second.point;
                    tips_.erase(it);
                }
                emit_(e);
            }
            return true;
        }
        if (scroll)
            return NSPointInRect(at, b) && (e.wheel.x || e.wheel.y) && emit_(e);
        if (pad) {
            if (!NSPointInRect(at, b))
                return false;
            e.device = Device::Trackpad;
            switch (type) {
            case NSEventTypeMagnify: {
                if (ns.phase == NSEventPhaseBegan)
                    magnification_ = 1;
                double next = magnification_ + ns.magnification;
                if (next <= 0 || !std::isfinite(next))
                    return false;
                e.type = Input::Magnify;
                e.wheel.y = float(next / magnification_);
                magnification_ = (ns.phase == NSEventPhaseEnded || ns.phase == NSEventPhaseCancelled) ? 1 : next;
                break;
            }
            case NSEventTypeSmartMagnify:
                e.type = Input::SmartMagnify;
                break;
            case NSEventTypeRotate:
                e.type = Input::Rotate;
                e.rotation = -ns.rotation;
                break;
            case NSEventTypeSwipe:
                e.type = Input::Swipe;
                e.wheel = {float(ns.deltaX), float(ns.deltaY)};
                break;
            default:
                return false;
            }
            return emit_(e);
        }
        // Some drivers begin reporting points before the app gets proximity.
        // deviceID and buttonMask are present on point events in either case.
        e.pointer = ns.deviceID;
        auto& tip = tips_[e.pointer];
        if (!tip.down && !NSPointInRect(at, b))
            return false;
        const auto mask = ns.buttonMask;
        const bool down = type != NSEventTypeLeftMouseUp &&
                          ((mask & NSEventButtonMaskPenTip) != 0 || type == NSEventTypeLeftMouseDown ||
                           (type == NSEventTypeLeftMouseDragged && tip.down));
        if (down && !tip.down) tip.contact_eraser=tip.eraser;
        e.device = ((tip.down || down) ? tip.contact_eraser : tip.eraser) ? Device::Eraser : Device::Pen;
        e.type = down != tip.down ? (down ? Input::Down : Input::Up) : Input::Move;
        e.pen_vendor = tip.vendor;
        e.pen_tablet = tip.tablet;
        if (down || tip.down) {
            if (e.type == Input::Down)
                tip.packet = 0;
            e.pen_packet = ++tip.packet;
        }
        e.pressure = std::clamp(ns.pressure, 0.f, 1.f);
        e.tilt_x = std::clamp(float(ns.tilt.x) * 90.f, -90.f, 90.f);
        e.tilt_y = std::clamp(float(-ns.tilt.y) * 90.f, -90.f, 90.f);
        e.rotation = std::isfinite(ns.rotation) ? ns.rotation : 0;
        e.pen_rotation = tip.rotation || e.rotation!=0;
        e.tangential = ns.tangentialPressure;
        e.button = 1;
        e.pressed = down;
        unsigned side =
            ((mask & NSEventButtonMaskPenLowerSide) ? 2u : 0u) | ((mask & NSEventButtonMaskPenUpperSide) ? 4u : 0u);
        e.buttons = side | (down ? 1u : 0u);
        if (!emit_(e))
            return false;
        for (unsigned i = 1; i <= 2; ++i) {
            auto flag = 1u << i;
            if ((side ^ tip.buttons) & flag) {
                e.type = Input::PenButton;
                e.button = i;
                e.pressed = bool(side & flag);
                emit_(e);
            }
        }
        tip.point = e.position;
        tip.down = down;
        tip.buttons = side;
        return true;
    }

public:
    WindowInput(NSWindow* window, std::function<bool(Event)> fn, std::function<void()> pencilTap)
        : owner_(window), emit_(std::move(fn)), pencil_tap_(std::move(pencilTap)),
          coalescing_(NSEvent.mouseCoalescingEnabled) {
        if (@available(macOS 27.0, *)) {
            direct_ = [[SpiderDirectTouches alloc] initWithEmitter:emit_];
            [owner_.contentView addGestureRecognizer:direct_];
        }
        if (@available(macOS 14.0, *)) {
            pulse_ = [SpiderFramePulse new];
            pulse_.ready = YES;
            clock_ = [owner_.contentView displayLinkWithTarget:pulse_ selector:@selector(tick:)];
            clock_.paused = YES;
            refresh_display();
            [clock_ addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
        }
        foreground_ = [NSNotificationCenter.defaultCenter
            addObserverForName:NSApplicationDidBecomeActiveNotification object:NSApp queue:nil
            usingBlock:^(NSNotification*) {
                activation_.foreground(NSProcessInfo.processInfo.systemUptime, (NSEvent.pressedMouseButtons & 1) != 0);
                mouse_press_ = false;
            }];
        moved_events_ = owner_.acceptsMouseMovedEvents;
        owner_.acceptsMouseMovedEvents = YES;
        NSEvent.mouseCoalescingEnabled = NO;
        constexpr NSEventMask mask =
            NSEventMaskTabletPoint | NSEventMaskTabletProximity | NSEventMaskLeftMouseDown |
            NSEventMaskLeftMouseDragged | NSEventMaskLeftMouseUp | NSEventMaskRightMouseDown |
            NSEventMaskRightMouseDragged | NSEventMaskRightMouseUp | NSEventMaskOtherMouseDown |
            NSEventMaskOtherMouseDragged | NSEventMaskOtherMouseUp | NSEventMaskMouseMoved |
            NSEventMaskScrollWheel | NSEventMaskMagnify | NSEventMaskSmartMagnify | NSEventMaskRotate |
            NSEventMaskSwipe | NSEventMaskChangeMode;
        monitor_ = [NSEvent addLocalMonitorForEventsMatchingMask:mask
                                                         handler:^NSEvent*(NSEvent* event) {
                                                           try {
                                                               return handle(event) ? nil : event;
                                                           } catch (...) {
                                                               return event;
                                                           }
                                                         }];
    }
    void refresh_display() override {
        if (@available(macOS 14.0, *)) {
            const auto top = float(owner_.screen.maximumFramesPerSecond);
            clock_.preferredFrameRateRange = top > 0 ? CAFrameRateRangeMake(top, top, top)
                                                     : CAFrameRateRangeDefault;
            pulse_.ready = YES;
            pulse_.lastPresented = 0;
        }
    }
    bool frame_ready() override {
        if (@available(macOS 14.0, *)) {
            if (!clock_ || !owner_.visible || !(owner_.occlusionState & NSWindowOcclusionStateVisible))
                return true;
            const auto now = CACurrentMediaTime();
            // Do not spend a display interval blocking AppKit in nextDrawable.
            // A screen change or suspended link must not strand a repaint.
            if (!pulse_.ready && clock_.duration > 0 && now - pulse_.lastPresented < 2 * clock_.duration)
                return false;
            pulse_.ready = NO;
            pulse_.lastPresented = now;
            clock_.paused = NO;
        }
        return true;
    }
    void delivered(Event& e) const override {
        if (e.pen_packet)
            e.input_age_ms = std::max(0., (CACurrentMediaTime() - double(e.time_ns) / 1e9) * 1000);
    }
    bool set_cursor(Picture pic, Picture large, int x, int y) override {
        if (!pic || !NSApp.isActive || !owner_.keyWindow) {
            release_cursor();
            return !pic;
        }
        if (!active_cursor_ || pointer_ != pic || retina_ != large || hotspot_x_ != x || hotspot_y_ != y) {
            @autoreleasepool {
                auto size = NSMakeSize(pic->width, pic->height);
                auto image = [[NSImage alloc] initWithSize:size];
                for (auto& bitmap : {pic, large}) {
                    if (!bitmap)
                        continue;
                    if (!bitmap->width || !bitmap->height ||
                        std::uint64_t(bitmap->width) * bitmap->height > bitmap->rgba.size() / 4)
                        return false;
                    auto rep =
                        [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                pixelsWide:bitmap->width
                                                                pixelsHigh:bitmap->height
                                                             bitsPerSample:8
                                                           samplesPerPixel:4
                                                                  hasAlpha:YES
                                                                  isPlanar:NO
                                                            colorSpaceName:NSDeviceRGBColorSpace
                                                              bitmapFormat:NSBitmapFormatAlphaNonpremultiplied
                                                               bytesPerRow:NSInteger(bitmap->width) * 4
                                                              bitsPerPixel:32];
                    if (!rep || !rep.bitmapData)
                        return false;
                    std::copy_n(
                        bitmap->rgba.begin(), std::size_t(bitmap->width) * bitmap->height * 4, rep.bitmapData);
                    rep.size = size;
                    [image addRepresentation:rep];
                }
                auto next = [[NSCursor alloc] initWithImage:image hotSpot:NSMakePoint(x, y)];
                if (!next)
                    return false;
                active_cursor_ = next;
                pointer_ = std::move(pic);
                retina_ = std::move(large);
                hotspot_x_ = x;
                hotspot_y_ = y;
            }
        }
        // SDL tracks a separate mouse focus. AppKit tablet events need not
        // generate any SDL mouse motion before the first pen hover.
        if (!suspended_rects_ && owner_.areCursorRectsEnabled) {
            [owner_ disableCursorRects];
            suspended_rects_ = true;
        }
        if (NSCursor.currentCursor != active_cursor_)
            [active_cursor_ set];
        return NSCursor.currentCursor == active_cursor_;
    }
    void reset() override {
        release_cursor();
        mouse_press_ = false;
        for (auto& [_, tip] : tips_) {
            tip.down = false;
            tip.buttons = 0;
        }
        magnification_ = 1;
    }
    ~WindowInput() override {
        [NSNotificationCenter.defaultCenter removeObserver:foreground_];
        [direct_ detach];
        release_cursor();
        if (@available(macOS 14.0, *))
            [clock_ invalidate];
        if (monitor_)
            [NSEvent removeMonitor:monitor_];
        owner_.acceptsMouseMovedEvents = moved_events_;
        NSEvent.mouseCoalescingEnabled = coalescing_;
    }
};
} // namespace
void apply_panel_material(SDL_Window* win, bool enabled, Theme theme, const Glass& glass) {
    auto* window=(__bridge NSWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(win),
                                                           SDL_PROP_WINDOW_COCOA_WINDOW_POINTER,nullptr);
    auto* host=window.contentView;
    SpiderPanelMaterial* background=nil;
    for(NSView* child in host.subviews)
        if ([child isKindOfClass:SpiderPanelMaterial.class]) {
            background=(SpiderPanelMaterial*)child;
            break;
        }
    if (!enabled || !(glass.frost > 0)) {
        background.hidden=YES;
        return;
    }
    if (!background) {
        background=[[SpiderPanelMaterial alloc] initWithFrame:host.bounds];
        background.autoresizingMask=NSViewWidthSizable | NSViewHeightSizable;
        background.blendingMode=NSVisualEffectBlendingModeBehindWindow;
        background.state=NSVisualEffectStateActive;
        background.material=NSVisualEffectMaterialPopover;
        [host addSubview:background positioned:NSWindowBelow relativeTo:nil];
    }
    // AppKit chooses the kernel. Crossfade a single material against the clear
    // backing instead of stacking two blurs. Keep the actual controls opaque.
    const CGFloat strength=glass.frost/(glass.frost+2.5);
    if (background.alphaValue!=strength)
        background.alphaValue=strength;
    background.hidden=NO;
    background.appearance=[NSAppearance appearanceNamed:theme==Theme::Dark?NSAppearanceNameDarkAqua:NSAppearanceNameAqua];
}
void configure_panel(SDL_Window* win) {
    auto* window=(__bridge NSWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(win),
                                                           SDL_PROP_WINDOW_COCOA_WINDOW_POINTER,nullptr);
    window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                NSWindowCollectionBehaviorFullScreenAuxiliary |
                                NSWindowCollectionBehaviorIgnoresCycle;
    window.level=NSFloatingWindowLevel;
    window.hidesOnDeactivate=YES;
    window.excludedFromWindowsMenu=NO;
    window.hasShadow=YES;
    window.contentView.wantsLayer=YES;
    window.contentView.layer.cornerRadius=10;
    if (@available(macOS 10.15, *))
        window.contentView.layer.cornerCurve=kCACornerCurveContinuous;
    window.contentView.layer.masksToBounds=YES;
    window.opaque=NO;
    window.backgroundColor=NSColor.clearColor;
}
void panel_hint(SDL_Window* owner, Rect b) {
    static NSWindow* overlay;
    if (b.empty()) {
        [overlay orderOut:nil];
        overlay=nil;
        return;
    }
    auto* win=(__bridge NSWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(owner),
                                                        SDL_PROP_WINDOW_COCOA_WINDOW_POINTER,nullptr);
    const auto client=[win convertRectToScreen:[win.contentView convertRect:win.contentView.bounds toView:nil]];
    const auto rect=NSMakeRect(NSMinX(client)+b.x,NSMaxY(client)-b.y-b.h,b.w,b.h);
    if (!overlay) {
        overlay=[[NSWindow alloc] initWithContentRect:rect styleMask:NSWindowStyleMaskBorderless
                                              backing:NSBackingStoreBuffered defer:NO];
        overlay.opaque=NO;
        overlay.backgroundColor=NSColor.clearColor;
        overlay.hasShadow=YES;
        overlay.ignoresMouseEvents=YES;
        overlay.level=NSFloatingWindowLevel;
        overlay.collectionBehavior=NSWindowCollectionBehaviorFullScreenAuxiliary |
                                   NSWindowCollectionBehaviorCanJoinAllSpaces;
        overlay.releasedWhenClosed=NO;
        overlay.contentView.wantsLayer=YES;
        auto* layer=overlay.contentView.layer;
        layer.cornerRadius=11;
        if (@available(macOS 10.15, *))
            layer.cornerCurve=kCACornerCurveContinuous;
        layer.backgroundColor=[NSColor.controlAccentColor colorWithAlphaComponent:.18].CGColor;
        layer.borderColor=NSColor.controlAccentColor.CGColor;
        layer.borderWidth=2;
        [overlay orderFront:nil];
    } else {
        [overlay setFrame:rect display:NO];
    }
}
std::shared_ptr<AppleInput> attach_input(SDL_Window* win, std::function<bool(Event)> emit, std::function<void()> tap) {
    auto p = SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    auto* window = (__bridge NSWindow*)p;
    if (!window)
        return {};
    return std::make_shared<WindowInput>(window, std::move(emit), std::move(tap));
}
} // namespace spiderui::detail
