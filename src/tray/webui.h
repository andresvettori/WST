#pragma once
// Loopback-only HTTP server for the configuration UI. Every request needs the per-session token
// and a loopback Host (and Origin, when present); no CORS headers are ever sent.
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include "library.h"
#include "scraper.h"

namespace httplib { class Server; }

namespace wst {

class WebUi {
public:
    WebUi(std::filesystem::path uiDir, std::filesystem::path configDir);
    ~WebUi();
    bool start(std::string& error);        // binds 127.0.0.1 on a free port
    void stop();
    int port() const { return port_; }
    const std::string& token() const { return token_; }
    std::string url() const;               // http://127.0.0.1:<port>/?t=<token>
private:
    void routes();
    bool authorized(const void* req) const;
    std::filesystem::path uiDir_, cfgDir_;
    // game library (categories mapped to host folders, scanned entries); see library.h
    std::mutex libMutex_;
    Library lib_;
    bool libLoaded_ = false;
    std::atomic<bool> scanning_{false}, scanCancel_{false};
    LibProgress scanProg_;
    std::atomic<bool> scanCanceling_{false};
    std::thread scanThread_;
    // ScreenScraper lookups (cover art, descriptions): see scraper.h
    std::mutex ssMutex_, ssLastMutex_;
    std::unique_ptr<Scraper> scraper_;
    std::atomic<bool> ssRunning_{false}, ssCancel_{false};
    bool ssMigrated_ = false;               // under ssMutex_: art of renamed categories already looked for
    ScrapeProgress ssProg_;
    ScrapeResult ssLast_;
    std::thread ssThread_;
    std::unique_ptr<httplib::Server> svr_;
    std::thread thread_;
    std::string token_;
    int port_ = 0;
};

}
