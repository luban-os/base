// What is asked of a file, and what became of it.
//
// One call gives every change to one file, so the file is written once and checked once. The
// operations are the ones xlings and libxpkg asked of patchelf, with the same results:
//
//   interpreter        --set-interpreter
//   rpath set          --set-rpath           (DT_RUNPATH; DT_RPATH with `force_rpath`)
//   rpath add          --add-rpath           (the directories not yet present, after the present ones)
//   rpath remove       --remove-rpath
//   rpath shrink       --shrink-rpath        (a directory stays when it holds a needed library; after
//                                            a set or an add when both are asked)
//   soname             --set-soname
//   add_needed         --add-needed          (before the present entries, in the order given)
//   remove_needed      --remove-needed
//   replace_needed     --replace-needed
//
// One difference from patchelf, on purpose: `force_rpath` leaves exactly one tag, DT_RPATH, whatever
// the file had; without it, exactly one, DT_RUNPATH. patchelf leaves a DT_RUNPATH it finds when
// DT_RPATH was forced, and the caller of `--force-rpath` asked for the other.
export module luban.okelf:edit;

import std;

export namespace luban::okelf {

struct RpathEdit {
    enum class Mode { set, add, remove, keep };
    Mode mode{Mode::set};      // `keep`: what the file has is the starting point of `shrink`
    std::string value;         // `set` and `add`: directories joined by ':'
    bool force_rpath{false};   // the tag written is DT_RPATH, which a dependency's own dependencies follow
    bool shrink{false};        // then keep only the directories that hold a needed library
};

struct Edits {
    std::optional<std::string> interpreter;
    std::optional<RpathEdit> rpath;
    std::optional<std::string> soname;
    std::vector<std::string> add_needed;
    std::vector<std::string> remove_needed;
    std::vector<std::pair<std::string, std::string>> replace_needed;

    [[nodiscard]] bool empty() const {
        return !interpreter && !rpath && !soname && add_needed.empty() && remove_needed.empty() && replace_needed.empty();
    }
};

// How the file changed: not at all (it already read as asked), in place (no segment moved or
// added), or with a segment added after its last one.
enum class Way { unchanged, in_place, new_segment };

struct Outcome {
    Way way{Way::unchanged};
};

}  // namespace luban::okelf
