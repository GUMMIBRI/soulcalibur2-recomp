"""Compile the project discovery function with a local filesystem stub."""
from pathlib import Path
import subprocess, tempfile

root = Path(__file__).resolve().parent.parent
header = (root / 'runtime' / 'sc2_ps5.h').read_text(encoding='utf-8')
start = header.index('inline bool PS5DiscoverGame(')
end = header.index('\n/* Do not turn a relative argv[0]', start)
function = header[start:end]
function = function.replace('std::filesystem::directory_iterator it(files, ec), end;',
                            'test_iterator it(files, ec), end;')
harness = r'''
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
namespace fs = std::filesystem;
static int inject = 0;
struct test_iterator {
    fs::directory_iterator inner;
    test_iterator() = default;
    test_iterator(const fs::path &path, std::error_code &ec) {
        if (inject == 1) { ec = std::make_error_code(std::errc::permission_denied); return; }
        inner = fs::directory_iterator(path, ec);
    }
    auto operator->() const { return inner.operator->(); }
    bool operator!=(const test_iterator &other) const { return inner != other.inner; }
    void increment(std::error_code &ec) {
        if (inject == 2) { ec = std::make_error_code(std::errc::io_error); return; }
        if (inject == 3) { ec = std::make_error_code(std::errc::no_such_file_or_directory); return; }
        if (inject == 4) { ec = std::make_error_code(std::errc::permission_denied); return; }
        inner.increment(ec);
    }
};
namespace sc2 {
static fs::path PS5AssetFile(const fs::path &file, const fs::path &) {
    std::error_code ec; return fs::is_regular_file(file, ec) && !ec ? file : fs::path{};
}
DISCOVERY
}
static void require(bool ok, const char *message) { if (!ok) { std::cerr << message << '\n'; std::exit(1); } }
int main(int argc, char **argv) {
    require(argc == 2, "missing root"); fs::path root(argv[1]); fs::create_directories(root);
    std::string xbe, disc, err;
    fs::create_directories(root / "disc"); std::ofstream(root / "disc" / "Default.xbe") << "legacy";
    require(sc2::PS5DiscoverGame(root, xbe, disc, err) && xbe.find("Default.xbe") != std::string::npos, "missing folder should allow legacy");
    xbe.clear(); disc.clear(); err.clear();
    inject = 1;
    require(!sc2::PS5DiscoverGame(root, xbe, disc, err) && err.find("game files") != std::string::npos, "injected access denied must fail");
    inject = 0; xbe.clear(); disc.clear(); err.clear();
    std::ofstream(root / "game files") << "not a directory";
    require(!sc2::PS5DiscoverGame(root, xbe, disc, err) && err.find("game files") != std::string::npos && xbe.empty() && disc.empty(), "non-directory should report error before legacy fallback");
    fs::remove(root / "game files"); fs::create_directory(root / "game files");
    xbe.clear(); disc.clear(); err.clear(); std::ofstream(root / "game files" / "disc.iso") << "disc";
    require(sc2::PS5DiscoverGame(root, xbe, disc, err) && disc.find("disc.iso") != std::string::npos, "conventional disc priority failed");
    fs::remove(root / "game files" / "disc.iso");
    std::ofstream(root / "game files" / "one.iso") << "1";
    for (inject = 2; inject <= 4; ++inject) {
        xbe.clear(); disc.clear(); err.clear();
        require(!sc2::PS5DiscoverGame(root, xbe, disc, err) && disc.empty(), "mid-enumeration error must not choose partial result");
    }
    inject = 0;
    std::ofstream(root / "game files" / "two.ISO") << "2";
    xbe.clear(); disc.clear(); err.clear();
    require(!sc2::PS5DiscoverGame(root, xbe, disc, err) && err.find("multiple") != std::string::npos, "ambiguous iso should fail");
    std::cout << "PASS legacy, injected access and iteration errors, non-directory, conventional ISO, ambiguous ISO\n";
}
'''.replace('DISCOVERY', function)
compiler = 'C:/.pe/tools/zig/zig-x86_64-windows-0.15.2/zig.exe'
with tempfile.TemporaryDirectory(prefix='sc2-game-discovery-') as tmp:
    source = Path(tmp) / 'discovery_fixture.cpp'
    source.write_text(harness, encoding='utf-8')
    exe = Path(tmp) / 'discovery_fixture.exe'
    subprocess.run([compiler, 'c++', '-std=c++17', '-O0', str(source), '-o', str(exe)], check=True)
    subprocess.run([str(exe), str(Path(tmp) / 'fixture')], check=True)
