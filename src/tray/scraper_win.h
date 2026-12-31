#pragma once
// Windows pieces of the ScreenScraper client: HTTPS (WinHTTP) and the protected storage of the person's password (DPAPI).
#include <string>
#include "scraper.h"

namespace wst {

HttpResp winhttpGet(const std::string& url);                 // https GET, redirects followed, body up to 16 MB, timeouts 15 s / 40 s
std::string dpapiProtect(const std::string& plain);           // hex of the encrypted blob (only this Windows user can decrypt it)
bool dpapiUnprotect(const std::string& hex, std::string& plain);

// The identity of this program, put in at build time (see CMakeLists.txt: WST_SS_DEVID / WST_SS_DEVPASSWORD). Empty = not built in.
std::string builtInDevId();
std::string builtInDevPassword();

}
