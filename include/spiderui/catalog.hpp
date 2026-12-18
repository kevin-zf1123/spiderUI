#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <future>
#include <map>

namespace spiderui {
struct Translation {
    std::string_view key, text;
};
// A standard MessagePack map with UTF-8 string keys and values. The immutable
// shared storage owns all views and remains valid across copies of the catalog.
class Catalog {
    struct Data;
    std::shared_ptr<const Data> data_;

public:
    using Bytes = std::vector<std::uint8_t>;
    static Bytes encode(std::span<const Translation>);
    static Catalog decode(Bytes);
    static Catalog load(const std::filesystem::path&);
    static std::future<Catalog> load_async(std::filesystem::path);
    std::span<const Translation> entries() const;
    std::optional<std::string_view> find(std::string_view key) const;
    explicit operator bool() const { return bool(data_); }
};
// One per application, used by its UI thread. Reads and indexing run in the
// background. poll() publishes complete catalogs without blocking on disk.
class Translations {
    std::map<std::string, Catalog, std::less<>> installed_;
    std::map<std::string, std::future<Catalog>, std::less<>> pending_;
    std::string requested_, active_, fallback_;
    Catalog current_, base_;
    std::vector<std::pair<std::string, std::string>> failures_;
    bool apply();

public:
    void load(std::string locale, std::filesystem::path);
    void install(std::string locale, Catalog);
    bool select(std::string locale);
    bool poll();
    bool pending() const { return !pending_.empty(); }
    bool ready(std::string_view locale) const { return installed_.contains(locale); }
    std::string_view language() const { return active_; }
    const auto& failures() const { return failures_; }
    void fallback(std::string locale);
    // Copies out a stable string so controls, deferred callbacks and previous
    // frames cannot dangle during a language switch.
    std::string text(std::string_view key) const;
};
} // namespace spiderui
