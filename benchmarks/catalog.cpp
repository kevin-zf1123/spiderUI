#include <spiderui/catalog.hpp>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <string>
#include <ctime>
#include <vector>
using namespace spiderui;
namespace {
using Clock = std::chrono::steady_clock;
double ms(Clock::time_point begin) {
    return std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
}
void report(std::string_view task, std::vector<double> v) {
    std::cout << task << " ms: first " << v.front();
    std::ranges::sort(v);
    std::cout << " median " << v[v.size() / 2] << " max " << v.back() << '\n';
}
void measure(std::string_view name, std::string_view seed, const std::filesystem::path& file, std::size_t rounds) {
    std::size_t count = 0;
    constexpr std::size_t target = 1024 * 1024;
    std::vector<std::string> values, keys;
    while (count < target) {
        auto label = std::string(seed);
        if (target - count < label.size())
            label = std::string(target - count, 's');
        keys.push_back("tools.panel." + std::to_string(keys.size()));
        values.push_back(std::move(label));
        count += values.back().size();
    }
    std::vector<Translation> rows;
    for (std::size_t i = 0; i < keys.size(); ++i)
        rows.push_back({keys[i], values[i]});
    std::cout << name << " text " << count << " strings " << rows.size() << " rounds " << rounds << '\n';
    std::vector<double> encoding, decoding, disk, swap, total;
#ifdef CLOCK_THREAD_CPUTIME_ID
    auto thread_ms = [] {
        timespec ts{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts))
            throw std::runtime_error("Cannot read thread time");
        return double(ts.tv_sec) * 1000. + double(ts.tv_nsec) * 1e-6;
    };
    std::vector<double> encode_thread, decode_thread;
#endif
    for (auto* values : {&encoding, &decoding, &disk, &swap, &total}) values->reserve(rounds);
    for (std::size_t round = 0; round < rounds; ++round) {
#ifdef CLOCK_THREAD_CPUTIME_ID
        auto cpu = thread_ms();
#endif
        auto start = Clock::now();
        auto data = Catalog::encode(rows);
        encoding.push_back(ms(start));
#ifdef CLOCK_THREAD_CPUTIME_ID
        encode_thread.push_back(thread_ms() - cpu);
#endif
        if (round == 0) {
            std::ofstream f(file, std::ios::binary);
            f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
            if (!f)
                throw std::runtime_error("Cannot write benchmark input");
            std::cout << "file bytes " << data.size() << '\n';
        }
#ifdef CLOCK_THREAD_CPUTIME_ID
        cpu = thread_ms();
#endif
        start = Clock::now();
        auto map = Catalog::decode(std::move(data));
        decoding.push_back(ms(start));
#ifdef CLOCK_THREAD_CPUTIME_ID
        decode_thread.push_back(thread_ms() - cpu);
#endif
        total.push_back(encoding.back() + decoding.back());
        if (map.find(keys.back()) != values.back())
            throw std::runtime_error("Wrong output");
        start = Clock::now();
        auto another = Catalog::load(file);
        disk.push_back(ms(start));
        Translations t;
        t.install("a", map);
        t.install("b", another);
        t.select("a");
        start = Clock::now();
        t.select("b");
        swap.push_back(ms(start));
        for (auto row : rows)
            if (another.find(row.key) != row.text)
                throw std::runtime_error("Changed text");
    }
    report("encode", encoding);
    report("decode+index", decoding);
    report("encode+decode+index", total);
#ifdef CLOCK_THREAD_CPUTIME_ID
    report("encode-thread", encode_thread);
    report("decode-thread", decode_thread);
#endif
    report("read+decode+index", disk);
    report("select", swap);
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    auto dir = std::filesystem::path(argv[1]);
    std::filesystem::create_directories(dir);
    measure("single", std::string(1024 * 1024, 'a'), dir / "single.msgpack", 25);
    measure("en", "Choose the previous drawing on the light table", dir / "en.msgpack", 25);
    measure("zh", "点击标题，拖动到要放置面板的位置。", dir / "zh.msgpack", 25);
    measure("ja", "ブラシのサイズと筆圧を調整します。", dir / "ja.msgpack", 25);
    measure("short", "选择图层", dir / "short.msgpack", 25);
}
