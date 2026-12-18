#include <spiderui/tablet.hpp>
#import <AppKit/AppKit.h>
#import <IOKit/IOKitLib.h>
#include <map>

namespace spiderui {
namespace {
std::string text(NSString* s) {
    const char* bytes = s.UTF8String;
    return bytes ? bytes : "";
}
std::string running_driver(unsigned vendor) {
    NSString* key=nil;
    if (vendor==0x056a) key=@"com.wacom.wacomtablet";
    if (vendor==0x256c) key=@"com.huion.HuionTablet";
    if (!key) return {};
    auto* process=[NSRunningApplication runningApplicationsWithBundleIdentifier:key].firstObject;
    if (!process.bundleURL) return {};
    auto* bundle=[NSBundle bundleWithURL:process.bundleURL];
    NSString* version=[bundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    if (!version.length) version=[bundle objectForInfoDictionaryKey:@"CFBundleVersion"];
    if (!version.length) return text(process.localizedName);
    if ([version rangeOfCharacterFromSet:NSCharacterSet.letterCharacterSet].location!=NSNotFound)
        return text(version);
    return text([NSString stringWithFormat:@"%@ %@",process.localizedName,version]);
}
struct Service {
    io_object_t value{};
    ~Service() { if (value) IOObjectRelease(value); }
};
} // namespace

std::vector<TabletInfo> connected_tablets() {
    @autoreleasepool {
        Service devices;
        // Read registry properties only. Do not open the HID device, install
        // an input tap, or request keyboard or accessibility permissions.
        if (IOServiceGetMatchingServices(kIOMainPortDefault,IOServiceMatching("IOHIDDevice"),&devices.value)
            != KERN_SUCCESS) return {};
        std::map<TabletModel,TabletInfo> detected;
        while (auto next=IOIteratorNext(devices.value)) {
            Service device{next};
            auto property=[&](CFStringRef key)->id {
                return CFBridgingRelease(IORegistryEntryCreateCFProperty(device.value,key,kCFAllocatorDefault,0));
            };
            const auto vendor=[property(CFSTR("VendorID")) unsignedIntValue];
            const auto product=[property(CFSTR("ProductID")) unsignedIntValue];
            if (!vendor) continue;
            const auto page=[property(CFSTR("PrimaryUsagePage")) unsignedIntValue];
            const auto use=[property(CFSTR("PrimaryUsage")) unsignedIntValue];
            const bool pen=page==0x0d && (use==1 || use==2 || use==0x20);
            NSString* title=property(CFSTR("Product"));
            if (![title isKindOfClass:[NSString class]]) continue;
            // Some tablet services expose only vendor-defined HID collections.
            if (!pen && !((vendor==0x056a || vendor==0x256c) &&
                ([title localizedCaseInsensitiveContainsString:@"tablet"] ||
                 [title localizedCaseInsensitiveContainsString:@"intuos"] ||
                 [title localizedCaseInsensitiveContainsString:@"cintiq"] ||
                 [title localizedCaseInsensitiveContainsString:@"kamvas"] ||
                 [title localizedCaseInsensitiveContainsString:@"wacom one"]))) continue;
            TabletModel model{vendor,product};
            auto name=text(title);
            if (!name.empty() && !detected.contains(model))
                detected.emplace(model,TabletInfo{model,std::move(name),running_driver(vendor)});
        }
        std::vector<TabletInfo> result;
        for (auto& [_,device]:detected) result.push_back(std::move(device));
        return result;
    }
}
} // namespace spiderui
