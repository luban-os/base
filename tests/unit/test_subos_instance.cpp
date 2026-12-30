// An instance's owner file carries a schema (opensubos §2): xlings and Luban, released apart, both
// read and write it; a reader refuses a newer schema and names itself as the program to upgrade.
import luban.testkit;
import std;
import nlohmann.json;
import luban.subos.home_view;
import luban.subos.instance;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace instance = luban::subos::instance;

UTest SubosInstance__TheOwnerFileCarriesASchemaANewerOneIsRefused{"SubosInstance.TheOwnerFileCarriesASchemaANewerOneIsRefused", tag{"area:subos"}, clause{"INSTANCE-SCHEMA"}, [] {
    auto home = tk::Home::isolated("instance-schema");
    const luban::subos::HomeView owner{home.dir()};

    // Absent: the empty object. Written: the fields and this schema.
    auto none = instance::read(owner, "box", "xlings", "xlings self update");
    expect(fatal(static_cast<bool>(none)));
    expect(static_cast<bool>(none->empty()));
    expect(fatal(static_cast<bool>(instance::write(owner, "box", {{"presenter", "demo"}}))));
    auto made = instance::read(owner, "box", "xlings", "xlings self update");
    expect(fatal(static_cast<bool>(made)));
    expect(eq(made->value("presenter", ""), "demo"));
    expect(eq(made->value("schema", 0), instance::kSchema));

    // A file without a schema is the first format.
    tk::write_file(owner.instance_file("old"), R"({"kind":"rootfs"})");
    expect(static_cast<bool>(instance::read(owner, "old", "luban", "luban self update")));

    // A newer one is refused, naming the reader and how to bring it forward.
    tk::write_file(owner.instance_file("new"), std::format(R"({{"schema":{},"kind":"rootfs"}})", instance::kSchema + 1));
    auto newer = instance::read(owner, "new", "xlings", "xlings self update");
    expect(fatal(!static_cast<bool>(newer)));
    expect(ne(newer.error().find("newer than this xlings reads"), std::string::npos)) << newer.error();
    expect(ne(newer.error().find("xlings self update"), std::string::npos)) << newer.error();

    // Who enters it: the content's side unless the owner says it does, and nothing in between.
    expect(instance::entered_by(*none) == instance::Enters::Content);
    expect(instance::entered_by({{"kind", "rootfs"}, {"owner", "luban"}}) == instance::Enters::Content) << "an owner alone says nothing of it";
    expect(instance::entered_by({{"kind", "rootfs"}, {"enters", "owner"}}) == instance::Enters::Owner);
    for (const nlohmann::json& odd : {nlohmann::json("xlings"), nlohmann::json(true), nlohmann::json(nullptr)})
        expect(!instance::entered_by({{"enters", odd}}).has_value()) << odd.dump();

    // Could not read is never empty.
    tk::write_file(owner.instance_file("broken"), "{not json");
    expect(!static_cast<bool>(instance::read(owner, "broken", "xlings", "xlings self update")));
}};
