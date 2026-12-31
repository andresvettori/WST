#pragma once
// Game / software library: categories mapped to host folders, a scan that turns floppy images, ZIP files and (optionally)
// programs into one entry per title (several dumps and the disks of one game are grouped), and the JSON file that keeps it.
#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

namespace wst {

struct LibCategory {
    std::string name;
    std::vector<std::string> folders;   // scanned recursively
    bool programs = false;              // also list .prg/.app/.tos/.ttp files (and ZIPs that only hold programs)
};

struct LibEntry {
    std::string id;                     // stable: hash of category + title key (keeps scraped media between scans)
    std::string title;
    std::string category;
    std::vector<std::string> files;     // dumps / disks of the title, natural order; the first one is what starts
};

struct Library {
    std::vector<LibCategory> categories;
    std::vector<LibEntry> entries;
};

// "TurboOutRun_Kixx_Disk1of1_AtariST_Dump1.scp.HxC.stx" -> "Turbo Out Run Kixx"; "Night Breed - Interactive Movie, The (1990)(Ocean)(Disk 1 of 3).stx" -> "The Night Breed - Interactive Movie".
std::string libraryTitle(const std::string& fileName);
std::string libraryKey(const std::string& title);                 // lower case letters and digits only, no leading "the"

// Fills `out` (sorted by title) from the categories' folders. `cancel` stops it early; `found` counts files looked at.
void libraryScan(const std::vector<LibCategory>& cats, std::vector<LibEntry>& out, const std::atomic<bool>* cancel = nullptr, std::atomic<unsigned>* found = nullptr);

bool libraryLoad(const std::filesystem::path& file, Library& lib);
bool librarySave(const std::filesystem::path& file, const Library& lib);

}
