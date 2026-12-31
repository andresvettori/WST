// Phase M: configuration web server (auth, validation, persistence).
#include <sstream>
#include <httplib.h>
#include "config.h"
#include "webui.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>
#include <chrono>
#include <nlohmann/json.hpp>

#define REQUIRE(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "wst_web_test";
    fs::remove_all(root); fs::create_directories(root / "ui");
    { std::ofstream(root / "ui" / "index.html") << "<html>WST UI</html>"; }
    wst::WebUi web(root / "ui", root / "cfg");
    std::string err;
    REQUIRE(web.start(err));
    httplib::Client c("127.0.0.1", web.port());
    const httplib::Headers tok = {{"X-WST-Token", web.token()}};

    // Auth: token required everywhere, wrong host / foreign origin refused.
    REQUIRE(c.Get("/")->status == 403);
    REQUIRE(c.Get("/api/profile?scope=global")->status == 403);
    REQUIRE(c.Get("/api/profile?scope=global", httplib::Headers{{"X-WST-Token", "nope"}})->status == 403);
    auto page = c.Get("/?t=" + web.token());
    REQUIRE(page && page->status == 200 && page->body.find("WST UI") != std::string::npos);
    REQUIRE(c.Get("/api/profile?scope=global", httplib::Headers{{"X-WST-Token", web.token()}, {"Host", "evil.example"}})->status == 403);
    REQUIRE(c.Get("/api/profile?scope=global", httplib::Headers{{"X-WST-Token", web.token()}, {"Origin", "http://evil.example"}})->status == 403);
    REQUIRE(!page->has_header("Access-Control-Allow-Origin"));

    // Read empty, validate, save, reload.
    auto r = c.Get("/api/profile?scope=global", tok);
    REQUIRE(r && r->status == 200 && nlohmann::json::parse(r->body)["profile"].empty());
    REQUIRE(c.Put("/api/profile?scope=global", tok, "{broken", "application/json")->status == 400);
    REQUIRE(c.Get("/api/profile?scope=bogus", tok)->status == 400);
    const char* body = R"({"machine":{"ramKb":2048},"video":{"scale":4},"storage":{"floppyA":{"path":"g.st","mode":"direct"},"drives":[{"letter":"d","path":"C:/x","mode":"overlay"}]}})";
    REQUIRE(c.Put("/api/profile?scope=global", tok, body, "application/json")->status == 200);
    auto j = nlohmann::json::parse(c.Get("/api/profile?scope=global", tok)->body)["profile"];
    REQUIRE(j["machine"]["ramKb"] == 2048 && j["storage"]["drives"][0]["letter"] == "D" && j["storage"]["floppyA"]["mode"] == "direct");
    REQUIRE(j["storage"]["drives"][0]["mode"] == "overlay");
    REQUIRE(fs::exists(root / "cfg" / "config.json"));

    // Program scope: own file plus resolved view merging the global layer.
    REQUIRE(c.Put("/api/profile?scope=program&path=C%3A%5Cgames%5Cfoo.st", tok, R"({"video":{"scale":6}})", "application/json")->status == 200);
    auto pr = nlohmann::json::parse(c.Get("/api/profile?scope=program&path=C%3A%5Cgames%5Cfoo.st", tok)->body);
    REQUIRE(pr["profile"]["video"]["scale"] == 6 && pr["resolved"]["machine"]["ramKb"] == 2048);
    // Kind scope; an empty floppy object must not create a bogus floppyA.
    REQUIRE(c.Put("/api/profile?scope=game", tok, R"({"storage":{"floppyA":{}}})", "application/json")->status == 200);
    REQUIRE(nlohmann::json::parse(c.Get("/api/profile?scope=game", tok)->body)["profile"].empty());

    auto inst = c.Get("/api/instances", tok);
    REQUIRE(inst && inst->status == 200 && nlohmann::json::parse(inst->body).is_array());
    REQUIRE(c.Post("/api/instances/999999/close", tok, "", "text/plain")->status == 502);

    // Overlay discard: info counts the saved files, discard removes them (409 if a real instance happens to be running).
    {
        const fs::path drive = root / "gamefolder";
        const fs::path ov = wst::overlayDir(root / "cfg", drive, 'D');
        fs::create_directories(ov / "SAVES"); { std::ofstream(ov / "SAVES" / "A.DAT") << "12345"; }


        const std::string qp = httplib::detail::params_to_query_str(httplib::Params{{"path", drive.string()}, {"letter", "D"}});
        const std::string q = "/api/overlay?" + qp;
        auto info = nlohmann::json::parse(c.Get(q, tok)->body);
        REQUIRE(info["files"] == 1 && info["bytes"] == 5);
        REQUIRE(c.Get("/api/overlay?path=x", httplib::Headers{})->status == 403);
        auto d = c.Post("/api/overlay/discard?" + qp, tok, "", "text/plain");
        REQUIRE(d && (d->status == 200 || d->status == 409));
        if (d->status == 200) REQUIRE(!fs::exists(ov));
    }

    // Named profiles: names, templates, save with relative paths, duplicate, info. (Delete moves to the Recycle Bin: checked by hand.)
    {
        using J = nlohmann::json;
        REQUIRE(c.Get("/api/profiles")->status == 403);
        for (const char* bad : {"..", "a%2Fb", "CON", "x.", "%20lead", "a%3Fb", "nul.txt"})
            REQUIRE(c.Post(std::string("/api/profiles"), tok, std::string("{\"name\":\"") + (std::string(bad).find('%') == std::string::npos ? bad : (std::string(bad) == "a%2Fb" ? "a/b" : std::string(bad) == "%20lead" ? " lead" : "a?b")) + "\"}", "application/json")->status == 400);
        REQUIRE(c.Post("/api/profiles", tok, R"({"name":"Box","template":"nope"})", "application/json")->status == 400);
        REQUIRE(c.Post("/api/profiles", tok, R"({"name":"My TT","template":"tt030-freemint"})", "application/json")->status == 200);
        REQUIRE(fs::exists(root / "cfg" / "profiles" / "My TT" / "profile.json"));
        REQUIRE(c.Post("/api/profiles", tok, R"({"name":"my tt","template":"st"})", "application/json")->status == 409);   // same name, other case
        auto it = J::parse(c.Get("/api/profiles/item?name=My%20TT", tok)->body);
        REQUIRE(it["profile"]["machine"]["cpu"] == "68030mmu" && it["profile"]["network"]["mode"] == "nfeth" && it["profile"]["input"]["joystick"] == false);
        // Saving turns paths inside the profile folder into relative ones and keeps outside ones absolute.
        const fs::path folder = root / "cfg" / "profiles" / "My TT";
        const std::string inside = (folder / "disk.img").generic_string(), outside = (root / "elsewhere.img").generic_string();
        J upd = it["profile"];
        upd["storage"]["hardDisks"] = J::array({J{{"bus", "acsi"}, {"unit", 0}, {"path", inside}, {"mode", "overlay"}}, J{{"bus", "acsi"}, {"unit", 1}, {"path", outside}, {"mode", "readonly"}}});
        REQUIRE(c.Put("/api/profiles/item?name=My%20TT", tok, upd.dump(), "application/json")->status == 200);
        auto back = J::parse(c.Get("/api/profiles/item?name=My%20TT", tok)->body)["profile"]["storage"]["hardDisks"];
        REQUIRE(back[0]["path"] == "disk.img" && back[1]["path"] == outside && back[1]["mode"] == "readonly");
        REQUIRE(c.Put("/api/profiles/item?name=My%20TT", tok, "{broken", "application/json")->status == 400);
        REQUIRE(c.Put("/api/profiles/item?name=Nope", tok, "{}", "application/json")->status == 404);
        // Duplicate: the copy points at the same images by absolute path and has no overlays of its own.
        REQUIRE(c.Post("/api/profiles", tok, R"({"name":"Copy","from":"My TT"})", "application/json")->status == 200);
        auto cp = J::parse(c.Get("/api/profiles/item?name=Copy", tok)->body)["profile"];
        REQUIRE(fs::path(cp["storage"]["hardDisks"][0]["path"].get<std::string>()).lexically_normal() == fs::path(inside).lexically_normal() && cp["machine"]["ttRamKb"] == 65536);
        REQUIRE(c.Post("/api/profiles", tok, R"({"name":"Ghost","from":"Missing"})", "application/json")->status == 404);
        auto list = J::parse(c.Get("/api/profiles", tok)->body);
        REQUIRE(list.size() == 2 && list[0]["running"] == false);
        { std::ofstream(folder / "big.bin") << "x"; }
        auto inf = J::parse(c.Get("/api/profiles/info?name=My%20TT", tok)->body);
        REQUIRE(inf["files"] == 2 && inf["bytes"].get<int>() > 0 && inf["big"].empty());
        REQUIRE(c.Get("/api/profiles/info?name=Missing", tok)->status == 404);
        REQUIRE(c.Post("/api/profiles/delete?name=Missing", tok, "", "text/plain")->status == 404);
        REQUIRE(c.Post("/api/profiles/start?name=Missing", tok, "", "text/plain")->status == 404);
        REQUIRE(c.Post("/api/profiles/delete?name=..", tok, "", "text/plain")->status == 400);
        if (std::getenv("WST_TEST_RECYCLE")) {   // real Recycle Bin move of the duplicate (leaves one tiny item in the bin)
            auto d1 = c.Post("/api/profiles/delete?name=Copy", tok, "", "text/plain");
            REQUIRE(d1 && d1->status == 200 && !fs::exists(root / "cfg" / "profiles" / "Copy"));
            REQUIRE(J::parse(c.Get("/api/profiles", tok)->body).size() == 1);
            std::puts("recycle ok");
        }
    }

    // MIDI devices list and the midi profile keys.
    {
        using J = nlohmann::json;
        REQUIRE(c.Get("/api/midi")->status == 403);
        auto md = J::parse(c.Get("/api/midi", tok)->body);
        REQUIRE(md["out"].is_array() && md["in"].is_array());
        REQUIRE(c.Put("/api/profile?scope=global", tok, R"({"midi":{"out":"GS Wavetable","in":"none"}})", "application/json")->status == 200);
        auto mj = J::parse(c.Get("/api/profile?scope=global", tok)->body)["profile"];
        REQUIRE(mj["midi"]["out"] == "GS Wavetable" && mj["midi"]["in"] == "none");
    }

    // Disk image editor: create, add (file and folder with long names), list, extract, rename, delete, overlay guard.
    {
        using J = nlohmann::json;
        const std::string img = (root / "t.st").string();
        const std::string enc = httplib::detail::params_to_query_str(httplib::Params{{"path", img}, {"part", "0"}});
        REQUIRE(c.Get("/api/disk/info?" + enc)->status == 403);
        REQUIRE(c.Post("/api/disk/new", tok, J{{"kind", "floppy"}, {"path", img}, {"kb", 720}, {"label", "WEBTEST"}}.dump(), "application/json")->status == 200);
        REQUIRE(c.Post("/api/disk/new", tok, J{{"kind", "floppy"}, {"path", img}, {"kb", 720}}.dump(), "application/json")->status == 400);   // exists
        REQUIRE(c.Post("/api/disk/new", tok, J{{"kind", "floppy"}, {"path", img}, {"kb", 123}, {"overwrite", true}}.dump(), "application/json")->status == 400);
        auto inf = J::parse(c.Get("/api/disk/info?" + enc, tok)->body);
        REQUIRE(inf["partitions"].size() == 1 && inf["partitions"][0]["usable"] == true && inf["partitions"][0]["label"] == "WEBTEST");
        auto ls0 = J::parse(c.Get("/api/disk/ls?" + enc, tok)->body);
        REQUIRE(ls0["entries"].empty() && ls0["bits"] == 12);
        const fs::path src = root / "src";
        fs::create_directories(src / "Sub Folder"); { std::ofstream(src / "Sub Folder" / "readme file.txt") << "hello"; std::ofstream(src / "game.prg") << "PRG"; }
        auto put = c.Post("/api/disk/put", tok, J{{"path", img}, {"part", 0}, {"dir", ""}, {"host", src.string()}}.dump(), "application/json");
        REQUIRE(put);
        if (put->status == 409) std::puts("disk editor: writes refused (an emulator is running), write checks skipped");
        else {
            REQUIRE(put->status == 200);
            auto rep = J::parse(put->body);
            REQUIRE(rep["files"] == 2 && rep["folders"] == 2 && rep["renamed"].size() >= 2);
            auto root1 = J::parse(c.Get("/api/disk/ls?" + enc, tok)->body)["entries"];
            REQUIRE(root1.size() == 1 && root1[0]["name"] == "SRC" && root1[0]["dir"] == true);
            auto sub = J::parse(c.Get("/api/disk/ls?" + enc + "&dir=SRC", tok)->body)["entries"];
            REQUIRE(sub.size() == 2);
            // Same files again without the replace flag are reported, not overwritten.
            auto again = J::parse(c.Post("/api/disk/put", tok, J{{"path", img}, {"part", 0}, {"dir", ""}, {"host", src.string()}}.dump(), "application/json")->body);
            REQUIRE(again["conflicts"].size() == 2 && again["files"] == 0);
            const fs::path out = root / "out";
            fs::create_directories(out);
            auto got = J::parse(c.Post("/api/disk/get", tok, J{{"path", img}, {"part", 0}, {"targets", J::array({"SRC"})}, {"dest", out.string()}}.dump(), "application/json")->body);
            REQUIRE(got["files"] == 2);
            std::string txt; { std::ifstream f(out / "SRC" / "SUBFOL~1" / "README~1.TXT"); std::getline(f, txt); }
            REQUIRE(txt == "hello");
            REQUIRE(c.Post("/api/disk/edit", tok, J{{"path", img}, {"part", 0}, {"op", "mkdir"}, {"dir", ""}, {"name", "NEW"}}.dump(), "application/json")->status == 200);
            REQUIRE(c.Post("/api/disk/edit", tok, J{{"path", img}, {"part", 0}, {"op", "rename"}, {"target", "NEW"}, {"name", "OLD"}}.dump(), "application/json")->status == 200);
            REQUIRE(c.Post("/api/disk/edit", tok, J{{"path", img}, {"part", 0}, {"op", "rm"}, {"targets", J::array({"SRC", "OLD"})}}.dump(), "application/json")->status == 200);
            REQUIRE(J::parse(c.Get("/api/disk/ls?" + enc, tok)->body)["entries"].empty());
            // An image with a saved overlay is read-only for the editor.
            { std::error_code ec; fs::create_directories(root / "cfg" / "overlays", ec); std::ofstream(root / "cfg" / "overlays" / (wst::programKey(fs::path(img)) + "-acsi0.hdo")) << "x"; }
            auto blocked = c.Post("/api/disk/edit", tok, J{{"path", img}, {"part", 0}, {"op", "mkdir"}, {"dir", ""}, {"name", "NO"}}.dump(), "application/json");
            REQUIRE(blocked && blocked->status == 409);
            REQUIRE(c.Get("/api/disk/ls?" + enc, tok)->status == 200);
        }
    }

    // ---- game library: categories, scan, entries, launch checks ----
    {
        using J = nlohmann::json;
        const fs::path games = root / "libgames";
        fs::create_directories(games / "sub");
        std::ofstream(games / "Alpha (1990)(X)(Disk 1 of 2).st") << "x";
        std::ofstream(games / "Alpha (1990)(X)(Disk 2 of 2).st") << "x";
        std::ofstream(games / "sub" / "Beta_Game.msa") << "x";
        auto lib0 = J::parse(c.Get("/api/library", tok)->body);
        REQUIRE(lib0["categories"].empty() && lib0["entries"].empty());
        REQUIRE(c.Put("/api/library/categories", tok, J::array({J{{"name", ""}}}).dump(), "application/json")->status == 400);
        REQUIRE(c.Put("/api/library/categories", tok, J::array({J{{"name", "A"}}, J{{"name", "A"}}}).dump(), "application/json")->status == 400);
        REQUIRE(c.Put("/api/library/categories", tok, J::array({J{{"name", "Games"}, {"folders", J::array({games.string()})}}}).dump(), "application/json")->status == 200);
        REQUIRE(c.Post("/api/library/scan", tok, "", "application/json")->status == 200);
        for (int i = 0; i < 100; ++i) { if (!J::parse(c.Get("/api/library/status", tok)->body)["scanning"].get<bool>()) break; std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
        auto lib1 = J::parse(c.Get("/api/library", tok)->body);
        REQUIRE(lib1["complete"].get<bool>());
        REQUIRE(c.Post("/api/library/cancel", tok, "", "application/json")->status == 200);
        REQUIRE(lib1["entries"].size() == 2 && lib1["categories"].size() == 1);
        std::string alpha;
        for (const auto& e : lib1["entries"]) if (e["t"] == "Alpha") alpha = e["id"];
        REQUIRE(!alpha.empty());
        auto det = J::parse(c.Get("/api/library/entry?id=" + alpha, tok)->body);
        REQUIRE(det["files"].size() == 2 && det["category"] == "Games");
        REQUIRE(c.Get("/api/library/entry?id=nope", tok)->status == 404);
        REQUIRE(c.Post("/api/library/launch", tok, J{{"id", "nope"}}.dump(), "application/json")->status == 404);
        REQUIRE(c.Get("/api/library")->status == 403);
        REQUIRE(fs::exists(root / "cfg" / "library" / "library.json"));
        // renaming a category (the editor sends "orig") keeps its titles instead of dropping them
        REQUIRE(c.Put("/api/library/categories", tok, J::array({J{{"name", "Games PPERA"}, {"orig", "Games"}, {"folders", J::array({games.string()})}}}).dump(), "application/json")->status == 200);
        {
            auto lib2 = J::parse(c.Get("/api/library", tok)->body);
            REQUIRE(lib2["entries"].size() == 2 && lib2["entries"][0]["c"] == "Games PPERA" && lib2["entries"][0]["id"] != lib1["entries"][0]["id"]);
        }
        REQUIRE(c.Post("/api/scraper/cleanup", tok, "", "application/json")->status == 200);
        // dropping the category removes its entries
        REQUIRE(c.Put("/api/library/categories", tok, "[]", "application/json")->status == 200);
        REQUIRE(J::parse(c.Get("/api/library", tok)->body)["entries"].empty());
    }

    {   // ScreenScraper account: stored with the password protected, never echoed back; media and auth checks (no network is used)
        using J = nlohmann::json;
        const std::string secret = "Tr0ub4dor&3-unlikely";
        REQUIRE(c.Get("/api/scraper")->status == 403);
        REQUIRE(c.Put("/api/scraper/account", tok, J{{"user", "someone"}, {"password", secret}}.dump(), "application/json")->status == 200);
        auto st = J::parse(c.Get("/api/scraper", tok)->body);
        REQUIRE(st["user"] == "someone" && st["hasPassword"].get<bool>() && !st["running"].get<bool>());
        REQUIRE(c.Get("/api/scraper", tok)->body.find(secret) == std::string::npos);
        std::stringstream sbuf;
        { std::ifstream sf(root / "cfg" / "library" / "scraper.json"); sbuf << sf.rdbuf(); }          // closed again: Windows cannot delete an open file
        REQUIRE(!sbuf.str().empty() && sbuf.str().find(secret) == std::string::npos);                 // only the DPAPI blob is on disk
        REQUIRE(c.Put("/api/scraper/account", tok, J{{"user", "someone"}}.dump(), "application/json")->status == 200);   // empty password keeps the stored one
        REQUIRE(J::parse(c.Get("/api/scraper", tok)->body)["hasPassword"].get<bool>());
        REQUIRE(c.Get("/api/library/media?id=nope&k=cover", tok)->status == 404);
        REQUIRE(c.Get("/api/library/media?id=..&k=bogus", tok)->status == 400);
        REQUIRE(c.Post("/api/scraper/cancel", tok, "", "application/json")->status == 200);
        REQUIRE(c.Put("/api/scraper/account", tok, J{{"user", ""}}.dump(), "application/json")->status == 200);
        REQUIRE(J::parse(c.Get("/api/scraper", tok)->body)["user"].get<std::string>().empty());
    }

    web.stop();
    fs::remove_all(root);
    std::puts("PASS phase M");
    return 0;
}
