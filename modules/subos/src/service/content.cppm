// The one port of the SubOS service to the package manager (opensubos §6.1, interface A; design
// 2026-12-14 D93): what a verb needs the content's owner to do. xlings implements it in process;
// Luban implements it through interface A. A verb never imports the package manager, and the
// package manager never imports the verbs. An operation is added with the first verb that needs it.
export module luban.subos.service.content;

import std;

export namespace luban::subos::service {

namespace fs = std::filesystem;

// A scope the service acts on: an instance directory of a home.
struct Scope {
    fs::path home;
    std::string name;
    fs::path dir;   // <home>/subos/<name>
};

// What a scope's packages are restored from: a content generation of the scope, or the record that
// a root generation kept of the packages it was presented from.
struct RestoreFrom {
    enum class Source { Content, Record };
    Source source{Source::Content};
    int generation{0};
};

class ContentPort {
public:
    virtual ~ContentPort() = default;

    // The scope's packages and versions as `from` recorded them. The scope's presentation is the
    // service's, not part of this.
    virtual std::expected<void, std::string> restore(const Scope& scope, const RestoreFrom& from) = 0;
};

// The scope of the instance `name` of `home`.
Scope scope_of(const fs::path& home, std::string_view name);

}  // namespace luban::subos::service

namespace luban::subos::service {

Scope scope_of(const fs::path& home, std::string_view name) {
    Scope s;
    s.home = home;
    s.name = std::string(name);
    s.dir = home / "subos" / s.name;
    return s;
}

}  // namespace luban::subos::service
