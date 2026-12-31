#include "scraper.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <thread>

namespace wst {
using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {
std::string enc(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += static_cast<char>(c);
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}
std::string str(const json& j) {
    if (j.is_string()) return j.get<std::string>();
    if (j.is_number_integer()) return std::to_string(j.get<long long>());
    return {};
}
std::string field(const json& o, const char* k) { return o.is_object() && o.contains(k) ? str(o[k]) : std::string(); }
std::string textOf(const json& o, const char* k) { return o.is_object() && o.contains(k) ? field(o[k], "text") : std::string(); }
unsigned num(const json& o, const char* k, unsigned d) {
    const std::string s = field(o, k);
    if (s.empty()) return d;
    try { return static_cast<unsigned>(std::stoul(s)); } catch (...) { return d; }
}
std::string pickText(const json& arr, const char* key, std::initializer_list<const char*> prefs) {
    if (!arr.is_array()) return {};
    for (const char* p : prefs)
        for (const auto& x : arr) if (x.is_object() && x.contains("text") && field(x, key) == p) return str(x["text"]);
    for (const auto& x : arr) if (x.is_object() && x.contains("text")) return str(x["text"]);
    return {};
}
std::string lower(std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }
json parseBody(const std::string& body) {
    std::size_t i = 0;
    while (i < body.size() && (static_cast<unsigned char>(body[i]) <= ' ' || static_cast<unsigned char>(body[i]) >= 0x80)) ++i;   // blanks and BOM
    return json::parse(body.begin() + static_cast<std::ptrdiff_t>(i), body.end(), nullptr, false);
}
const char* imageExt(const std::string& b) {
    if (b.size() > 8 && static_cast<unsigned char>(b[0]) == 0x89 && b.compare(1, 3, "PNG") == 0) return "png";
    if (b.size() > 4 && static_cast<unsigned char>(b[0]) == 0xFF && static_cast<unsigned char>(b[1]) == 0xD8) return "jpg";
    if (b.size() > 6 && b.compare(0, 3, "GIF") == 0) return "gif";
    return nullptr;
}
bool writeFile(const fs::path& p, const std::string& data) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    const fs::path tmp = p.string() + ".tmp";
    { std::ofstream o(tmp, std::ios::binary | std::ios::trunc); if (!o) return false; o.write(data.data(), static_cast<std::streamsize>(data.size())); if (!o) return false; }
    fs::rename(tmp, p, ec);
    return !ec;
}
std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss; ss << in.rdbuf();
    return ss.str();
}
std::string firstLine(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = a;
    while (b < s.size() && s[b] != '\n' && s[b] != '\r') ++b;
    std::string t = s.substr(a, std::min<std::size_t>(b - a, 120));
    while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
    return t;
}
}

std::string scrapeUrl(const ScrapeAccount& a, const std::string& endpoint, const std::vector<std::pair<std::string, std::string>>& params) {
    std::string u = "https://api.screenscraper.fr/api2/" + endpoint + "?devid=" + enc(a.devId) + "&devpassword=" + enc(a.devPassword) + "&softname=" + enc(a.softName) + "&output=json";
    if (!a.user.empty()) u += "&ssid=" + enc(a.user) + "&sspassword=" + enc(a.password);
    for (const auto& [k, v] : params) u += "&" + k + "=" + enc(v);
    return u;
}

bool scrapeParseInfo(const std::string& body, ScrapeInfo& out) {
    const json j = parseBody(body);
    if (!j.is_object() || !j.contains("response") || !j["response"].is_object() || !j["response"].contains("jeu")) return false;
    const json& g = j["response"]["jeu"];
    if (!g.is_object() || field(g, "id").empty()) return false;
    out = ScrapeInfo{};
    out.gameId = field(g, "id");
    if (g.contains("noms")) out.name = pickText(g["noms"], "region", {"us", "wor", "eu", "ss"});
    if (g.contains("synopsis")) out.synopsis = pickText(g["synopsis"], "langue", {"en"});
    out.publisher = textOf(g, "editeur"); out.developer = textOf(g, "developpeur"); out.players = textOf(g, "joueurs");
    if (g.contains("dates") && g["dates"].is_array()) {
        int best = 0;
        for (const auto& d : g["dates"]) { const std::string t = field(d, "text"); if (t.size() >= 4 && std::isdigit(static_cast<unsigned char>(t[0]))) { const int y = std::atoi(t.substr(0, 4).c_str()); if (y > 1900 && (!best || y < best)) best = y; } }
        if (best) out.year = std::to_string(best);
    }
    if (g.contains("genres") && g["genres"].is_array()) {
        int n = 0;
        for (const auto& ge : g["genres"]) {
            if (n >= 3 || !ge.is_object() || !ge.contains("noms")) continue;
            const std::string t = pickText(ge["noms"], "langue", {"en"});
            if (!t.empty() && out.genres.find(t) == std::string::npos) { out.genres += (out.genres.empty() ? "" : ", ") + t; ++n; }
        }
    }
    if (g.contains("medias") && g["medias"].is_array())
        for (const auto& m : g["medias"]) {
            if (!m.is_object()) continue;
            const std::string parent = field(m, "parent"), type = field(m, "type");
            if ((!parent.empty() && parent != "jeu") || (type != "box-2D" && type != "ss" && type != "sstitle")) continue;
            out.medias.push_back({type, field(m, "region"), field(m, "format")});
        }
    return true;
}

