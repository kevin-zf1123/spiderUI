#include <spiderui/catalog.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace spiderui;
void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void rejects(auto f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Malformed catalog accepted");
}
int main() {
    using B = Catalog::Bytes;
    auto english = Catalog::decode(B{0x82, 0xa4, 'f', 'i', 'l', 'e',  0xa4, 'F', 'i', 'l', 'e',
                                     0xa4, 's',  'a', 'v', 'e', 0xa4, 'S',  'a', 'v', 'e'});
    check(english.find("file") == "File" && !english.find("missing"), "translation lookup");
    const Translation ja[] = {{"save", "保存"}, {"sentence", "名は「{0}」"}, {"empty", ""}};
    auto data = Catalog::encode(ja);
    auto japanese = Catalog::decode(data);
    check(japanese.find("empty") == "" && japanese.entries().size() == 3, "encoded catalog");
    for (std::size_t i = 0; i < data.size(); ++i)
        rejects([&] { Catalog::decode({data.begin(), data.begin() + i}); });
    rejects([] { Catalog::decode({0xdf, 0xff, 0xff, 0xff, 0xff}); });
    rejects([] { Catalog::decode({0x81, 0xa1, 'a', 0xa3, 0xed, 0xb0, 0x80}); });
    rejects([] { Catalog::decode({0x81, 0xa1, 'a', 0xc1}); });
    rejects([] { Catalog::decode({0x82, 0xa1, 'a', 0xa0, 0xa1, 'a', 0xa1, 'b'}); });
    rejects([] { Catalog::decode({0x80, 0}); });
    rejects([] {
        const Translation duplicate[] = {{"a", "1"}, {"a", "2"}};
        Catalog::encode(duplicate);
    });
    for (unsigned n : {31, 32, 255, 256, 65535, 65536}) {
        auto text = std::string(n, 'x');
        const Translation entries[] = {{"value", text}};
        auto copy = Catalog::decode(Catalog::encode(entries));
        check(copy.find("value") == text, "string length boundary");
    }
    check(Catalog::encode({}) == B{0x80}, "empty MessagePack map");
    for (auto index : {7, 8, 63, 64, 70, 71, 72, 127, 135}) {
        auto text = std::string(index, 'a') + "描🖋" + std::string(79, 's');
        const Translation entries[] = {{"tool", text}};
        auto good = Catalog::encode(entries);
        check(Catalog::decode(good).find("tool") == text, "UTF-8 across an ASCII block");
        auto bad = good;
        bad[bad.size() - text.size() + index + 1] = 0xff;
        rejects([&] { Catalog::decode(bad); });
        text[index + 1] = char(0x7f);
        const Translation invalid[] = {{"tool", text}};
        rejects([&] { Catalog::encode(invalid); });
    }
    for (unsigned count : {15u, 16u, 65535u, 65536u}) {
        std::vector<std::string> keys(count);
        std::vector<Translation> rows;
        for (unsigned i = 0; i < count; ++i) {
            keys[i] = std::to_string(i);
            rows.push_back({keys[i], {}});
        }
        auto data = Catalog::encode(rows);
        check(data[0] == (count < 16 ? 0x8f : count <= 65535 ? 0xde : 0xdf), "map header");
        auto catalog = Catalog::decode(std::move(data));
        check(catalog.entries().size() == count && catalog.find(keys.back()) == "", "map boundary");
    }
    Translations tr;
    tr.install("en", english);
    tr.fallback("en");
    auto before = tr.text("save");
    tr.install("ja", japanese);
    tr.select("ja");
    check(tr.text("save") == "保存" && tr.text("file") == "File" && tr.text("absent") == "absent" &&
              before == "Save",
          "live selection and fallback");
    auto path =
        std::filesystem::temp_directory_path() /
        ("spider-ui-translations-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(path);
    {
        std::ofstream f(path / "ja.msgpack", std::ios::binary);
        f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    }
    tr.select("en");
    tr.load("another", path / "ja.msgpack");
    tr.load("bad", path / "missing.msgpack");
    tr.select("another");
    while (tr.pending()) {
        check(tr.text("file") == "File", "fallback during async publication");
        tr.poll();
        std::this_thread::yield();
    }
    check(tr.language() == "another" && tr.text("save") == "保存" && tr.failures().size() == 1,
          "asynchronous load");
    std::filesystem::remove(path / "ja.msgpack");
    std::filesystem::remove(path);
    std::cout << "Portable MessagePack, live switching, async load and invalid maps passed\n";
}
