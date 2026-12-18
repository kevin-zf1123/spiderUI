#include <spiderui/catalog.hpp>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace spiderui {
namespace {
using Bytes = Catalog::Bytes;
[[noreturn]] void invalid() {
    throw std::invalid_argument("Invalid MessagePack translation map");
}
void utf8(std::string_view text) {
    auto p = reinterpret_cast<const std::uint8_t*>(text.data());
    std::size_t i = 0;
    while (i < text.size()) {
        if (text.size() - i >= 8) {
            std::uint64_t word;
            std::memcpy(&word, p + i, 8);
            if (!(word & 0x8080808080808080ull)) {
                i += 8;
                // Test long ASCII runs in blocks. On a non-ASCII byte resume
                // at the start of its block, including a partial code point.
                while (text.size() - i >= 64) {
                    std::uint64_t words[8];
                    std::memcpy(words, p + i, sizeof(words));
                    const auto all = words[0] | words[1] | words[2] | words[3] |
                                     words[4] | words[5] | words[6] | words[7];
                    if (all & 0x8080808080808080ull)
                        break;
                    i += 64;
                }
                continue;
            }
        }
        unsigned c = p[i++];
        if (c < 0x80)
            continue;
        if (c < 0xc2 || c > 0xf4)
            invalid();
        const auto n = c < 0xe0 ? 1u : c < 0xf0 ? 2u : 3u;
        if (text.size() - i < n)
            invalid();
        auto first = p[i];
        if ((c == 0xe0 && first < 0xa0) || (c == 0xed && first >= 0xa0) || (c == 0xf0 && first < 0x90) ||
            (c == 0xf4 && first >= 0x90))
            invalid();
        for (unsigned k = 0; k < n; ++k)
            if ((p[i++] & 0xc0) != 0x80)
                invalid();
    }
}
class Source {
    std::span<const std::uint8_t> input;
    unsigned number(unsigned width) {
        if (input.size() < width)
            invalid();
        unsigned n = 0;
        for (unsigned i = 0; i < width; ++i)
            n = n * 256 + input[i];
        input = input.subspan(width);
        return n;
    }

public:
    explicit Source(std::span<const std::uint8_t> stream) : input(stream) {}
    unsigned count() {
        auto c = number(1);
        if ((c & 0xf0) == 0x80)
            return c & 15;
        if (c == 0xde)
            return number(2);
        if (c == 0xdf)
            return number(4);
        invalid();
    }
    std::string_view read() {
        const auto tag = number(1);
        std::size_t n;
        if ((tag & 0xe0) == 0xa0)
            n = tag & 31;
        else if (tag == 0xd9)
            n = number(1);
        else if (tag == 0xda)
            n = number(2);
        else if (tag == 0xdb)
            n = number(4);
        else
            invalid();
        if (input.size() < n)
            invalid();
        std::string_view value(reinterpret_cast<const char*>(input.data()), n);
        utf8(value);
        input = input.subspan(n);
        return value;
    }
    std::size_t remaining() const { return input.size(); }
};
std::size_t header(std::size_t n, bool map) {
    if (n > UINT32_MAX)
        throw std::length_error("MessagePack length overflow");
    if (n < (map ? 16u : 32u))
        return 1;
    if (!map && n <= UINT8_MAX)
        return 2;
    return n <= UINT16_MAX ? 3 : 5;
}
// The first pass checks the exact encoded size, including all headers.
// The writing pass only advances within that allocation.
void length(std::uint8_t*& out, std::size_t n, bool map) {
    const auto size = header(n, map);
    if (size == 1) {
        *out++ = std::uint8_t((map ? 0x80 : 0xa0) | n);
        return;
    }
    *out++ = size == 2 ? 0xd9 : map ? (size == 3 ? 0xde : 0xdf) : (size == 3 ? 0xda : 0xdb);
    for (auto width = size - 1; width; --width)
        *out++ = std::uint8_t(n >> ((width - 1) * 8));
}
// Store an entry index rather than duplicating strings or allocating a node
// per phrase. The underlying byte array is immutable for the view lifetime.
class Index {
    std::vector<std::uint32_t> slots_;
    std::size_t begin(std::string_view key) const {
        return std::hash<std::string_view>{}(key) & (slots_.size() - 1);
    }

public:
    explicit Index(std::size_t n) {
        if (n > slots_.max_size() / 2)
            throw std::length_error("Translation index overflow");
        slots_.resize(std::bit_ceil(std::max<std::size_t>(1, 2 * n)));
    }
    void insert(std::span<const Translation> items, std::size_t n) {
        const auto key = items[n].key;
        auto i = begin(key);
        while (slots_[i]) {
            if (items[slots_[i] - 1].key == key)
                invalid();
            i = (i + 1) & (slots_.size() - 1);
        }
        slots_[i] = std::uint32_t(n + 1);
    }
    std::optional<std::string_view> find(std::span<const Translation> items, std::string_view key) const {
        auto i = begin(key);
        while (slots_[i]) {
            const auto& entry = items[slots_[i] - 1];
            if (entry.key == key)
                return entry.text;
            i = (i + 1) & (slots_.size() - 1);
        }
        return {};
    }
};
} // namespace
struct Catalog::Data {
    Bytes bytes;
    std::vector<Translation> items;
    Index index;
    Data(Bytes data, std::size_t count) : bytes(std::move(data)), index(count) { items.reserve(count); }
};
Catalog::Bytes Catalog::encode(std::span<const Translation> entries) {
    Bytes result;
    auto size = header(entries.size(), true);
    auto grow = [&](std::size_t n) {
        const auto prefix = header(n, false);
        if (prefix > result.max_size() - size || n > result.max_size() - size - prefix)
            throw std::length_error("Translation map overflow");
        size += n + prefix;
    };
    Index index(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        grow(entry.key.size());
        grow(entry.text.size());
        index.insert(entries, i);
    }
    result.resize(size);
    auto* next = result.data();
    length(next, entries.size(), true);
    auto write = [&](std::string_view text) {
        utf8(text);
        length(next, text.size(), false);
        if (!text.empty()) {
            std::memcpy(next, text.data(), text.size());
            next += text.size();
        }
    };
    for (auto& entry : entries) {
        write(entry.key);
        write(entry.text);
    }
    return result;
}
Catalog Catalog::decode(Bytes bytes) {
    Source src(bytes);
    const auto count = src.count();
    if (count > src.remaining() / 2)
        invalid();
    auto data = std::make_shared<Data>(std::move(bytes), count);
    for (std::size_t n = 0; n < count; ++n) {
        data->items.push_back({src.read(), src.read()});
        data->index.insert(data->items, n);
    }
    if (src.remaining())
        invalid();
    Catalog result;
    result.data_ = std::move(data);
    return result;
}
Catalog Catalog::load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in)
        throw std::runtime_error("Unable to open language file");
    const std::streamoff end = in.tellg();
    if (end < 0 || std::uintmax_t(end) > Bytes{}.max_size() || end > std::numeric_limits<std::streamsize>::max())
        throw std::length_error("Invalid language file size");
    Bytes bytes(static_cast<std::size_t>(end));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(end)))
        throw std::runtime_error("Incomplete language file");
    return decode(std::move(bytes));
}
std::future<Catalog> Catalog::load_async(std::filesystem::path file) {
    return std::async(std::launch::async, [file = std::move(file)] { return load(file); });
}
std::span<const Translation> Catalog::entries() const {
    if (!data_)
        return {};
    return data_->items;
}
std::optional<std::string_view> Catalog::find(std::string_view key) const {
    if (!data_)
        return {};
    return data_->index.find(data_->items, key);
}
bool Translations::apply() {
    auto it = installed_.find(requested_);
    if (it == installed_.end()) {
        if (current_)
            return false;
        it = installed_.find(fallback_);
        if (it == installed_.end())
            return false;
    }
    if (active_ == it->first && current_)
        return false;
    current_ = it->second;
    active_ = it->first;
    return true;
}
void Translations::load(std::string locale, std::filesystem::path file) {
    if (locale.empty() || pending_.contains(locale))
        throw std::invalid_argument("Invalid or pending locale");
    pending_.emplace(std::move(locale), Catalog::load_async(std::move(file)));
}
void Translations::install(std::string locale, Catalog c) {
    if (locale.empty() || !c)
        throw std::invalid_argument("Invalid translation catalog");
    if (locale == fallback_)
        base_ = c;
    if (locale == active_)
        current_ = c;
    installed_.insert_or_assign(std::move(locale), std::move(c));
    apply();
}
void Translations::fallback(std::string locale) {
    fallback_ = std::move(locale);
    auto it = installed_.find(fallback_);
    base_ = it == installed_.end() ? Catalog{} : it->second;
    apply();
}
bool Translations::select(std::string locale) {
    requested_ = std::move(locale);
    return apply();
}
bool Translations::poll() {
    bool changed = false;
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }
        auto entry = pending_.extract(it++);
        try {
            auto locale = entry.key();
            auto item = entry.mapped().get();
            const bool active = locale == requested_ || locale == active_ || locale == fallback_;
            install(std::move(locale), std::move(item));
            changed |= active;
        } catch (const std::exception& e) {
            failures_.emplace_back(entry.key(), e.what());
        }
    }
    return changed;
}
std::string Translations::text(std::string_view key) const {
    if (auto text = current_.find(key))
        return std::string(*text);
    if (auto text = base_.find(key))
        return std::string(*text);
    return std::string(key);
}
} // namespace spiderui