std::vector<ScrapeHit> scrapeParseSearch(const std::string& body) {
    std::vector<ScrapeHit> hits;
    const json j = parseBody(body);
    if (!j.is_object() || !j.contains("response") || !j["response"].is_object() || !j["response"].contains("jeux") || !j["response"]["jeux"].is_array()) return hits;
    for (const auto& g : j["response"]["jeux"]) {
        if (!g.is_object() || field(g, "id").empty() || !g.contains("noms")) continue;
        hits.push_back({field(g, "id"), pickText(g["noms"], "region", {"us", "wor", "eu", "ss"})});
    }
    return hits;
}

bool scrapeParseQuota(const std::string& body, ScrapeQuota& q) {
    const json j = parseBody(body);
    if (!j.is_object() || !j.contains("response") || !j["response"].is_object() || !j["response"].contains("ssuser")) return false;
    const json& u = j["response"]["ssuser"];
    if (!u.is_object()) return false;
    const unsigned maxd = num(u, "maxrequestsperday", 0);
    if (maxd == 0) return false;
    q.maxPerDay = maxd; q.maxKo = num(u, "maxrequestskoperday", q.maxKo); q.maxThreads = std::max(1u, num(u, "maxthreads", 1));
    q.used = std::max(q.used, num(u, "requeststoday", 0)); q.ko = std::max(q.ko, num(u, "requestskotoday", 0));
    return true;
}

std::string scrapeMediaParam(const ScrapeInfo& info, const std::string& type) {
    static const char* prefs[] = {"us", "wor", "eu", "uk", "ss", "jp"};
    const ScrapeMedia* best = nullptr; int bestRank = 99;
    for (const auto& m : info.medias) {
        if (m.type != type) continue;
        int rank = 50;
        for (int i = 0; i < 6; ++i) if (m.region == prefs[i]) rank = i;
        if (rank < bestRank) { best = &m; bestRank = rank; }
    }
    if (!best) return {};
    return best->region.empty() ? type : type + "(" + best->region + ")";
}

std::vector<std::string> scrapeQueries(const std::string& title) {
    std::vector<std::string> q;
    auto add = [&](std::string s) { if (s.size() >= 3 && std::find(q.begin(), q.end(), s) == q.end()) q.push_back(std::move(s)); };
    add(title);
    std::string nospace;
    for (char c : title) if (c != ' ') nospace += c;
    if (nospace != title && title.find(' ') != std::string::npos && std::count(title.begin(), title.end(), ' ') <= 2) add(nospace);   // "Night Breed" -> "NightBreed"
    for (const char* sep : {": ", " - "}) { const auto p = title.find(sep); if (p != std::string::npos) add(title.substr(0, p)); }
    if (q.size() > 3) q.resize(3);
    return q;
}

// key of the part of a name before a subtitle ("Xenon 2 : Megablast" -> xenon2)
static std::string baseKey(const std::string& name) {
    std::size_t cut = name.size();
    for (const char* sep : {":", " - "}) { const auto p = name.find(sep); if (p != std::string::npos && p > 0) cut = std::min(cut, p); }
    return libraryKey(name.substr(0, cut));
}

