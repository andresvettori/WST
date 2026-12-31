#pragma once
// ScreenScraper client logic for the game library: cover art, description and screenshots of the titles in the library.
// Everything here is independent of the HTTP stack (the caller supplies `HttpGetFn`) so it can be tested with canned
// responses. Rules this module keeps: one request at a time, a pause between requests, a safety margin under the daily
// request and "not found" quotas, no retry of titles already looked up, everything saved locally, cancellable, resumable.
// URLs carry the developer and user credentials: they are never logged, stored or put in an error message.
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "library.h"

namespace wst {

struct HttpResp { int status = 0; std::string body; std::string error; };      // status 0 = no answer (network)
using HttpGetFn = std::function<HttpResp(const std::string& url)>;

struct ScrapeAccount {
    std::string devId, devPassword, softName = "WST";   // identify the program (built in)
    std::string user, password;                         // the person's own ScreenScraper account (optional)
};

struct ScrapeMedia { std::string type, region, format; };
struct ScrapeInfo {
    std::string gameId, name, synopsis, publisher, developer, players, year, genres;
    std::vector<ScrapeMedia> medias;
};
struct ScrapeHit { std::string id, name; };

struct ScrapeQuota {
    std::string day;                         // ScreenScraper's date (CET) the counters belong to
    unsigned used = 0, ko = 0;               // requests and "not found" answers today (the larger of ours and the server's)
    unsigned maxPerDay = 10000, maxKo = 1000, maxThreads = 1;
    std::string blockedDay, blockedWhy;      // set when the server refused for the rest of the day
};

enum class ScrapeStop { None, Cancelled, QuotaDay, QuotaKo, Margin, Login, Closed, Busy, Network };
struct ScrapeResult { ScrapeStop stop = ScrapeStop::None; std::string message; };

struct ScrapeProgress {
    std::atomic<unsigned> total{0}, done{0}, found{0}, missing{0};
    std::atomic<bool> running{false};
};

struct ScrapeOptions {
    bool retryMissing = false;               // look again for titles that were not found
    int paceMs = 350;                        // pause before every request
    int busyWaitMs = 30000, netWaitMs = 5000;
    double useFraction = 0.90;               // stop at this part of the daily request quota (other programs may share the account)
    double koFraction = 0.80;                // ... and of the daily "not found" quota
    std::function<void(int)> sleepMs;        // tests; default sleeps in small steps and notices cancel
};

struct ScrapeSummary { ScrapeQuota quota; unsigned done = 0, missing = 0; };
struct ScrapeCleanup { unsigned folders = 0, state = 0; std::uint64_t bytes = 0; };

// ---- pure helpers (tested) ----
std::string scrapeUrl(const ScrapeAccount& a, const std::string& endpoint, const std::vector<std::pair<std::string, std::string>>& params);
bool scrapeParseInfo(const std::string& body, ScrapeInfo& out);
std::vector<ScrapeHit> scrapeParseSearch(const std::string& body);
bool scrapeParseQuota(const std::string& body, ScrapeQuota& q);        // response.ssuser; false when absent
std::string scrapeMediaParam(const ScrapeInfo& info, const std::string& type);   // e.g. "box-2D(us)", "" if the game has none
std::vector<std::string> scrapeQueries(const std::string& title);       // names to search, most likely first
int scrapeBestHit(const std::string& title, const std::vector<ScrapeHit>& hits);   // index or -1
std::string scrapeServerDay(std::int64_t epochSeconds);

class Scraper {
public:
    // `dir` is <config>/library: state in scrape.json, per title in media/<id>/ (info.json, cover.*, ss.*, title.*)
    Scraper(ScrapeAccount account, std::filesystem::path dir, HttpGetFn http, std::function<std::int64_t()> now = {});
    ScrapeResult run(const std::vector<LibEntry>& entries, const ScrapeOptions& opt, ScrapeProgress* progress, const std::atomic<bool>* cancel);
    ScrapeResult testAccount();                                          // one request: shows the quota of the account
    ScrapeSummary summary() const;
    // Moves art stored under the old category-based ids to the title-based ones (see libraryMediaId); returns how many folders moved.
    unsigned migrateLegacy(const std::vector<LibEntry>& entries, const std::vector<std::string>& categoryNames);
    // Deletes the art and records of titles that are no longer in the library.
    ScrapeCleanup cleanup(const std::vector<LibEntry>& entries);
    // How many distinct titles of `entries` have not been looked up yet (what a resumed lookup would still do).
    unsigned pending(const std::vector<LibEntry>& entries) const;
    bool info(const std::string& id, ScrapeInfo& out) const;
    std::filesystem::path mediaFile(const std::string& id, const std::string& kind) const;   // kind: cover, ss, title; empty if absent
    bool hasCover(const std::string& id) const { return !mediaFile(id, "cover").empty(); }
private:
    enum class Outcome { Found, Missing, Stopped };
    bool call(const std::string& url, HttpResp& r);
    bool stopWith(ScrapeStop s, const std::string& msg);
    Outcome scrapeEntry(const LibEntry& e);
    bool fetchMedia(const std::filesystem::path& d, const std::string& id, const ScrapeInfo& info);
    void load();
    void save() const;
    void rollDay();
    std::int64_t nowSec() const;
    void sleepFor(int ms);

    ScrapeAccount acct_;
    std::filesystem::path dir_;
    HttpGetFn http_;
    std::function<std::int64_t()> now_;
    mutable std::mutex m_;
    std::map<std::string, char> state_;                                  // id -> 'd' found, 'm' not found
    ScrapeQuota q_;
    ScrapeOptions opt_;
    const std::atomic<bool>* cancel_ = nullptr;
    ScrapeResult stop_;
};

}
