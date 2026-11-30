#include "save_transaction.h"
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using Name = fs::path::string_type;

static void check(bool v, const char *message) { if (!v) throw std::runtime_error(message); }
static void number(std::string &out, uint64_t value) { out.append(reinterpret_cast<const char *>(&value), sizeof value); }
static void add(std::string &out, int version, bool directory, const Name &name, const std::string &data = {}) {
    out += directory ? 'D' : 'F';
    number(out, 0); number(out, 0); number(out, 0);
    if (version >= 3) number(out, 0);
    if (version >= 2) number(out, 0);
    number(out, name.size() * sizeof(Name::value_type));
    out.append(reinterpret_cast<const char *>(name.data()), name.size() * sizeof(Name::value_type));
    if (!directory) { number(out, data.size()); out += data; }
}
static void put(const fs::path &path, const std::string &bytes) {
    std::ofstream f(path, std::ios::binary); f.write(bytes.data(), bytes.size()); f.close(); check(!f.fail(), "write failed");
}
static std::string read(const fs::path &path) {
    std::ifstream f(path, std::ios::binary); check(bool(f), "open failed");
    return {std::istreambuf_iterator<char>(f), {}};
}

int main(int argc, char **argv) try {
    check(argc == 4, "expected root, version, scenario");
    fs::path root(argv[1]); int version = std::stoi(argv[2]); std::string scenario(argv[3]);
    check(version >= 1 && version <= 4, "bad version");
    check(fs::create_directory(root), "create root failed");
    check(recomp_save_initialize(root.string().c_str()), "initialization failed");
    auto storage = root / ".recomp-storage", live = storage / "partition1", undo = storage / "save-undo-v1" / "undo";
    auto restored = version == 4 ? live : live / "UDATA";
    fs::create_directories(restored); put(restored / "keep", "ORIGINAL");
    std::string image = "rsundo0"; image += char('0' + version); number(image, 0);
    add(image, version, true, {});
    if (scenario == "valid_unicode") {
#ifdef _WIN32
        Name folder = fs::path(L"\u30bb\u30fc\u30d6").native(), leaf = fs::path(L"\u00e9pee.dat").native();
#else
        Name folder = fs::path(u8"\u30bb\u30fc\u30d6").native(), leaf = fs::path(u8"\u00e9pee.dat").native();
#endif
        add(image, version, true, folder);
        add(image, version, false, (fs::path(folder) / fs::path(leaf)).native(), "VALID");
    } else {
        const bool directory = scenario.rfind("dir_", 0) == 0;
        const bool nested = scenario.find("nested") != std::string::npos;
        Name name = fs::path("victim").native();
        if (nested) {
            add(image, version, true, fs::path("parent").native());
            name = (fs::path("parent") / fs::path("victim")).native();
        }
        if (scenario.find("collision") != std::string::npos) add(image, version, directory, name, "one");
        if (scenario.find("start") != std::string::npos) name.insert(name.begin(), Name::value_type{});
        else if (scenario.find("end") != std::string::npos) name.push_back(Name::value_type{});
        else { name.push_back(Name::value_type{}); name += fs::path("suffix").native(); }
        add(image, version, directory, name, "two");
    }
    uint64_t size = image.size(); std::memcpy(image.data() + 8, &size, sizeof size); put(undo, image);
    const bool ok = recomp_save_initialize(root.string().c_str());
    if (scenario == "valid_unicode") {
        check(ok && !fs::exists(undo), "valid journal rejected");
#ifdef _WIN32
        auto recovered = restored / fs::path(L"\u30bb\u30fc\u30d6") / fs::path(L"\u00e9pee.dat");
#else
        auto recovered = restored / fs::path(u8"\u30bb\u30fc\u30d6") / fs::path(u8"\u00e9pee.dat");
#endif
        check(read(recovered) == "VALID" && !fs::exists(restored / "keep"), "valid restore incorrect");
    } else {
        check(!ok && fs::exists(undo), "malformed journal was not rejected with undo retained");
        check(read(restored / "keep") == "ORIGINAL", "live data changed during rejection");
        check(read(undo) == image, "undo bytes changed during rejection");
    }
    std::cout << "PASS v" << version << " " << scenario << '\n'; return 0;
} catch (const std::exception &e) { std::cerr << "FAIL " << e.what() << '\n'; return 1; }
