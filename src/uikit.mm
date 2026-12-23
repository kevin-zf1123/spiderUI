#include "uikit.hpp"
#include <SDL3/SDL.h>
#import <QuartzCore/CAMetalLayer.h>
#import <PhotosUI/PhotosUI.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <utility>

// SDL's Metal view immediately adopts the destination dimensions, while
// UIKit is still animating the window. Keep the last displayed image at
// its original screen scale until a matching drawable has been submitted.
@interface SpiderTransition : UIViewController
@property(nonatomic) BOOL locked;
@property(nonatomic) BOOL rotating;
@property(nonatomic, strong) UIView* cover;
@property(nonatomic) BOOL ready;
@end
@implementation SpiderTransition
- (void)loadView {
    self.view = [[UIView alloc] initWithFrame:CGRectZero];
    self.view.userInteractionEnabled = NO;
    self.view.isAccessibilityElement = NO;
}
- (void)viewWillTransitionToSize:(CGSize)size
       withTransitionCoordinator:(id<UIViewControllerTransitionCoordinator>)coordinator {
    [super viewWillTransitionToSize:size withTransitionCoordinator:coordinator];
    UIView* host = self.parentViewController.view;
    const CGAffineTransform turn = coordinator.targetTransform;
    if (!self.locked || !host.window || (fabs(turn.b) < .5 && turn.a > 0) || !coordinator.isAnimated)
        return;
    UIView* frozen = [host snapshotViewAfterScreenUpdates:NO];
    if (!frozen)
        return;
    [self.cover removeFromSuperview];
    self.cover = frozen;
    self.ready = NO;
    frozen.userInteractionEnabled = NO;
    frozen.accessibilityElementsHidden = YES;
    frozen.autoresizingMask = UIViewAutoresizingNone;
    frozen.frame = host.bounds;
    [host addSubview:frozen];
    self.rotating = YES;
    __weak SpiderTransition* weak = self;
    BOOL joined = [coordinator
        animateAlongsideTransition:^(id<UIViewControllerTransitionCoordinatorContext> ctx) {
          frozen.center = CGPointMake(size.width * .5, size.height * .5);
          frozen.transform = CGAffineTransformInvert(ctx.targetTransform);
        }
        completion:^(id<UIViewControllerTransitionCoordinatorContext> ctx) {
          SpiderTransition* observer = weak;
          if (observer.cover != frozen)
              return;
          observer.rotating = NO;
          observer.ready = YES;
          if (ctx.isCancelled) {
              [frozen removeFromSuperview];
              observer.cover = nil;
          }
        }];
    if (!joined) {
        self.rotating = NO;
        [frozen removeFromSuperview];
        self.cover = nil;
    }
}
- (void)presented {
    if (!self.ready || self.rotating || !self.cover)
        return;
    self.ready = NO;
    UIView* frozen = self.cover;
    self.cover = nil;
    dispatch_async(dispatch_get_main_queue(), ^{
      [frozen removeFromSuperview];
    });
}
@end

@interface SpiderElement : UIAccessibilityElement
@property(nonatomic, copy) void (^invoke)(int);
@property(nonatomic, assign) unsigned kind;
@end
@implementation SpiderElement
- (BOOL)accessibilityActivate {
    if (!self.invoke)
        return NO;
    self.invoke(0);
    return YES;
}
- (void)accessibilityIncrement {
    if (self.invoke)
        self.invoke(1);
}
- (void)accessibilityDecrement {
    if (self.invoke)
        self.invoke(-1);
}
@end

