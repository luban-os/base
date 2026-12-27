// openbus's model and wire (specs/openbus/SPEC.md): paths and
// patterns, frames, the fields codec, envelopes, region references, the
// histogram a router reports with.
import luban.testkit;
import std;
import openbus;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace ob = openbus;

UTest Openbus__PathsAndPatterns{"Openbus.PathsAndPatterns", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-MODEL"}, [] {
    expect(static_cast<bool>(ob::valid_path("host/h1/system/desk/service/xdesk/state")));
    expect(!static_cast<bool>(ob::valid_path("host/H1")));
    expect(!static_cast<bool>(ob::valid_path("host//x")));
    expect(!static_cast<bool>(ob::valid_path("host/*/x"))) << "a wildcard is a pattern's, never an offer's";
    expect(static_cast<bool>(ob::valid_pattern("host/*/system/**")));
    expect(static_cast<bool>(ob::matches("host/*/topic/x", "host/h1/topic/x")));
    expect(!static_cast<bool>(ob::matches("host/*/topic/x", "host/h1/system/a/topic/x")));
    expect(static_cast<bool>(ob::matches("host/**/topic/x", "host/h1/system/a/topic/x")));
    expect(static_cast<bool>(ob::matches("host/**/topic/x", "host/topic/x"))) << "** takes zero segments too";
    expect(static_cast<bool>(ob::matches("**", "a/b/c")));
    expect(!static_cast<bool>(ob::matches("a/*", "a")));

    // Against every length each `**` can take, tried one after another, on patterns and paths of a few names.
    const std::function<bool(std::span<const std::string>, std::span<const std::string>)> tried = [&](auto pattern, auto path) -> bool {
        if (pattern.empty()) return path.empty();
        if (pattern[0] != "**") return !path.empty() && (pattern[0] == "*" || pattern[0] == path[0]) && tried(pattern.subspan(1), path.subspan(1));
        for (std::size_t n = 0; n <= path.size(); ++n)
            if (tried(pattern.subspan(1), path.subspan(n))) return true;
        return false;
    };
    const auto joined = [](const std::vector<std::string>& s) { return s | std::views::join_with('/') | std::ranges::to<std::string>(); };
    std::mt19937 random{20261224};
    int matched = 0;
    for (int round = 0; round < 20000; ++round) {
        std::vector<std::string> pattern(1 + random() % 6), path(1 + random() % 7);
        for (auto& s : pattern) s = std::array{"a", "b", "*", "**"}[random() % 4];
        for (auto& s : path) s = std::array{"a", "b"}[random() % 2];
        const bool does = ob::matches(joined(pattern), joined(path));
        expect(does == tried(pattern, path)) << joined(pattern) << " " << joined(path);
        matched += does;
    }
    expect(matched > 1000 && matched < 19000);
    // One that never fits is told as soon as any other: whoever sends a pattern does not hold the router.
    std::string many = "a", deep = "a";
    for (std::size_t k = 0; k + 3 < ob::kMaxSegments; ++k) deep += "/b";
    for (std::size_t k = 0; 2 * k + 4 < ob::kMaxSegments; ++k) many += "/**/b";
    const auto begun = std::chrono::steady_clock::now();
    for (int k = 0; k < 1000; ++k) expect(!ob::matches(many + "/zz", deep));
    // Whether two patterns have a path in common: by trying every short path of a few segments.
    std::vector<std::string> paths;
    for (int n = 1; n <= 4; ++n)
        for (int code = 0; code < static_cast<int>(std::pow(3, n)); ++code) {
            std::string path;
            for (int k = 0, left = code; k < n; ++k, left /= 3) path += (path.empty() ? "" : "/") + std::string(1, static_cast<char>('a' + left % 3));
            paths.push_back(std::move(path));
        }
    std::vector<std::string> patterns;
    for (int n = 1; n <= 3; ++n)
        for (int code = 0; code < static_cast<int>(std::pow(4, n)); ++code) {
            std::string pattern;
            for (int k = 0, left = code; k < n; ++k, left /= 4) pattern += (pattern.empty() ? "" : "/") + std::string{std::array{"a", "b", "*", "**"}[static_cast<std::size_t>(left % 4)]};
            patterns.push_back(std::move(pattern));
        }
    for (const auto& one : patterns)
        for (const auto& other : patterns) {
            const bool found = std::ranges::any_of(paths, [&](const std::string& path) { return ob::matches(one, path) && ob::matches(other, path); });
            if (ob::meet(one, other) != found) expect(fatal(false)) << one << other;
        }
    expect(ob::Permissions{} == ob::Permissions{} && !ob::Permissions{}.allows(ob::May::call, "a"));
    expect(ob::Permissions::all().allows(ob::May::offer, "a/b"));
    const auto under = ob::Permissions::under("run/1");
    expect(under.allows(ob::May::publish, "run/1/x") && under.allows(ob::May::open, "run/1") && !under.allows(ob::May::call, "run/10/x"));
    expect(std::chrono::steady_clock::now() - begun < std::chrono::seconds{10});
    expect(eq(ob::endpoint_kind("device"), ob::EndpointKind::device));
}};