int scrapeBestHit(const std::string& title, const std::vector<ScrapeHit>& hits) {
    const std::string k = libraryKey(title);
    if (k.empty()) return -1;
    int best = -1; double bestScore = 0;
    for (std::size_t i = 0; i < hits.size(); ++i) {
        const std::string h = libraryKey(hits[i].name);
        if (h.empty()) continue;
        double score = 0;
        if (h == k) score = 1.0;
        else if (baseKey(hits[i].name) == k) score = 0.9;                                  // "Nightbreed : The Action Game" for "Night Breed"
        else if (h.find(k) == 0 || k.find(h) == 0) score = static_cast<double>(std::min(h.size(), k.size())) / static_cast<double>(std::max(h.size(), k.size()));
        if (score > bestScore) { bestScore = score; best = static_cast<int>(i); }
    }
    return bestScore >= 0.75 ? best : -1;
}

std::string scrapeServerDay(std::int64_t t) {
    const std::time_t x = static_cast<std::time_t>(t + 3600);        // ScreenScraper counts days in French time
    std::tm tm{};
    gmtime_s(&tm, &x);
    char b[16];
    std::strftime(b, sizeof b, "%Y-%m-%d", &tm);
    return b;
}

// ---------------------------------------------------------------------------------------------------------------------

Scraper::Scraper(ScrapeAccount account, fs::path dir, HttpGetFn http, std::function<std::int64_t()> now)
    : acct_(std::move(account)), dir_(std::move(dir)), http_(std::move(http)), now_(std::move(now)) { load(); }

