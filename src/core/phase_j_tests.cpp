// Phase J: layered configuration profiles.
#include "config.h"

#include <cstdio>
#include <filesystem>

#define REQUIRE(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main() {
    namespace fs = std::filesystem;
    using namespace wst;
    const fs::path dir = fs::temp_directory_path() / "wst_cfg_test";
    fs::remove_all(dir);
    std::string err;

    Profile g;
    g.ramKb = 1024; g.scale = 3; g.volume = 80;
    g.drives = std::vector<DriveMap>{{'C', "D:/atari/c", false}};
    REQUIRE(saveProfileFile(dir / "config.json", g, err));

    Profile game;
    game.ramKb = 512; game.floppyA = FloppySlot{"x.st", DiskMode::ReadOnly};
    REQUIRE(saveProfileFile(dir / "kinds" / "game.json", game, err));

    const fs::path prg = "C:/games/foo.st";
    Profile one;
    one.scale = 5; one.fullscreen = true;
    REQUIRE(saveProfileFile(dir / "programs" / (programKey(prg) + ".json"), one, err));

    REQUIRE(programKind("a.MSA") == "game" && programKind("a.prg") == "gem" && programKind("a.ttp") == "tos");
    const Profile r = resolveProfile(dir, prg);
    REQUIRE(*r.ramKb == 512);            // kind overrides global
    REQUIRE(*r.scale == 5);              // program overrides global
    REQUIRE(*r.volume == 80);            // global survives
    REQUIRE(*r.fullscreen);
    REQUIRE(r.floppyA && r.floppyA->mode == DiskMode::ReadOnly);
    REQUIRE(r.drives && r.drives->size() == 1 && (*r.drives)[0].path == "D:/atari/c");
    const Profile other = resolveProfile(dir, "C:/other/bar.prg");
    REQUIRE(*other.ramKb == 1024 && *other.scale == 3 && !other.fullscreen);

    // Round trip and robustness.
    Profile rt = profileFromJson(profileToJson(r), err);
    REQUIRE(err.empty() && *rt.ramKb == 512 && rt.drives->size() == 1);
    profileFromJson("{not json", err);
    REQUIRE(!err.empty());
    err.clear();
    const Profile clamp = profileFromJson(R"({"video":{"scale":99},"audio":{"volume":500},"storage":{"floppyA":"a.st"}})", err);
    REQUIRE(*clamp.scale == 8 && *clamp.volume == 100 && clamp.floppyA->mode == DiskMode::Overlay);
    fs::remove_all(dir);
    std::puts("PASS phase J");
    return 0;
}
