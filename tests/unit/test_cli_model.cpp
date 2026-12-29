// The shared command-line model (modules/cli): a tree declared once, help
// shown by level, suggestions for a mistyped word.
import luban.testkit;
import std;
import luban.climodel;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace spec = luban::climodel::spec;
using spec::Level;

namespace {

const spec::CommandSpec& tree() {
    static const spec::CommandSpec value{
        .name = "tool",
        .description = "a tool",
        .options = {{"--json", "machine-readable output", true},
                    {"--expert-flag", "only for experts", true, Level::Expert}},
        .children = {
            {.name = "new", .description = "make one", .arguments = {{"name", "its name", true}, {"kind", "which kind"}}},
            {.name = "enter", .description = "go in", .arguments = {{"name", "its name", true}}},
            {.name = "export", .description = "make an image", .arguments = {{"name", "", true}, {"file", "", true}},
             .level = Level::More},
            {.name = "install", .description = "install to a disk", .arguments = {{"device", "", true}},
             .level = Level::Expert},
        },
    };
    return value;
}

}  // namespace

UTest CliModel__HelpShowsTheCommonCommandsAndSaysHowToSeeTheRest{"CliModel.HelpShowsTheCommonCommandsAndSaysHowToSeeTheRest", tag{"area:cli"}, clause{"LUBAN-CLI-LEVELS"}, [] {
    const auto common = spec::render_help(tree(), tree(), "tool", Level::Common);
    expect(ne(common.find("new <name> [kind]"), std::string::npos)) << common;
    expect(ne(common.find("enter <name>"), std::string::npos)) << common;
    expect(eq(common.find("export"), std::string::npos)) << common;
    expect(eq(common.find("install"), std::string::npos)) << common;
    expect(eq(common.find("--expert-flag"), std::string::npos)) << common;
    expect(ne(common.find("more: tool help --all"), std::string::npos)) << common;

    const auto more = spec::render_help(tree(), tree(), "tool", Level::More);
    expect(ne(more.find("export <name> <file>"), std::string::npos)) << more;
    expect(eq(more.find("install"), std::string::npos)) << more;
    expect(ne(more.find("everything: tool help --all --expert"), std::string::npos)) << more;

    const auto all = spec::render_help(tree(), tree(), "tool", Level::Expert);
    expect(ne(all.find("install <device>"), std::string::npos)) << all;
    expect(eq(all.find("help --all"), std::string::npos)) << "nothing held back, nothing to point at\n" << all;
}};

// Categories, examples and the headings of options are data: a program draws
// its own pages of them, and another program reads them.
UTest CliModel__CommandsHaveACategoryAndExamples{"CliModel.CommandsHaveACategoryAndExamples", tag{"area:cli"}, clause{"LUBAN-CLI-LEVELS"}, [] {
    const spec::CommandSpec root{.name = "tool",
        .children = {{.name = "list", .description = "what there is", .group = "things"},
                     {.name = "prune", .description = "what nobody uses", .level = spec::Level::More, .group = "things"},
                     {.name = "add", .description = "one more", .options = {{.syntax = "--from <FILE>", .description = "as it says", .group = "Where from"}, {.syntax = "--quiet", .description = "no words"}},
                      .group = "making", .examples = {{"tool add x", "one of them"}}}},
        .groups = {{"things", "Things", "what there is"}, {"making", "Making", "new ones"}}};
    const auto names = [&](std::string_view group, spec::Level upto) {
        return spec::commands_of(root, group, upto) | std::views::transform(&spec::CommandSpec::name) | std::ranges::to<std::vector>();
    };
    expect(eq(names("things", spec::Level::Common), std::vector<std::string>{"list"}));
    expect(eq(names("things", spec::Level::More), std::vector<std::string>{"list", "prune"}));
    expect(names("list", spec::Level::Expert).empty() && spec::group_in(root, "list") == nullptr);
    expect(fatal(spec::group_in(root, "making") != nullptr));
    expect(eq(spec::group_in(root, "making")->heading, std::string{"Making"}));
    const auto json = spec::help_json(root);
    expect(eq(json["groups"][0]["name"].get<std::string>(), std::string{"things"}) && eq(json["subcommands"][1]["group"].get<std::string>(), std::string{"things"}));
    const auto& add = json["subcommands"][2];
    expect(eq(add["examples"][0]["command"].get<std::string>(), std::string{"tool add x"}));
    expect(eq(add["options"][0]["group"].get<std::string>(), std::string{"Where from"}) && !add["options"][1].contains("group"));
    // What has none of it says nothing of it.
    expect(!spec::help_json(root.children[0]).contains("examples") && !spec::help_json(root.children[0]).contains("groups"));
}};

UTest CliModel__AMistypedCommandOrOptionGetsTheNearestNames{"CliModel.AMistypedCommandOrOptionGetsTheNearestNames", tag{"area:cli"}, clause{"LUBAN-CLI-SUGGEST"}, [] {
    expect(eq(spec::suggest(tree(), tree(), "entr"), std::vector<std::string>{"enter"}));
    expect(eq(spec::suggest(tree(), tree(), "exprot").front(), "export"));
    expect(eq(spec::suggest(tree(), tree(), "--jsn"), std::vector<std::string>{"--json"}));
    expect(static_cast<bool>(spec::suggest(tree(), tree(), "zzzzzz").empty()));
}};

UTest CliModel__ValidationWalksTheTreeItIsGiven{"CliModel.ValidationWalksTheTreeItIsGiven", tag{"area:cli"}, clause{"LUBAN-CLI-LEVELS"}, [] {
    const std::array<std::string_view, 3> ok{"new", "box", "--json"};
    expect(static_cast<bool>(spec::validate_in(tree(), tree(), ok, "tool")));
    const std::array<std::string_view, 1> missing{"enter"};
    auto r = spec::validate_in(tree(), tree(), missing, "tool");
    expect(fatal(!static_cast<bool>(r)));
    expect(eq(r.error().message, "missing argument for `tool enter`"));
    const std::array<std::string_view, 1> unknown{"nope"};
    expect(!static_cast<bool>(spec::validate_in(tree(), tree(), unknown, "tool")));
}};
