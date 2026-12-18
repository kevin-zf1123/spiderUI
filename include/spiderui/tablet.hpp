#pragma once
#include <compare>
#include <string>
#include <vector>
namespace spiderui {
// Vendor/product IDs describe a model. No device serial numbers are collected.
struct TabletModel {
    unsigned vendor{}, product{};
    auto operator<=>(const TabletModel&) const = default;
};
struct TabletInfo {
    TabletModel model;
    std::string name, driver;
    bool operator==(const TabletInfo&) const = default;
};
// Query outside input dispatch. An empty result is valid, for example when
// the platform exposes only stylus events or a provider has just detached.
std::vector<TabletInfo> connected_tablets();
} // namespace spiderui