std::int64_t Scraper::nowSec() const {
    if (now_) return now_();
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void Scraper::sleepFor(int ms) {
    if (opt_.sleepMs) { opt_.sleepMs(ms); return; }
    for (int t = 0; t < ms && !(cancel_ && cancel_->load()); t += 100) std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

void Scraper::load() {
    std::lock_guard<std::mutex> lk(m_);
    std::ifstream in(dir_ / "scrape.json");
    if (!in) return;
    const json j = json::parse(in, nullptr, false);
    if (!j.is_object()) return;
    if (j.contains("quota") && j["quota"].is_object()) {
        const json& q = j["quota"];
        q_.day = field(q, "day"); q_.used = num(q, "used", 0); q_.ko = num(q, "ko", 0); q_.maxPerDay = num(q, "max", 10000); q_.maxKo = num(q, "maxKo", 1000);
        q_.maxThreads = num(q, "threads", 1); q_.blockedDay = field(q, "blockedDay"); q_.blockedWhy = field(q, "blockedWhy");
    }
    if (j.contains("entries") && j["entries"].is_object())
        for (auto it = j["entries"].begin(); it != j["entries"].end(); ++it) { const std::string s = str(it.value()); if (s == "d" || s == "m") state_[it.key()] = s[0]; }
}

void Scraper::save() const {
    json j = json::object(), q = json::object(), e = json::object();
    {
        std::lock_guard<std::mutex> lk(m_);
        q = {{"day", q_.day}, {"used", q_.used}, {"ko", q_.ko}, {"max", q_.maxPerDay}, {"maxKo", q_.maxKo}, {"threads", q_.maxThreads}, {"blockedDay", q_.blockedDay}, {"blockedWhy", q_.blockedWhy}};
        for (const auto& [id, s] : state_) e[id] = std::string(1, s);
    }
    j["quota"] = q; j["entries"] = e;
    writeFile(dir_ / "scrape.json", j.dump(-1, ' ', false, json::error_handler_t::replace));
}

void Scraper::rollDay() {
    const std::string today = scrapeServerDay(nowSec());
    std::lock_guard<std::mutex> lk(m_);
    if (q_.day != today) { q_.day = today; q_.used = 0; q_.ko = 0; q_.blockedDay.clear(); q_.blockedWhy.clear(); }
}

bool Scraper::stopWith(ScrapeStop s, const std::string& msg) { stop_.stop = s; stop_.message = msg; return false; }

bool Scraper::call(const std::string& url, HttpResp& r) {
    int busy = 0, net = 0;
    for (;;) {
        if (cancel_ && cancel_->load()) return stopWith(ScrapeStop::Cancelled, "Cancelled.");
        {
            std::lock_guard<std::mutex> lk(m_);
            if (q_.blockedDay == q_.day && !q_.blockedDay.empty()) return stopWith(ScrapeStop::QuotaDay, q_.blockedWhy);
            if (q_.used >= static_cast<unsigned>(q_.maxPerDay * opt_.useFraction))
                return stopWith(ScrapeStop::Margin, "Stopped at " + std::to_string(static_cast<int>(opt_.useFraction * 100)) + " % of today's request quota (" + std::to_string(q_.used) + " of " + std::to_string(q_.maxPerDay) + ") to leave room for other programs. Resume tomorrow.");
            if (q_.ko >= static_cast<unsigned>(q_.maxKo * opt_.koFraction))
                return stopWith(ScrapeStop::Margin, "Stopped at " + std::to_string(static_cast<int>(opt_.koFraction * 100)) + " % of today's \"not found\" quota (" + std::to_string(q_.ko) + " of " + std::to_string(q_.maxKo) + "). Resume tomorrow.");
        }
        if (opt_.paceMs > 0) sleepFor(opt_.paceMs);
        if (cancel_ && cancel_->load()) return stopWith(ScrapeStop::Cancelled, "Cancelled.");
        r = http_(url);
        { std::lock_guard<std::mutex> lk(m_); ++q_.used; }
        const int s = r.status;
        auto block = [&](ScrapeStop why, const std::string& msg) {
            { std::lock_guard<std::mutex> lk(m_); q_.blockedDay = q_.day; q_.blockedWhy = msg; }
            save();
            return stopWith(why, msg);
        };
        if (s == 0 || s >= 500) { if (++net > 3) return stopWith(ScrapeStop::Network, r.error.empty() ? "ScreenScraper does not answer (server error " + std::to_string(s) + ")." : r.error); sleepFor(opt_.netWaitMs); continue; }
        if (s == 429) { if (++busy > 3) return stopWith(ScrapeStop::Busy, "ScreenScraper says there are too many requests at once. Try again in a few minutes."); sleepFor(opt_.busyWaitMs); continue; }
        if (s == 430) return block(ScrapeStop::QuotaDay, "The daily request quota of the account is used up. Resume tomorrow.");
        if (s == 431) return block(ScrapeStop::QuotaKo, "The daily \"not found\" quota of the account is used up. Resume tomorrow.");
        if (s == 401 || s == 423 || s == 426) return stopWith(ScrapeStop::Closed, "ScreenScraper's API is closed right now: " + firstLine(r.body));
        if (s == 403) return stopWith(ScrapeStop::Login, "ScreenScraper refused the login: " + firstLine(r.body));
        if (s == 404) { std::lock_guard<std::mutex> lk(m_); ++q_.ko; }
        return true;
    }
}

bool Scraper::info(const std::string& id, ScrapeInfo& out) const {
    const std::string t = readFile(dir_ / "media" / id / "info.json");
    const json j = json::parse(t, nullptr, false);
    if (!j.is_object()) return false;
    out = ScrapeInfo{};
    out.gameId = field(j, "id"); out.name = field(j, "name"); out.synopsis = field(j, "synopsis"); out.publisher = field(j, "publisher");
    out.developer = field(j, "developer"); out.players = field(j, "players"); out.year = field(j, "year"); out.genres = field(j, "genres");
    if (j.contains("medias") && j["medias"].is_array()) for (const auto& m : j["medias"]) out.medias.push_back({field(m, "type"), field(m, "region"), field(m, "format")});
    return !out.gameId.empty();
}

fs::path Scraper::mediaFile(const std::string& id, const std::string& kind) const {
    if (id.empty() || id.find_first_of("/\\.") != std::string::npos) return {};
    for (const char* ext : {"png", "jpg", "gif"}) {
        std::error_code ec;
        const fs::path p = dir_ / "media" / id / (kind + "." + ext);
        if (fs::exists(p, ec)) return p;
    }
    return {};
}

ScrapeSummary Scraper::summary() const {
    std::lock_guard<std::mutex> lk(m_);
    ScrapeSummary s; s.quota = q_;
    for (const auto& [id, c] : state_) (c == 'd' ? s.done : s.missing)++;
    return s;
}

bool Scraper::fetchMedia(const fs::path& d, const std::string& id, const ScrapeInfo& info) {
    struct W { const char* kind; const char* type; const char* maxw; };
    static const W wanted[] = {{"cover", "box-2D", "320"}, {"ss", "ss", nullptr}, {"title", "sstitle", nullptr}};
    for (const W& w : wanted) {
        std::error_code ec;
        if (!mediaFile(id, w.kind).empty() || fs::exists(d / (std::string(w.kind) + ".none"), ec)) continue;          // already there / known to be missing
        const std::string param = scrapeMediaParam(info, w.type);
        if (param.empty()) { writeFile(d / (std::string(w.kind) + ".none"), ""); continue; }
        std::vector<std::pair<std::string, std::string>> p = {{"systemeid", "42"}, {"jeuid", info.gameId}, {"media", param}};
        if (w.maxw) p.push_back({"maxwidth", w.maxw});
        HttpResp r;
        if (!call(scrapeUrl(acct_, "mediaJeu.php", p), r)) return false;
        const char* ext = r.status == 200 ? imageExt(r.body) : nullptr;
        if (ext) writeFile(d / (std::string(w.kind) + "." + ext), r.body);
        else writeFile(d / (std::string(w.kind) + ".none"), "");
    }
    return true;
}

Scraper::Outcome Scraper::scrapeEntry(const LibEntry& e) {
    const std::string mid = libraryMediaId(e.title);
    const fs::path d = dir_ / "media" / mid;
    ScrapeInfo info;
    if (!this->info(mid, info)) {                                                            // not looked up yet (or interrupted before the answer was saved)
        bool found = false;
        std::string file = e.files.empty() ? std::string() : e.files[0];
        std::string name;
        if (const auto bar = file.find('|'); bar == std::string::npos) name = fs::u8path(file).filename().string();
        else {                                                                                    // "archive.zip|..." is named by the archive; a game inside a disk image has no file name of its own
            std::string l = file.substr(0, bar);
            for (auto& ch : l) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (l.size() > 4 && l.compare(l.size() - 4, 4, ".zip") == 0) name = fs::u8path(file.substr(0, bar)).filename().string();
        }
        HttpResp r;
        if (!name.empty()) {
            if (!call(scrapeUrl(acct_, "jeuInfos.php", {{"systemeid", "42"}, {"romnom", name}}), r)) return Outcome::Stopped;
            if (r.status == 200 && scrapeParseInfo(r.body, info)) { found = true; std::lock_guard<std::mutex> lk(m_); scrapeParseQuota(r.body, q_); }
        }
        std::vector<std::pair<std::string, std::string>> queries;                                 // (what to search, the name a result must match)
        for (const std::string& q : scrapeQueries(e.title)) queries.push_back({q, e.title});
        for (const std::string& alt : e.alts) { if (queries.size() >= 5) break; queries.push_back({alt, alt}); }
        for (const auto& [q, label] : queries) {
            if (found) break;
            if (!call(scrapeUrl(acct_, "jeuRecherche.php", {{"systemeid", "42"}, {"recherche", q}}), r)) return Outcome::Stopped;
            if (r.status != 200) continue;
            const auto hits = scrapeParseSearch(r.body);
            const int best = scrapeBestHit(label, hits);
            if (best < 0) continue;
            if (!call(scrapeUrl(acct_, "jeuInfos.php", {{"systemeid", "42"}, {"gameid", hits[best].id}}), r)) return Outcome::Stopped;
            if (r.status == 200 && scrapeParseInfo(r.body, info)) { found = true; std::lock_guard<std::mutex> lk(m_); scrapeParseQuota(r.body, q_); }
        }
        if (!found) return Outcome::Missing;
        json j = {{"id", info.gameId}, {"name", info.name}, {"synopsis", info.synopsis}, {"publisher", info.publisher}, {"developer", info.developer},
                  {"players", info.players}, {"year", info.year}, {"genres", info.genres}, {"medias", json::array()}};
        for (const auto& m : info.medias) j["medias"].push_back({{"type", m.type}, {"region", m.region}, {"format", m.format}});
        writeFile(d / "info.json", j.dump(1, ' ', false, json::error_handler_t::replace));
    }
    return fetchMedia(d, mid, info) ? Outcome::Found : Outcome::Stopped;
}

ScrapeResult Scraper::run(const std::vector<LibEntry>& entries, const ScrapeOptions& opt, ScrapeProgress* prog, const std::atomic<bool>* cancel) {
    opt_ = opt; cancel_ = cancel; stop_ = ScrapeResult{};
    rollDay();
    std::vector<const LibEntry*> todo;
    {
        std::lock_guard<std::mutex> lk(m_);
        for (const auto& e : entries) { const auto it = state_.find(libraryMediaId(e.title)); if (it == state_.end() || (it->second == 'm' && opt.retryMissing)) todo.push_back(&e); }
    }
    const ScrapeSummary s0 = summary();
    if (prog) { prog->total = static_cast<unsigned>(entries.size()); prog->done = static_cast<unsigned>(entries.size() - todo.size()); prog->found = s0.done; prog->missing = s0.missing; prog->running = true; }
    auto last = std::chrono::steady_clock::now();
    for (const LibEntry* e : todo) {
        const Outcome o = scrapeEntry(*e);
        if (o == Outcome::Stopped) break;
        { std::lock_guard<std::mutex> lk(m_); state_[libraryMediaId(e->title)] = o == Outcome::Found ? 'd' : 'm'; }
        if (prog) { ++prog->done; (o == Outcome::Found ? prog->found : prog->missing)++; }
        const auto now = std::chrono::steady_clock::now();
        if (now - last > std::chrono::seconds(2)) { save(); last = now; }
    }
    save();
    if (prog) prog->running = false;
    return stop_;
}

unsigned Scraper::migrateLegacy(const std::vector<LibEntry>& entries, const std::vector<std::string>& categoryNames) {
    // Before, a title's art lived in a folder named after category + title. After a category was renamed those folders were orphaned.
    // Candidate old names: the current names, their word prefixes and their words ("Games PPERA" <- "Games").
    std::vector<std::string> names;
    auto addName = [&](const std::string& n) { if (!n.empty() && std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n); };
    for (const auto& c : categoryNames) {
        addName(c);
        for (std::size_t p = c.find(' '); p != std::string::npos; p = c.find(' ', p + 1)) { addName(c.substr(0, p)); }
        for (std::size_t a = 0; a < c.size();) { const auto b = std::min(c.find(' ', a), c.size()); addName(c.substr(a, b - a)); a = b + 1; }
    }
    unsigned moved = 0;
    std::error_code ec;
    const fs::path media = dir_ / "media";
    if (!fs::is_directory(media, ec)) return 0;
    for (const auto& e : entries) {
        const std::string now = libraryMediaId(e.title);
        for (const std::string& n : names) {
            const std::string old = libraryEntryId(n, e.title);
            if (old == now) continue;
            const fs::path from = media / old, to = media / now;
            const bool hasDir = fs::is_directory(from, ec);
            std::lock_guard<std::mutex> lk(m_);
            const auto st = state_.find(old);
            if (!hasDir && st == state_.end()) continue;
            if (hasDir && !fs::exists(to, ec)) { fs::rename(from, to, ec); if (!ec) ++moved; }
            else if (hasDir) fs::remove_all(from, ec);                       // the art is already there under the new name
            if (st != state_.end()) { if (!state_.count(now)) state_[now] = st->second; state_.erase(old); }
            break;
        }
    }
    if (moved) save();
    return moved;
}

ScrapeCleanup Scraper::cleanup(const std::vector<LibEntry>& entries) {
    ScrapeCleanup out;
    std::set<std::string> keep;
    for (const auto& e : entries) keep.insert(libraryMediaId(e.title));
    std::error_code ec;
    const fs::path media = dir_ / "media";
    if (fs::is_directory(media, ec))
        for (const auto& d : fs::directory_iterator(media, ec)) {
            if (!d.is_directory(ec) || keep.count(d.path().filename().string())) continue;
            for (const auto& f : fs::recursive_directory_iterator(d.path(), ec)) if (f.is_regular_file(ec)) out.bytes += f.file_size(ec);
            fs::remove_all(d.path(), ec);
            ++out.folders;
        }
    std::lock_guard<std::mutex> lk(m_);
    for (auto it = state_.begin(); it != state_.end();) { if (!keep.count(it->first)) { it = state_.erase(it); ++out.state; } else ++it; }
    return out;
}

unsigned Scraper::pending(const std::vector<LibEntry>& entries) const {
    std::set<std::string> seen;
    unsigned n = 0;
    std::lock_guard<std::mutex> lk(m_);
    for (const auto& e : entries) { const std::string id = libraryMediaId(e.title); if (seen.insert(id).second && !state_.count(id)) ++n; }
    return n;
}

ScrapeResult Scraper::testAccount() {
    opt_ = ScrapeOptions{}; opt_.paceMs = 0; cancel_ = nullptr; stop_ = ScrapeResult{};
    rollDay();
    HttpResp r;
    if (!call(scrapeUrl(acct_, "ssuserInfos.php", {}), r)) return stop_;
    if (r.status != 200 || ![&] { std::lock_guard<std::mutex> lk(m_); return scrapeParseQuota(r.body, q_); }()) return {ScrapeStop::Login, "The account was not accepted: " + firstLine(r.body)};
    save();
    return {};
}

}
