#pragma once
// Game collections that live inside a hard-disk image (the "PPERA" style: many games, each in its own folder, adapted to run
// from a hard disk and self-contained, plus a GAMELIST.TXT with the real names). The library indexes them in place (read only)
// and a game is started by copying just its folder out of the image into a cache and running the program from there.
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace wst {

struct ImageGame {
    std::string title;                      // name from the game list
    unsigned part = 0;                      // partition of the image
    std::string dir;                        // folder inside the partition, e.g. "/0/1STDIVM"
    std::vector<std::string> programs;      // starters relative to dir (top level, else one level down), best first
    std::string notes;                      // from the list's flags: "Colour, Mouse, Keyboard"
    std::vector<std::string> alts;          // other names of the game (AKAGAMS.TXT)
};

// Reads the game list (GAMELIST.TXT, else NEWLIST.TXT, in the root of the first partition): "Title<flags>*D:\0\FOLDER" per line;
// the drive letter C: is the first partition, D: the second, and so on. Games whose folder or starter is missing are dropped.
// `step` (optional) is called after every game checked with (checked, total); returns false when `cancel` stopped it.
bool imageGames(const std::string& image, std::vector<ImageGame>& out, std::string& err, const std::atomic<bool>* cancel = nullptr,
                const std::function<void(unsigned, unsigned)>& step = {});

// "image|part:/dir|starter" names one starter of one game; false when `spec` is not of that form.
std::string imageSpec(const std::string& image, unsigned part, const std::string& dir, const std::string& starter);
bool imageSplitSpec(const std::string& spec, std::string& image, unsigned& part, std::string& dir, std::string& starter);

// Copies a folder (with everything under it) out of the image. Refuses more than maxBytes.
bool imageExtractFolder(const std::string& image, unsigned part, const std::string& dir, const std::filesystem::path& dest, std::uint64_t maxBytes, std::string& err);

// Parses one game-list line (exposed for tests).
bool imageParseListLine(const std::string& line, std::string& title, unsigned& part, std::string& dir, std::string* notes = nullptr);

// "Other name*C:\A\FOLDER" lines of AKAGAMS.TXT (exposed for tests).
bool imageParseAkaLine(const std::string& line, std::string& alt, unsigned& part, std::string& dir);

}

