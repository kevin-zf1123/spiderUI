#include "desktop_overlay.hpp"
#include "menu_apple.hpp"
#include <SDL3/SDL.h>
#import <AppKit/AppKit.h>
#include <utility>

// A single centred native toolbar item leaves the titlebar draggable.
@interface SpiderCaptionBar : NSToolbar <NSToolbarDelegate>
@property(nonatomic, strong) NSTextField* caption;
@end
@implementation SpiderCaptionBar
- (NSArray<NSToolbarItemIdentifier>*)toolbarAllowedItemIdentifiers:(NSToolbar*)toolbar {
    return @[ @"spiderui.caption", NSToolbarFlexibleSpaceItemIdentifier ];
}
- (NSArray<NSToolbarItemIdentifier>*)toolbarDefaultItemIdentifiers:(NSToolbar*)toolbar {
    return @[ NSToolbarFlexibleSpaceItemIdentifier, @"spiderui.caption", NSToolbarFlexibleSpaceItemIdentifier ];
}
- (NSToolbarItem*)toolbar:(NSToolbar*)toolbar
        itemForItemIdentifier:(NSToolbarItemIdentifier)identifier
    willBeInsertedIntoToolbar:(BOOL)insert {
    if (![identifier isEqualToString:@"spiderui.caption"])
        return nil;
    auto* item = [[NSToolbarItem alloc] initWithItemIdentifier:identifier];
    item.view = self.caption;
    item.bordered = NO;
    item.visibilityPriority = NSToolbarItemVisibilityPriorityUser;
    return item;
}
@end

@interface SpiderMenuTarget : NSObject {
@public
    std::function<void(std::string)> run;
}
- (void)performCommand:(NSMenuItem*)item;
@end
@implementation SpiderMenuTarget
- (void)performCommand:(NSMenuItem*)item {
    NSString* name = item.representedObject;
    if (run && name.length)
        run(name.UTF8String);
}
@end

