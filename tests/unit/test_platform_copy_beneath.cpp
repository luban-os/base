// A file or a tree copied into an instance's own tree and out of it (luban.platform's
// copy_into_beneath, copy_out_of_beneath): a destination that ends in `/` or names a
// directory receives the file inside it, as cp does, on every system (xlings `subos cp`).
import std;
import luban.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace fs = std::filesystem;

namespace {

fs::path scratch(std::string_view name) {
    const auto dir = fs::temp_directory_path() / std::format("lb-copy-{}-{}", name, luban::platform::current_pid());
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void write(const fs::path& p, std::string_view text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

}  // namespace

int main() {
    "a file onto a path that ends in a separator lands inside that directory"_test = [] {
        const auto dir = scratch("slash");
        const auto root = dir / "root";
        fs::create_directories(root);
        write(dir / "in.txt", "into");
        const auto done = luban::platform::copy_into_beneath(dir / "in.txt", root, fs::path("tmp/"));
        expect(fatal(done.has_value())) << (done ? std::string{} : done.error());
        expect(read(root / "tmp" / "in.txt") == "into");
        expect(fs::is_directory(root / "tmp"));
        fs::remove_all(dir);
    };

    "a file onto a directory of the tree lands inside it; onto a name it is that name"_test = [] {
        const auto dir = scratch("dir");
        const auto root = dir / "root";
        fs::create_directories(root / "home");
        write(dir / "in.txt", "named");
        auto done = luban::platform::copy_into_beneath(dir / "in.txt", root, fs::path("home"));
        expect(fatal(done.has_value())) << (done ? std::string{} : done.error());
        expect(read(root / "home" / "in.txt") == "named");
        done = luban::platform::copy_into_beneath(dir / "in.txt", root, fs::path("home") / "other.txt");
        expect(fatal(done.has_value())) << (done ? std::string{} : done.error());
        expect(read(root / "home" / "other.txt") == "named");
        fs::remove_all(dir);
    };

    "a tree goes in under the name given and comes out again"_test = [] {
        const auto dir = scratch("tree");
        const auto root = dir / "root";
        fs::create_directories(root);
        write(dir / "src" / "a.txt", "a");
        write(dir / "src" / "sub" / "b.txt", "b");
        auto done = luban::platform::copy_into_beneath(dir / "src", root, fs::path("tmp") / "src");
        expect(fatal(done.has_value())) << (done ? std::string{} : done.error());
        expect(read(root / "tmp" / "src" / "sub" / "b.txt") == "b");
        done = luban::platform::copy_out_of_beneath(root, fs::path("tmp") / "src" / "a.txt", dir / "out.txt");
        expect(fatal(done.has_value())) << (done ? std::string{} : done.error());
        expect(read(dir / "out.txt") == "a");
        fs::remove_all(dir);
    };

    "a link inside the tree is not followed out of it; at the destination it is replaced"_test = [] {
        const auto dir = scratch("link");
        const auto root = dir / "root";
        const auto outside = dir / "outside";
        fs::create_directories(root / "tmp");
        fs::create_directories(outside);
        write(outside / "kept.txt", "host");
        write(dir / "in.txt", "copied");
        std::error_code ec;
        fs::create_directory_symlink(outside, root / "tmp" / "escape", ec);
        if (ec) skip("this user may not make a link here (Windows without the right): " + ec.message());
        auto done = luban::platform::copy_into_beneath(dir / "in.txt", root, fs::path("tmp") / "escape" / "kept.txt");
        expect(!done.has_value()) << "a copy through a link that leads off the tree was made";
        expect(read(outside / "kept.txt") == "host");
        done = luban::platform::copy_out_of_beneath(root, fs::path("tmp") / "escape" / "kept.txt", dir / "out.txt");
        expect(!done.has_value()) << "a copy out through a link that leads off the tree was made";
        done = luban::platform::copy_into_beneath(dir / "in.txt", root, fs::path("tmp") / "escape");
        expect(fatal(done.has_value())) << (done ? std::string{} : done.error());
        expect(!fs::is_symlink(fs::symlink_status(root / "tmp" / "escape"))) << "the link at the destination stayed";
        expect(read(root / "tmp" / "escape") == "copied");
        expect(read(outside / "kept.txt") == "host");
        fs::remove_all(dir);
    };
}
