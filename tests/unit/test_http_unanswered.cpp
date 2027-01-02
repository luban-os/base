// A source that does not answer (design 2026-12-31 D336): what it may take is one bound for all its attempts, it is given
// up once, and one that answered, with whatever, is not one of these.
import std;
import luban.http;
import luban.platform;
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

Asked ask(std::vector<std::string> urls, std::function<http::DownloadFileResult(const std::string&, const fs::path&)> source, std::string declared = {}) {
    Asked asked;
    http::DownloadOptions o;
    o.destFile = fs::temp_directory_path() / std::format("unanswered-{:x}", std::random_device{}());
    o.urls = std::move(urls);
    o.declaredUrl = std::move(declared);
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

// A host that takes the connection and says nothing is not waited out by a caller that wants no more of it.
UTest HttpUnanswered__ACallerEndsAWaitForTheFirstByte{"HttpUnanswered.ACallerEndsAWaitForTheFirstByte", [] {
    using namespace std::chrono_literals;
    auto listener = luban::platform::LoopbackListener::open();
    expect(fatal(listener.has_value())) << listener.error();
    std::atomic<bool> over{false};
    const std::jthread host([&](std::stop_token stop) {
        std::vector<luban::platform::TcpStream> held;
        while (!stop.stop_requested())
            if (auto client = listener->accept(20ms); client && *client) {
                held.push_back(std::move(**client));
                over = true;   // it is asked, and that is when the caller has another answer
            }
    });
    http::DownloadOptions o;
    o.destFile = fs::temp_directory_path() / std::format("unanswered-{:x}", std::random_device{}());
    o.urls = {std::format("https://127.0.0.1:{}/x", listener->port())};
    o.connectTimeoutSec = 30;
    o.isCancelled = [&] { return over.load(); };
    const auto begun = std::chrono::steady_clock::now();
    const auto result = http::download_file(o);
    expect(eq(result.failure, http::FailureKind::Cancelled)) << result.error;
    expect(lt(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - begun).count(), 10));
}};

// A source that answered with an error status gave its answer: it is asked once, not once per round. A failed download
// reports the declared address's answer; the other sources are counted.
UTest HttpUnanswered__AnAnsweredSourceIsAskedOnceAndTheDeclaredOneIsReported{"HttpUnanswered.AnAnsweredSourceIsAskedOnceAndTheDeclaredOneIsReported", [] {
    const auto answer = [](const std::string& url, const fs::path&) -> http::DownloadFileResult {
        if (url.starts_with("https://declared")) return {.error = "HTTP 404", .failure = http::FailureKind::Source, .status = 404};
        return {.error = "Connection failed", .failure = http::FailureKind::Transfer, .answered = false};
    };
    // The declared address first: the mirror is tried after it.
    const auto first = ask({"https://declared/x", "https://mirror/x"}, answer, "https://declared/x");
    expect(!first.result.success);
    expect(eq(first.attempts.at("https://declared/x"), 1));
    expect(first.result.error == "HTTP 404 (1 other source failed)");
    expect(first.result.failure == http::FailureKind::Source);

    // A mirror ordered first (the adaptive order may do that): the declared address is still the one reported.
    const auto second = ask({"https://mirror/x", "https://declared/x"}, answer, "https://declared/x");
    expect(second.result.error == "HTTP 404 (1 other source failed)");
    expect(eq(second.attempts.at("https://declared/x"), 1));

    // A server failing for a moment (503) is asked again in every round.
    const auto moment = ask({"https://declared/x"}, [](const auto&, const auto&) {
        return http::DownloadFileResult{.error = "HTTP 503", .failure = http::FailureKind::Source, .status = 503};
    }, "https://declared/x");
    expect(eq(moment.attempts.at("https://declared/x"), 3));
}};
