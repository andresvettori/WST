// Developer tool: serves the configuration UI on a loopback port (like the tray does) with a given config folder and prints the URL,
// so the page can be opened in a browser or captured headless: wst_webui_dev <ui folder> <config folder> [seconds]
#include "webui.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: wst_webui_dev <ui folder> <config folder> [seconds]\n"); return 2; }
    wst::WebUi web(argv[1], argv[2]);
    std::string err;
    if (!web.start(err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    std::printf("%s\n", web.url().c_str());
    std::fflush(stdout);
    std::this_thread::sleep_for(std::chrono::seconds(argc > 3 ? std::atoi(argv[3]) : 60));
    web.stop();
    return 0;
}
