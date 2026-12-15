// luban.subos.worker in an image (the manifest selects this unit for the openkal targets). The
// worker the host door starts is this image's own program: its trace is the door's, and the
// recipe output is captured through the standard descriptors the image's C library gives it. The
// recipe logs an image reads and prepares are held to their rule by status: a name, a directory
// that is not a link, a regular file that is not a link -- checked before the file is opened,
// where the native units open without following a link.
module;
#include <cstdio>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
module luban.subos.worker;
import std;
import mcpplibs.os;
import luban.platform;

namespace luban::subos::worker {

namespace {

bool plain_name(std::string_view name) {
    return !name.empty() && name.find('/') == std::string_view::npos &&
           name.find('\\') == std::string_view::npos && name != "." && name != "..";
}

}  // namespace

bool install_trace(mcpplibs::os::channel::endpoint&) { return false; }

struct OutputCapture::State {
    int saved_out{-1};
    int saved_error{-1};
    int destination{-1};
    ~State() {
        std::cout.flush();
        std::cerr.flush();
        std::fflush(nullptr);
        if (saved_out >= 0) ::dup2(saved_out, 1);
        if (saved_error >= 0) ::dup2(saved_error, 2);
        for (int fd : {saved_out, saved_error, destination})
            if (fd >= 0) ::close(fd);
    }
};
OutputCapture::OutputCapture(const std::filesystem::path& path)
    : state_(std::make_unique<State>()) {
    std::cout.flush();
    std::cerr.flush();
    std::fflush(nullptr);
    state_->saved_out = ::fcntl(1, F_DUPFD_CLOEXEC, 6);
    state_->saved_error = ::fcntl(2, F_DUPFD_CLOEXEC, 6);
    state_->destination =
        ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (state_->saved_out < 0 || state_->saved_error < 0 || state_->destination < 0 ||
        ::dup2(state_->destination, 1) < 0 || ::dup2(state_->destination, 2) < 0)
        throw std::runtime_error(std::format("cannot capture recipe output in {}: {}",
                                             path.string(),
                                             std::error_code(errno, std::generic_category()).message()));
}
OutputCapture::~OutputCapture() = default;

std::expected<std::string, std::string> read_log(const std::filesystem::path& root, std::string_view name) {
    if (!plain_name(name)) return std::unexpected("invalid recipe log name");
    std::error_code ec;
    if (!std::filesystem::is_directory(std::filesystem::symlink_status(root, ec)))
        return std::unexpected("cannot open owned recipe directory");
    const auto file = root / std::string(name);
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file, ec)))
        return std::unexpected("recipe log must be a regular file");
    auto contents = mcpplibs::os::fs::read(file, (std::size_t{32} << 20) + 1);
    if (!contents) return std::unexpected("cannot read recipe output");
    if (contents->size() > (std::size_t{32} << 20)) return std::unexpected("recipe output exceeds 32 MiB log limit");
    return *contents;
}

bool prepare_log(const std::filesystem::path& path) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (std::filesystem::exists(status)) return std::filesystem::is_regular_file(status);
    return static_cast<bool>(mcpplibs::os::fs::append(path, {}));
}

}  // namespace luban::subos::worker
