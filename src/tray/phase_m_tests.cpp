// Phase M: configuration web server (auth, validation, persistence).
#include <httplib.h>
#include "config.h"
#include "webui.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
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

    web.stop();
    fs::remove_all(root);
    std::puts("PASS phase M");
    return 0;
}
