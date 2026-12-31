#pragma once
// Game / software library: categories mapped to host folders, a scan that turns floppy images, ZIP files and (optionally)
// programs into one entry per title (several dumps and the disks of one game are grouped), and the JSON file that keeps it.
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace wst {

struct LibCategory {
    std::string name;
    std::vector<std::string> folders;   // scanned recursively
    bool programs = false;              // also list .prg/.app/.tos/.ttp files (and ZIPs that only hold programs)
    std::string profile;                // named profile (folder in <config>/profiles) that starts its titles; empty = the usual choice
};

struct LibEntry {
    std::string id;                     // stable: hash of category + title key (keeps scraped media between scans)
    std::string title;
    std::string category;
    std::vector<std::string> files;     // dumps / disks of the title, natural order; the first one is what starts
    std::vector<std::string> alts;      // other names (help finding it on the web)
    std::string notes;                  // e.g. "Colour, Mouse, Keyboard" (collections that say so)
};

struct Library {
    std::vector<LibCategory> categories;
    std::vector<LibEntry> entries;
    bool scanComplete = true;           // false while a scan runs or when one was cancelled / interrupted: the page then offers "Resume"
};

// What the scan learned about a ZIP (the only files whose content has to be read): reused while size and date do not change,
// so a cancelled or interrupted scan resumes where it was instead of starting over.
struct LibZipInfo { std::uint64_t size = 0; std::int64_t mtime = 0; int kind = 0; };   // kind: 0 nothing for the library, 1 disk images, 2 only programs
using LibCache = std::map<std::string, LibZipInfo>;

// Progress, readable from another thread. phase 0: listing the folders (done = files seen); phase 1: analysing (done of total).
struct LibProgress {
    std::atomic<int> phase{0};
    std::atomic<unsigned> total{0}, done{0};
};

// "TurboOutRun_Kixx_Disk1of1_AtariST_Dump1.scp.HxC.stx" -> "Turbo Out Run Kixx"; "Night Breed - Interactive Movie, The (1990)(Ocean)(Disk 1 of 3).stx" -> "The Night Breed - Interactive Movie".
std::string libraryTitle(const std::string& fileName);
std::string libraryKey(const std::string& title);                 // lower case letters and digits only, no leading "the"
// Entry id: category + title (what the UI and the launch refer to). Media id: the title alone, so renaming or moving a category never loses
// the cover art already fetched, and the same game in two categories shares its art.
std::string libraryEntryId(const std::string& category, const std::string& title);
std::string libraryMediaId(const std::string& title);

// Fills `out` (sorted by title) from the categories' folders. Returns false (and leaves `out` alone) when `cancel` stopped it; `cache`
// keeps what was learned about ZIPs either way. `checkpoint` is called about every 2 seconds while analysing (to save the cache).
bool libraryScan(const std::vector<LibCategory>& cats, std::vector<LibEntry>& out, LibCache& cache, LibProgress* progress = nullptr,
                 const std::atomic<bool>* cancel = nullptr, const std::function<void()>& checkpoint = {});
bool libraryCacheLoad(const std::filesystem::path& file, LibCache& cache);
bool librarySaveCache(const std::filesystem::path& file, const LibCache& cache);

bool libraryLoad(const std::filesystem::path& file, Library& lib);
bool librarySave(const std::filesystem::path& file, const Library& lib);

}