UTest Openbus__ATreeIsAllBeneathAPath{"Openbus.ATreeIsAllBeneathAPath", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-MODEL"}, [] {
    expect(eq(openbus::tree_of("a/b/**").value_or(""), std::string_view{"a/b"}) && !openbus::tree_of("a/b") && !openbus::tree_of("**") && !openbus::tree_of("/**"));
    for (const auto* good : {"a", "a/b/**", "a/**"}) expect(openbus::valid_offer(good)) << good;
    for (const auto* bad : {"", "**", "a/*", "a/**/b", "a/*/**", "A/**", "a//**"}) expect(!openbus::valid_offer(bad)) << bad;
    expect(openbus::answers_at("a/b/c") == std::vector<std::string>{"a/b/c", "a/b/c/**", "a/b/**", "a/**"});
    // Offering one takes all of it; whoever may use anything in it knows of it.
    openbus::Permissions may;
    may.offer = {"a/*", "b/**", "c/**/d", "e/f"};
    for (const auto* yes : {"b/**", "b/x/**", "a/x", "e/f"}) expect(may.allows(openbus::May::offer, yes)) << yes;
    for (const auto* no : {"a/**", "a/x/**", "c/**", "c/x/d/**", "e/**", "e/f/**"}) expect(!may.allows(openbus::May::offer, no)) << no;
    openbus::Permissions calls;
    calls.call = {"run/5/outside/start", "x/*/y"};
    expect(calls.names_any("run/5/outside/**") && calls.names_any("x/**") && calls.names_any("run/**") && !calls.names_any("run/6/**") && !calls.names_any("run/5/outside/stop"));
    expect(!calls.allows(openbus::May::call, "run/5/outside/**"));
}};