// The UIView owns the interaction. UIKit's weak delegates live as long as the
// spiderUI window, including while Files presents a remote document provider.
@interface SpiderUIKitDelegate : NSObject <UIDocumentPickerDelegate,
                                           PHPickerViewControllerDelegate,
                                           UIAdaptivePresentationControllerDelegate,
                                           UIPencilInteractionDelegate,
                                           UIDropInteractionDelegate,
                                           UITextFieldDelegate> {
@public
    std::function<void(bool)> pencil;
    std::function<void(spiderui::Id, int)> action;
    spiderui::PhotoSelection photos;
    spiderui::PhotoSelection picked;
    std::function<void(spiderui::DroppedFile)> dropped;
    bool changed, submit, ended;
    NSMutableSet<NSURL*>* scopes;
}
@end
@implementation SpiderUIKitDelegate
- (instancetype)init {
    if ((self = [super init]))
        scopes = [NSMutableSet new];
    return self;
}
- (void)editChanged:(UITextField*)field {
    changed = true;
}
- (BOOL)textFieldShouldReturn:(UITextField*)field {
    submit = true;
    return NO;
}
- (void)textFieldDidEndEditing:(UITextField*)field {
    ended = true;
}
- (void)dealloc {
    for (NSURL* url in scopes)
        [url stopAccessingSecurityScopedResource];
}
- (void)pencilInteractionDidTap:(UIPencilInteraction*)interaction {
    if (pencil)
        pencil(false);
}
- (void)pencilInteraction:(UIPencilInteraction*)interaction
            didReceiveTap:(UIPencilInteractionTap*)tap API_AVAILABLE(ios(17.5)) {
    if (pencil)
        pencil(false);
}
- (void)pencilInteraction:(UIPencilInteraction*)interaction
        didReceiveSqueeze:(UIPencilInteractionSqueeze*)squeeze API_AVAILABLE(ios(17.5)) {
    if (squeeze.phase == UIPencilInteractionPhaseEnded && pencil)
        pencil(true);
}
- (BOOL)dropInteraction:(UIDropInteraction*)interaction canHandleSession:(id<UIDropSession>)session {
    return dropped && [session hasItemsConformingToTypeIdentifiers:@[UTTypeData.identifier, UTTypeFolder.identifier]];
}
- (UIDropProposal*)dropInteraction:(UIDropInteraction*)interaction sessionDidUpdate:(id<UIDropSession>)session {
    if (dropped) {
        const auto at = [session locationInView:interaction.view];
        dropped({{}, {float(at.x), float(at.y)}, 0, {}, spiderui::DroppedFile::Phase::Hover, session.items.count});
    }
    return [[UIDropProposal alloc] initWithDropOperation:UIDropOperationCopy];
}
- (void)dropInteraction:(UIDropInteraction*)interaction sessionDidExit:(id<UIDropSession>)session {
    if (dropped)
        dropped({{}, {}, 0, {}, spiderui::DroppedFile::Phase::Leave});
}
- (void)dropInteraction:(UIDropInteraction*)interaction sessionDidEnd:(id<UIDropSession>)session {
    if (dropped)
        dropped({{}, {}, 0, {}, spiderui::DroppedFile::Phase::Leave});
}
- (void)dropInteraction:(UIDropInteraction*)interaction performDrop:(id<UIDropSession>)session {
    const auto at = [session locationInView:interaction.view];
    __weak SpiderUIKitDelegate* weak = self;
    const auto accepted = std::chrono::steady_clock::now();
    auto batch = std::make_shared<std::vector<spiderui::DroppedFile>>(session.items.count);
    auto group = dispatch_group_create();
    for (NSUInteger i = 0; i < session.items.count; ++i) {
        auto* provider = session.items[i].itemProvider;
        auto& file = batch->at(i);
        file.position = {float(at.x), float(at.y)};
        file.count = batch->size();
        file.index = i;
        file.accepted_at = accepted;
        NSString* type = nil;
        for (NSString* identifier in provider.registeredTypeIdentifiers) {
            auto* candidate = [UTType typeWithIdentifier:identifier];
            if ([candidate conformsToType:UTTypeFolder] ||
                ([candidate conformsToType:UTTypeData] && ![candidate conformsToType:UTTypeURL])) {
                type = identifier;
                break;
            }
        }
        if (!type)
            continue;
        dispatch_group_enter(group);
        [provider
            loadInPlaceFileRepresentationForTypeIdentifier:type
                                         completionHandler:^(NSURL* url, BOOL inPlace, NSError* error) {
                                           struct Completion {
                                               dispatch_group_t group;
                                               ~Completion() { dispatch_group_leave(group); }
                                           } completion{group};
                                           if (error || !url.isFileURL || !url.fileSystemRepresentation)
                                               return;
                                           const BOOL granted = inPlace && [url startAccessingSecurityScopedResource];
                                           // The provider may withdraw a temporary representation as
                                           // soon as coordinated reading finishes. Retain only our own
                                           // copy in that case. Keep a durable security scope in place.
                                           NSFileCoordinator* coordinator =
                                               [[NSFileCoordinator alloc] initWithFilePresenter:nil];
                                           [coordinator
                                               coordinateReadingItemAtURL:url
                                                                  options:0
                                                                    error:nil
                                                               byAccessor:^(NSURL* source) {
                                                                 if (inPlace) {
                                                                     if (source.fileSystemRepresentation)
                                                                         batch->at(i).path =
                                                                             source.fileSystemRepresentation;
                                                                     return;
                                                                 }
                                                                 auto* folder = [[NSURL
                                                                     fileURLWithPath:NSTemporaryDirectory()
                                                                         isDirectory:YES]
                                                                     URLByAppendingPathComponent:NSUUID.UUID.UUIDString
                                                                                     isDirectory:YES];
                                                                 auto* manager = NSFileManager.defaultManager;
                                                                 if (![manager createDirectoryAtURL:folder
                                                                         withIntermediateDirectories:NO
                                                                                          attributes:nil
                                                                                               error:nil])
                                                                     return;
                                                                 auto lease = std::shared_ptr<void>(
                                                                     (__bridge_retained void*)folder, [](void* ptr) {
                                                                         @autoreleasepool {
                                                                             NSURL* owned =
                                                                                 (__bridge_transfer NSURL*)ptr;
                                                                             [NSFileManager.defaultManager
                                                                                 removeItemAtURL:owned
                                                                                           error:nil];
                                                                         }
                                                                     });
                                                                 NSString* name = source.lastPathComponent;
                                                                 if (provider.suggestedName.pathExtension.length)
                                                                     name = provider.suggestedName.lastPathComponent;
                                                                 if (!name.pathExtension.length) {
                                                                     auto* ext = [UTType typeWithIdentifier:type]
                                                                                     .preferredFilenameExtension;
                                                                     if (ext)
                                                                         name =
                                                                             [name stringByAppendingPathExtension:ext];
                                                                 }
                                                                 if (!name.length || [name isEqualToString:@"."] ||
                                                                     [name isEqualToString:@".."])
                                                                     return;
                                                                 NSURL* file =
                                                                     [folder URLByAppendingPathComponent:name];
                                                                 if (file.fileSystemRepresentation &&
                                                                     [manager copyItemAtURL:source
                                                                                      toURL:file
                                                                                      error:nil]) {
                                                                     batch->at(i).path = file.fileSystemRepresentation;
                                                                     batch->at(i).temporary = std::move(lease);
                                                                 }
                                                               }];
                                           if (granted) {
                                               const bool ok = !batch->at(i).path.empty();
                                               dispatch_async(dispatch_get_main_queue(), ^{
                                                 SpiderUIKitDelegate* host = weak;
                                                 if (host && ok && ![host->scopes containsObject:url])
                                                     [host->scopes addObject:url];
                                                 else
                                                     [url stopAccessingSecurityScopedResource];
                                               });
                                           }
                                         }];
    }
    dispatch_group_notify(group, dispatch_get_main_queue(), ^{
      SpiderUIKitDelegate* host = weak;
      if (!host || !host->dropped)
          return;
      for (auto& item : *batch)
          host->dropped(std::move(item));
    });
}
- (void)presentationControllerDidDismiss:(UIPresentationController*)controller {
    if ([controller.presentedViewController isKindOfClass:PHPickerViewController.class])
        if (auto done = std::exchange(photos, {})) done({});
}
- (void)picker:(PHPickerViewController*)picker didFinishPicking:(NSArray<PHPickerResult*>*)results {
    auto done = std::exchange(photos, {});
    [picker dismissViewControllerAnimated:YES completion:nil];
    if (!done) return;
    if (!results.count) { done({}); return; }
    auto files = std::make_shared<std::vector<spiderui::PickedPhoto>>(results.count);
    auto group = dispatch_group_create();
    for (NSUInteger i = 0; i < results.count; ++i) {
        NSItemProvider* provider = results[i].itemProvider;
        NSString* type = nil;
        for (NSString* candidate in provider.registeredTypeIdentifiers) {
            if ([[UTType typeWithIdentifier:candidate] conformsToType:UTTypeImage]) {
                type = candidate;
                break;
            }
        }
        if (!type) continue;
        NSString* suggested = provider.suggestedName.lastPathComponent;
        dispatch_group_enter(group);
        [provider loadFileRepresentationForTypeIdentifier:type completionHandler:^(NSURL* url, NSError* error) {
            @autoreleasepool {
                if (!error && url.isFileURL) {
                    // NSItemProvider removes this URL when the block returns.
                    // Each result has a separate directory, even for duplicate names.
                    NSURL* directory = [[NSURL fileURLWithPath:NSTemporaryDirectory() isDirectory:YES]
                        URLByAppendingPathComponent:NSUUID.UUID.UUIDString isDirectory:YES];
                    NSFileManager* manager = NSFileManager.defaultManager;
                    if ([manager createDirectoryAtURL:directory withIntermediateDirectories:NO attributes:nil error:nil]) {
                        auto lease = std::shared_ptr<void>((__bridge_retained void*)directory, [](void* value) {
                            @autoreleasepool {
                                NSURL* owned = (__bridge_transfer NSURL*)value;
                                [NSFileManager.defaultManager removeItemAtURL:owned error:nil];
                            }
                        });
                        NSString* ext = url.pathExtension.length ? url.pathExtension :
                            [UTType typeWithIdentifier:type].preferredFilenameExtension;
                        NSString* name = suggested.length ? suggested.stringByDeletingPathExtension :
                                                           url.lastPathComponent.stringByDeletingPathExtension;
                        if (!name.length || [name isEqualToString:@"."] || [name isEqualToString:@".."] ||
                            [name containsString:@"/"]) name = NSUUID.UUID.UUIDString;
                        if (ext.length) name = [name stringByAppendingPathExtension:ext];
                        auto file = [directory URLByAppendingPathComponent:name];
                        if (file.fileSystemRepresentation && [manager copyItemAtURL:url toURL:file error:nil])
                            (*files)[i] = {file.fileSystemRepresentation,std::move(lease)};
                    }
                }
            }
            dispatch_group_leave(group);
        }];
    }
    dispatch_group_notify(group,dispatch_get_main_queue(),^{ done(std::move(*files)); });
}
- (void)documentPicker:(UIDocumentPickerViewController*)controller didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    auto fn = std::exchange(picked, {});
    if (!fn)
        return;
    std::vector<spiderui::PickedPhoto> result;
    for (NSURL* url in urls) {
        if (url.isFileURL && url.fileSystemRepresentation) {
            if (![scopes containsObject:url] && [url startAccessingSecurityScopedResource])
                [scopes addObject:url];
            result.push_back({url.fileSystemRepresentation, {}});
        }
    }
    fn(std::move(result));
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)controller {
    if (auto fn = std::exchange(picked, {}))
        fn({});
}
@end