namespace spiderui::detail {
namespace {
NSString* text(const std::string& name) {
    auto* value = [[NSString alloc] initWithBytes:name.data() length:name.size() encoding:NSUTF8StringEncoding];
    return value ? value : @"";
}
NSWindow* cocoa_window(SDL_Window* window) {
    if (!window)
        return nil;
    return (__bridge NSWindow*)SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
}
class CocoaTitle final : public WindowTitle {
    NSWindow* window_;
    SpiderCaptionBar* bar_;
    NSWindowTitleVisibility previous_;
    NSWindowToolbarStyle style_;

public:
    explicit CocoaTitle(NSWindow* window)
        : window_(window), bar_([[SpiderCaptionBar alloc] initWithIdentifier:@"spiderui.title"]),
          previous_(window.titleVisibility), style_(window.toolbarStyle) {
        auto* label = [NSTextField labelWithString:window.title];
        label.font = [NSFont systemFontOfSize:[NSFont systemFontSize] weight:NSFontWeightSemibold];
        label.alignment = NSTextAlignmentCenter;
        label.lineBreakMode = NSLineBreakByTruncatingMiddle;
        label.maximumNumberOfLines = 1;
        [label setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                        forOrientation:NSLayoutConstraintOrientationHorizontal];
        bar_.caption = label;
        bar_.delegate = bar_;
        bar_.displayMode = NSToolbarDisplayModeIconOnly;
        if (@available(macOS 13.0, *))
            bar_.centeredItemIdentifiers = [NSSet setWithObject:@"spiderui.caption"];
        // Installing a unified toolbar can change the content view without
        // a matching resize notification, particularly against a screen edge.
        // Preserve the requested client rectangle across that transition.
        const auto requested=[window_ contentRectForFrameRect:window_.frame];
        const bool zoomed=window_.zoomed;
        show(true);
        if(!zoomed && !(window_.styleMask & NSWindowStyleMaskFullScreen)) {
            auto target=[window_ frameRectForContentRect:requested];
            if(auto screen=window_.screen) {
                const auto work=screen.visibleFrame;
                if(NSHeight(target)>NSHeight(work))target.size.height=NSHeight(work);
                if(NSMaxY(target)>NSMaxY(work))target.origin.y=NSMaxY(work)-NSHeight(target);
                if(NSMinY(target)<NSMinY(work))target.origin.y=NSMinY(work);
            }
            if(!NSEqualRects(target,window_.frame))[window_ setFrame:target display:NO];
        }
    }
    void show(bool visible) override {
        if (visible && !window_.toolbar && (window_.styleMask & NSWindowStyleMaskTitled)) {
            window_.titleVisibility = NSWindowTitleHidden;
            window_.toolbarStyle = NSWindowToolbarStyleUnifiedCompact;
            window_.toolbar = bar_;
            refresh();
        } else if (!visible && window_.toolbar == bar_) {
            window_.toolbar = nil;
            window_.toolbarStyle = style_;
            window_.titleVisibility = previous_;
        }
    }
    void refresh() override {
        bar_.caption.stringValue = window_.title;
        bar_.caption.toolTip = window_.title;
    }
    ~CocoaTitle() override {
        show(false);
        bar_.delegate = nil;
    }
};

// SDL has queued the key event before AppKit evaluates menu equivalents.
// Only suppress the second, native action on the focused SDL surface.
// No text or key history is collected by the library.
bool claims(NSEvent* event, const ShortcutOwner& owner) {
    const auto f = event.modifierFlags;
    if (!(f & NSEventModifierFlagCommand) || !NSApp.isActive)
        return false;
    auto* focused = SDL_GetKeyboardFocus();
    auto* host = cocoa_window(focused);
    if (!host || host != event.window || !host.isKeyWindow || SDL_TextInputActive(focused))
        return false;
    NSString* chars = [event charactersByApplyingModifiers:0];
    if (chars.length != 1)
        return false;
    auto c = [chars characterAtIndex:0];
    if (c < 32 || c > 126)
        return false;
    if (c >= 'a' && c <= 'z')
        c -= 32;
    unsigned modifiers = Command;
    if (f & NSEventModifierFlagControl)
        modifiers |= Control;
    if (f & NSEventModifierFlagOption)
        modifiers |= Alt;
    if (f & NSEventModifierFlagShift)
        modifiers |= Shift;
    return owner(Key(c), modifiers);
}
class CocoaMenuBar final : public MenuBar {
    id monitor_{};
    NSMenu* main_;
    NSMutableArray<NSMenuItem*>* owned_;
    SpiderMenuTarget* target_;
    std::vector<MenuItem> last_;
    struct Replacement {
        NSMenuItem* old{};
        NSMenuItem* current{};
    };
    std::vector<Replacement> platform_;
    void replace(NSMenuItem* existing, NSMenuItem* entry) {
        if (!existing.menu)
            return;
        auto* menu = existing.menu;
        auto index = [menu indexOfItem:existing];
        if (index < 0)
            return;
        platform_.push_back({existing, entry});
        [menu removeItem:existing];
        [menu insertItem:entry atIndex:index];
    }
    void clear() {
        for (auto& r : platform_) {
            NSMenu* menu = r.current.menu;
            if (!menu)
                continue;
            auto index = [menu indexOfItem:r.current];
            [menu removeItem:r.current];
            [menu insertItem:r.old atIndex:index];
        }
        platform_.clear();
        for (NSMenuItem* item in owned_)
            if (item.menu == main_)
                [main_ removeItem:item];
        [owned_ removeAllObjects];
    }
    NSMenuItem* item(const MenuItem& model) {
        if (model.title.empty())
            return NSMenuItem.separatorItem;
        auto* title = text(model.title);
        auto* entry = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
        entry.enabled = model.enabled;
        if (model.selected)
            entry.state = NSControlStateValueOn;
        if (!model.children.empty()) {
            auto* submenu = [[NSMenu alloc] initWithTitle:title];
            submenu.autoenablesItems = NO;
            for (auto& child : model.children) {
                auto* entry = item(child);
                bool placed = false;
                if (child.role != MenuRole::None) {
                    auto* native = child.role == MenuRole::CloseDocument ? NSApp.windowsMenu
                                                                         : main_.itemArray.firstObject.submenu;
                    for (NSMenuItem* old in native.itemArray) {
                        if ((child.role == MenuRole::CloseDocument && old.action == @selector(performClose:)) ||
                            (child.role == MenuRole::Quit && old.action == @selector(terminate:)) ||
                            (child.role == MenuRole::Settings && old.action == nullptr &&
                             [old.keyEquivalent isEqualToString:@","])) {
                            replace(old, entry);
                            placed = true;
                            break;
                        }
                    }
                }
                if (!placed || child.role == MenuRole::CloseDocument)
                    [submenu addItem:placed ? item(child) : entry];
            }
            entry.submenu = submenu;
        } else if (!model.action.empty()) {
            entry.target = target_;
            entry.action = @selector(performCommand:);
            entry.representedObject = text(model.action);
            if (!model.shortcut.empty()) {
                auto* line = [[NSMutableAttributedString alloc] initWithString:title];
                auto* chord = [[NSAttributedString alloc]
                    initWithString:[@"      " stringByAppendingString:text(model.shortcut)]
                        attributes:@{
                            NSForegroundColorAttributeName : NSColor.secondaryLabelColor,
                            NSFontAttributeName : [NSFont menuFontOfSize:12]
                        }];
                [line appendAttributedString:chord];
                entry.attributedTitle = line;
            }
        }
        return entry;
    }

public:
    CocoaMenuBar(std::function<void(std::string)> callback, ShortcutOwner owner)
        : main_(NSApp.mainMenu), owned_([NSMutableArray new]), target_([SpiderMenuTarget new]) {
        target_->run = std::move(callback);
        if (owner)
            monitor_ = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                             handler:^NSEvent*(NSEvent* event) {
                                                               try {
                                                                   return claims(event, owner) ? nil : event;
                                                               } catch (...) {
                                                                   return event;
                                                               }
                                                             }];
    }
    ~CocoaMenuBar() override {
        if (monitor_)
            [NSEvent removeMonitor:monitor_];
        target_->run = {};
        clear();
    }
    void update(std::vector<MenuItem> items) override {
        if (!NSApp.mainMenu)
            NSApp.mainMenu = [[NSMenu alloc] initWithTitle:@""];
        if (main_ == NSApp.mainMenu && items == last_ && owned_.count == items.size() &&
            (!owned_.count || owned_.firstObject.menu == main_))
            return;
        @autoreleasepool {
            clear();
            main_ = NSApp.mainMenu;
            NSInteger index = main_.numberOfItems ? 1 : 0;
            for (auto& group : items) {
                auto* next = item(group);
                [main_ insertItem:next atIndex:index++];
                [owned_ addObject:next];
            }
            last_ = std::move(items);
        }
    }
};
} // namespace
void theme_window(SDL_Window* window, Theme theme) {
    NSWindow* host = cocoa_window(window);
    if (!host) return;
    const auto c = palette(theme);
    auto color = [](Color v) { return [NSColor colorWithSRGBRed:v.r green:v.g blue:v.b alpha:v.a]; };
    host.appearance = [NSAppearance appearanceNamed:theme == Theme::Dark ? NSAppearanceNameDarkAqua
                                                                          : NSAppearanceNameAqua];
    // Let the NSWindow itself supply the color above the drawable. The
    // content view still starts below the controls, preserving SDL input.
    host.backgroundColor = color(c.background);
    host.titlebarAppearsTransparent = YES;
    if (@available(macOS 11.0, *)) host.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
    if ([host.toolbar isKindOfClass:SpiderCaptionBar.class])
        ((SpiderCaptionBar*)host.toolbar).caption.textColor = color(c.ink);
}
std::shared_ptr<MenuBar> make_menus(std::function<void(std::string)> callback, ShortcutOwner owner) {
    return std::make_shared<CocoaMenuBar>(std::move(callback), std::move(owner));
}
void use_client_frame(SDL_Window* window) {
    auto* host = cocoa_window(window);
    if (!host || (host.styleMask & NSWindowStyleMaskFullScreen) || (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))
        return;
    // The system frame supplies the platform's continuous corners and
    // matching shadow. Our content and hit testing extend through its title.
    const auto style = host.styleMask | NSWindowStyleMaskTitled | NSWindowStyleMaskFullSizeContentView;
    if (style != host.styleMask) {
        NSRect frame = host.frame;
        auto* view = host.contentView;
        auto* next = view.nextResponder;
        auto* title = host.title;
        view.nextResponder = nil;
        host.styleMask = style;
        view.nextResponder = next;
        host.title = title;
        if (!NSEqualRects(host.frame, frame))
            [host setFrame:frame display:NO];
    }
    host.titleVisibility = NSWindowTitleHidden;
    host.titlebarAppearsTransparent = YES;
    if (@available(macOS 11.0, *))
        host.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
    for (auto button : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton})
        [host standardWindowButton:button].hidden = YES;
}
void maximize_if_needed(SDL_Window* window) {
    // On macOS zoom: toggles. A restored edge-to-edge rectangle may
    // already be zoomed, even before SDL notices the new toolbar.
    auto* host=cocoa_window(window);
    if(host && !host.zoomed && !(host.styleMask & NSWindowStyleMaskFullScreen))
        SDL_MaximizeWindow(window);
}
std::shared_ptr<WindowTitle> center_title(SDL_Window* window) {
    if (@available(macOS 11.0, *)) {
        auto* host = cocoa_window(window);
        if (host && !host.toolbar)
            return std::make_shared<CocoaTitle>(host);
    }
    return {};
}
} // namespace spiderui::detail