UTest Openbus__FramesRoundTripAndAStreamIsCutAnywhere{"Openbus.FramesRoundTripAndAStreamIsCutAnywhere", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-MODEL"}, [] {
    ob::Frame f{.kind = static_cast<std::uint8_t>(ob::Kind::reply), .flags = ob::with_priority(0, ob::Priority::bulk),
                .codec = 1, .channel = 77, .seq = 5, .trace = 0xdeadbeef, .payload = "{\"ok\":true}"};
    const auto bytes = ob::encode(f) + ob::encode(ob::Frame{.kind = static_cast<std::uint8_t>(ob::Kind::reply_end), .channel = 77});
    expect(eq(bytes.substr(0, 2), "OB"));
    ob::Decoder d;
    std::vector<ob::Frame> got;
    for (char c : bytes) {   // a byte at a time: frames are whole however the stream is cut
        d.feed(std::string_view(&c, 1));
        while (auto n = d.next()) {
            expect(fatal(static_cast<bool>(n.has_value())));
            if (!*n) break;
            got.push_back(std::move(**n));
        }
    }
    expect(fatal(eq(got.size(), 2u)));
    expect(eq(got[0].payload, f.payload));
    expect(eq(got[0].channel, 77u));
    expect(eq(got[0].trace, 0xdeadbeefu));
    expect(eq(ob::priority_of(got[0].flags), ob::Priority::bulk));
    expect(static_cast<bool>(got[1].is(ob::Kind::reply_end)));
    ob::Decoder bad;
    bad.feed("XX" + std::string(30, '\0'));
    expect(eq(bad.next().error(), ob::WireError::bad_magic));
    auto huge = ob::encode_header(f, static_cast<std::uint32_t>(ob::kMaxPayload + 1));
    ob::Decoder big;
    big.feed(std::string_view(huge.data(), huge.size()));
    expect(eq(big.next().error(), ob::WireError::too_large));
    expect(eq(ob::name_of(static_cast<ob::Kind>(200)), "?"));
}};

UTest Openbus__FieldsAndEnvelopes{"Openbus.FieldsAndEnvelopes", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-MODEL"}, [] {
    ob::Fields f{{"path", "service/x"}, {"feature", "regions"}, {"feature", "direct"}};
    f.add("n", 42);
    const auto back = ob::Fields::decode(f.encode());
    expect(fatal(static_cast<bool>(back.has_value())));
    expect(eq(back->value("path"), "service/x"));
    expect(eq(back->all("feature").size(), 2u));
    expect(eq(back->number("n"), 42));
    expect(!static_cast<bool>(ob::Fields::decode(std::string("\x05\x00" "ab", 4)).has_value())) << "a cut field is malformed";
    const auto payload = ob::address(ob::Fields{{"path", "service/x"}}, std::string("\0body", 5));
    const auto env = ob::open_envelope(payload);
    expect(fatal(static_cast<bool>(env.has_value())));
    expect(eq(env->fields.value("path"), "service/x"));
    expect(eq(env->body, std::string_view("\0body", 5)));
    expect(static_cast<bool>(ob::addressed(static_cast<std::uint8_t>(ob::Kind::publish))));
    expect(!static_cast<bool>(ob::addressed(static_cast<std::uint8_t>(ob::Kind::reply))));
}};

UTest Openbus__RegionsTasksAndTheHistogram{"Openbus.RegionsTasksAndTheHistogram", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-MODEL"}, [] {
    const ob::RegionRef r{.id = 3, .offset = 1ull << 40, .length = 8294400, .version = 9};
    const auto back = ob::decode_region_ref(ob::encode(r));
    expect(fatal(static_cast<bool>(back.has_value())));
    expect(eq(back->offset, r.offset));
    expect(eq(back->length, r.length));
    expect(eq(ob::region_kind("cuda-ipc"), ob::RegionKind::cuda_ipc));
    expect(eq(ob::coherence("owned"), ob::Coherence::owned));
    expect(eq(ob::task_state("input-required"), ob::TaskState::input_required));
    expect(static_cast<bool>(ob::finished(ob::TaskState::canceled)));
    expect(static_cast<bool>(ob::valid_effect("irreversible")));
    expect(!static_cast<bool>(ob::valid_effect("dangerous")));
    ob::Histogram h;
    for (int k = 0; k < 99; ++k) h.add(1000);    // ~1 µs
    h.add(1'000'000);                             // ~1 ms
    expect(eq(h.count(), 100u));
    expect(eq(h.percentile(0.5), 1024u));
    expect(ge(h.percentile(1.0), 1'000'000u));
    const auto again = ob::Histogram::decode(h.encode());
    expect(fatal(static_cast<bool>(again.has_value())));
    expect(eq(again->count(), 100u));
}};