namespace spiderui::detail {
namespace {
class Host final : public UIKitHost {
    __weak UIWindow* window_;
    SpiderUIKitDelegate* events_;
    UIDropInteraction* drop_;
    UIPencilInteraction* interaction_;
    SpiderTransition* rotation_;
    UITextField* input_{};
    Id editing_{};
    NSMutableDictionary<NSNumber*, SpiderElement*>* elements_ = [NSMutableDictionary new];
    void close_input() {
        if (!input_)
            return;
        input_.delegate = nil;
        [input_ removeTarget:events_ action:@selector(editChanged:) forControlEvents:UIControlEventEditingChanged];
        [input_ resignFirstResponder];
        [input_ removeFromSuperview];
        input_ = nil;
        editing_ = 0;
        last_.clear();
    }
    std::vector<AccessibleItem> last_;

public:
    Host(UIWindow* window, std::function<void(bool)> handler, std::function<void(Id, int)> action,
         std::function<void(DroppedFile)> receive)
        : window_(window), events_([SpiderUIKitDelegate new]) {
        rotation_ = [SpiderTransition new];
        [window.rootViewController addChildViewController:rotation_];
        [window.rootViewController.view addSubview:rotation_.view];
        [rotation_ didMoveToParentViewController:window.rootViewController];
        events_->pencil = std::move(handler);
        events_->action = std::move(action);
        events_->dropped = std::move(receive);
        drop_ = [[UIDropInteraction alloc] initWithDelegate:events_];
        [window.rootViewController.view addInteraction:drop_];
        interaction_ = [UIPencilInteraction new];
        interaction_.delegate = events_;
        [window.rootViewController.view addInteraction:interaction_];
    }
    void hold_rotation_frame(bool enabled) override { rotation_.locked = enabled; }
    bool rotating() const override { return rotation_.rotating; }
    void presented() override { [rotation_ presented]; }
    ~Host() override {
        close_input();
        [rotation_.cover removeFromSuperview];
        [rotation_ willMoveToParentViewController:nil];
        [rotation_.view removeFromSuperview];
        [rotation_ removeFromParentViewController];
        events_->dropped = {};
        [drop_.view removeInteraction:drop_];
        events_->pencil = {};
        events_->picked = {};
        events_->photos = {};
        events_->action = {};
        interaction_.view.accessibilityElements = nil;
        [interaction_.view removeInteraction:interaction_];
    }
    bool edit(Scene& scene) override {
        @autoreleasepool {
            // This host owns just the focused field. UIKit keeps the
            // replacement range, marked text and touch/hardware deletion
            // together. Deliver edits on the scene thread, outside callbacks.
            if (input_ && scene.contains(editing_) && scene.get(editing_).kind == Kind::TextField) {
                if (events_->changed && !input_.markedTextRange) {
                    events_->changed = false;
                    const char* characters = input_.text.UTF8String;
                    std::string value = characters ? characters : "";
                    if (scene.get(editing_).text != value) {
                        scene.set_text(editing_, std::move(value));
                        if (auto fn = scene.get(editing_).on_event) {
                            Event event{};
                            event.type = Input::Change;
                            event.device = Device::Keyboard;
                            fn(scene, editing_, event);
                        }
                    }
                }
                if (std::exchange(events_->submit, false) && scene.focused() == editing_) {
                    Event event{};
                    event.type = Input::KeyDown;
                    event.device = Device::Keyboard;
                    event.key = Key::Return;
                    scene.dispatch(event);
                }
                if (events_->ended && scene.focused() == editing_)
                    scene.focus(0);
            }
            auto id = scene.focused();
            if (!id || !scene.contains(id) || scene.get(id).kind != Kind::TextField || !scene.get(id).enabled) {
                close_input();
                return false;
            }
            const auto& item = scene.get(id);
            auto* view = interaction_.view;
            if (!view)
                return false;
            auto b = scene.bounds(id);
            CGRect frame = [view convertRect:CGRectMake(b.x, b.y, b.w, b.h) toView:window_];
            if (!input_ || editing_ != id) {
                close_input();
                editing_ = id;
                input_ = [[UITextField alloc] initWithFrame:frame];
                input_.delegate = events_;
                input_.autocapitalizationType = UITextAutocapitalizationTypeNone;
                input_.autocorrectionType = UITextAutocorrectionTypeNo;
                input_.smartQuotesType = UITextSmartQuotesTypeNo;
                input_.smartDashesType = UITextSmartDashesTypeNo;
                input_.spellCheckingType = UITextSpellCheckingTypeNo;
                input_.clearButtonMode = UITextFieldViewModeWhileEditing;
                input_.text = [NSString stringWithUTF8String:item.text.c_str()];
                input_.leftView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 8, 1)];
                input_.leftViewMode = UITextFieldViewModeAlways;
                input_.accessibilityIdentifier =
                    [NSString stringWithFormat:@"spiderui.%llu", (unsigned long long)id];
                input_.accessibilityLabel = [NSString stringWithUTF8String:item.accessible_name.c_str()];
                input_.font = [UIFont systemFontOfSize:item.font_size];
                auto c = palette(scene.theme());
                auto color = [](Color value) {
                    return [UIColor colorWithRed:value.r green:value.g blue:value.b alpha:value.a];
                };
                input_.backgroundColor = color(c.elevated);
                input_.textColor = color(c.ink);
                input_.tintColor = color(c.accent);
                input_.layer.cornerRadius = item.radius;
                input_.layer.borderColor = color(c.accent).CGColor;
                input_.layer.borderWidth = 1;
                input_.overrideUserInterfaceStyle =
                    scene.theme() == Theme::Dark ? UIUserInterfaceStyleDark : UIUserInterfaceStyleLight;
                // SDL consumes hardware presses in its root view when its
                // own IME is inactive. Put the native editor in the window
                // so its responder chain handles both hardware and soft keys.
                [window_ addSubview:input_];
                [input_ addTarget:events_
                              action:@selector(editChanged:)
                    forControlEvents:UIControlEventEditingChanged];
                events_->changed = events_->submit = events_->ended = false;
                [input_ becomeFirstResponder];
                [input_ selectAll:nil];
                last_.clear();
                scene.invalidate(id);
            } else {
                if (!CGRectEqualToRect(input_.frame, frame))
                    input_.frame = frame;
                const char* characters = input_.text.UTF8String;
                if (!input_.markedTextRange && !events_->changed && item.text != (characters ? characters : ""))
                    input_.text = [NSString stringWithUTF8String:item.text.c_str()];
            }
            return true;
        }
    }
    void accessibility(std::vector<AccessibleItem> items) override {
        if (!interaction_.view || last_ == items)
            return;
        @autoreleasepool {
            auto* view = interaction_.view;
            auto* list = [NSMutableArray new];
            __weak SpiderUIKitDelegate* target = events_;
            // Keep the identity of controls across changing frame counters.
            // Assistive clients may be acting on an element during this pass.
            auto* next = [NSMutableDictionary<NSNumber*, SpiderElement*> new];
            for (auto& item : items) {
                if (item.id == editing_ && input_) {
                    [list addObject:input_];
                    continue;
                }
                auto* key = @(item.id);
                auto* element = elements_[key];
                if (!element || element.kind != unsigned(item.kind)) {
                    element = [[SpiderElement alloc] initWithAccessibilityContainer:view];
                    element.kind = unsigned(item.kind);
                }
                next[key] = element;
                element.accessibilityLabel = [NSString stringWithUTF8String:item.name.c_str()];
                element.accessibilityValue =
                    item.value.empty() ? nil : [NSString stringWithUTF8String:item.value.c_str()];
                auto b = item.bounds;
                element.accessibilityFrameInContainerSpace = CGRectMake(b.x, b.y, b.w, b.h);
                auto id = item.id;
                element.accessibilityIdentifier =
                    [NSString stringWithFormat:@"spiderui.%llu", (unsigned long long)id];
                UIAccessibilityTraits traits = UIAccessibilityTraitNone;
                if (item.kind == Kind::Button || item.kind == Kind::Dropdown)
                    traits |= UIAccessibilityTraitButton;
                if (item.kind == Kind::Label)
                    traits |= UIAccessibilityTraitStaticText;
                if (item.kind == Kind::Slider)
                    traits |= UIAccessibilityTraitAdjustable;
                if (item.selected)
                    traits |= UIAccessibilityTraitSelected;
                if (!item.enabled)
                    traits |= UIAccessibilityTraitNotEnabled;
                element.accessibilityTraits = traits;
                element.invoke = nil;
                if (item.enabled && item.kind != Kind::Canvas && item.kind != Kind::Label) {
                    element.invoke = ^(int direction) {
                      auto* sender = target;
                      if (sender && sender->action)
                          sender->action(id, direction);
                    };
                }
                [list addObject:element];
            }
            view.isAccessibilityElement = NO;
            if (![view.accessibilityElements isEqualToArray:list])
                view.accessibilityElements = list;
            elements_ = next;
            last_ = std::move(items);
        }
    }
    void photos(PhotoSelection callback, bool multiple) override {
        @autoreleasepool {
            auto* root = window_.rootViewController;
            if (!root || root.presentedViewController || events_->picked || events_->photos) {
                callback({});
                return;
            }
            auto* config = [PHPickerConfiguration new];
            config.filter = PHPickerFilter.imagesFilter;
            config.selectionLimit = multiple ? 0 : 1;
            config.preferredAssetRepresentationMode = PHPickerConfigurationAssetRepresentationModeCurrent;
            if (@available(iOS 15.0,*)) if (multiple) config.selection = PHPickerConfigurationSelectionOrdered;
            auto* picker = [[PHPickerViewController alloc] initWithConfiguration:config];
            picker.delegate = events_;
            picker.presentationController.delegate = events_;
            events_->photos = std::move(callback);
            [root presentViewController:picker animated:YES completion:nil];
        }
    }
    void pick(bool folder, bool multiple, PhotoSelection callback) override {
        @autoreleasepool {
            auto* root = window_.rootViewController;
            if (!root || root.presentedViewController || events_->picked || events_->photos) {
                callback({});
                return;
            }
            auto* picker = [[UIDocumentPickerViewController alloc]
                initForOpeningContentTypes:@[ folder ? UTTypeFolder : UTTypeData ]
                                    asCopy:NO];
            picker.delegate = events_;
            picker.allowsMultipleSelection = multiple;
            picker.directoryURL = [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory
                                                                       inDomains:NSUserDomainMask]
                                      .firstObject;
            events_->picked = std::move(callback);
            [root presentViewController:picker animated:YES completion:nil];
        }
    }
};
} // namespace
void disable_metal_hud(SDL_Window* win) {
    if (@available(iOS 16.0, *)) {
        auto* raw=SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER,nullptr);
        auto* window=(__bridge UIWindow*)raw;
        auto disable=[](auto self, CALayer* layer)->void {
            if ([layer isKindOfClass:CAMetalLayer.class]) {
                auto* output=(CAMetalLayer*)layer;
                NSMutableDictionary* options=[output.developerHUDProperties mutableCopy];
                if(!options)options=[NSMutableDictionary new];
                if (![options[@"mode"] isEqual:@"disabled"] || ![options[@"logging"] isEqual:@"disabled"]) {
                    options[@"mode"]=@"disabled";
                    options[@"logging"]=@"disabled";
                    output.developerHUDProperties=options;
                }
            }
            for (CALayer* child in layer.sublayers)self(self,child);
        };
        disable(disable,window.layer);
    }
}
std::shared_ptr<UIKitHost>
make_uikit(SDL_Window* window, std::function<void(bool)> pencil, std::function<void(Id, int)> action,
           std::function<void(DroppedFile)> receive) {
    auto* ptr =
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);
    return std::make_shared<Host>((__bridge UIWindow*)ptr, std::move(pencil), std::move(action), std::move(receive));
}
} // namespace spiderui::detail
