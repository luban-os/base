// A source that does not answer (design 2026-12-31 D336): what it may take is one bound for all its attempts, it is given
// up once, and one that answered, with whatever, is not one of these.
import std;
import luban.http;
import luban.testkit;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace fs = std::filesystem;
namespace http = luban::http;

namespace {

struct Asked {
    std::map<std::string, int> attempts;
    std::map<std::string, int> given_up;
    http::DownloadFileResult result;
};

Asked ask(std::vector<std::string> urls, std::function<http::DownloadFileResult(const std::string&, const fs::path&)> source) {
    Asked asked;
    http::DownloadOptions o;
    o.destFile = fs::temp_directory_path() / std::format("unanswered-{:x}", std::random_device{}());
    o.urls = std::move(urls);
    o.retryCount = 2;
    o.connectTimeoutSec = 2;
    o.transferOverride = [&](const std::string& url, const fs::path& file) { ++asked.attempts[url]; return source(url, file); };
    o.onUnanswered = [&](const std::string& url, double) { ++asked.given_up[url]; };
    asked.result = http::download_file(o);
    std::error_code ec;
    fs::remove(o.destFile, ec);
    return asked;
}

const http::DownloadFileResult kSilent{.error = "timed out", .failure = http::FailureKind::Transfer, .answered = false};

}  // namespace

UTest HttpUnanswered__IsGivenUpOnceForAllItsAttempts{"HttpUnanswered.IsGivenUpOnceForAllItsAttempts", [] {
    // Refused at once: asked again as often as may be, and then given up.
    const auto refused = ask({"https://a/x"}, [](const auto&, const auto&) { return kSilent; });
    expect(!refused.result.success && !refused.result.answered);
    expect(eq(refused.attempts.at("https://a/x"), 3));
    expect(eq(refused.given_up.at("https://a/x"), 1));

    // Silent for as long as the bound is: not asked again, and the next source is.
    const auto silent = ask({"https://a/x", "https://b/x"}, [](const std::string& url, const fs::path& file) -> http::DownloadFileResult {
        if (url.starts_with("https://a")) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1700));   // what the case is about: a source that takes this long
            return kSilent;
        }
        std::ofstream(file) << "here";
        return {.success = true, .bytesWritten = 4};
    });
    expect(silent.result.success);
    expect(eq(silent.attempts.at("https://a/x"), 1));
    expect(eq(silent.given_up.at("https://a/x"), 1));

    // A status is an answer.
    const auto absent = ask({"https://a/x"}, [](const auto&, const auto&) {
        return http::DownloadFileResult{.error = "HTTP 404", .failure = http::FailureKind::Source};
    });
    expect(absent.given_up.empty() && absent.result.answered);
}};
