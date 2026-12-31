#include "library.h"

#include "zip_archive.h"
#include "image_games.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <regex>

namespace wst {
namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

std::string lowerOf(std::string s) { for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }

std::string stripGroups(const std::string& s) {                 // removes (...) and [...] with their contents
    std::string out; int depth = 0;
    for (char c : s) {
        if (c == '(' || c == '[') ++depth;
        else if ((c == ')' || c == ']') && depth > 0) --depth;
        else if (depth == 0) out += c;
    }
    return out;
}

std::string collapse(const std::string& s) {
    std::string out; bool sp = true;
    for (char c : s) { if (c == ' ' || c == '\t') { if (!sp) out += ' '; sp = true; } else { out += c; sp = false; } }
    while (!out.empty() && (out.back() == ' ' || out.back() == '-' || out.back() == ',' || out.back() == '.' || out.back() == '_')) out.pop_back();
    while (!out.empty() && (out.front() == ' ' || out.front() == '-' || out.front() == '_')) out.erase(out.begin());
    return out;
}

bool isMarker(const std::string& tok) {
    static const std::regex re("^(disk|disc|dump|side|atarist|atari|rev|set|cracked|crack|trained|fixed|hacked)[0-9a-z]*$", std::regex::icase);
    return std::regex_match(tok, re);
}

std::string splitCamel(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (i > 0) {
            const unsigned char p = static_cast<unsigned char>(s[i - 1]);
            const bool nextLower = i + 1 < s.size() && std::islower(static_cast<unsigned char>(s[i + 1]));
            if ((std::islower(p) && std::isupper(c)) || (std::isupper(p) && std::isupper(c) && nextLower) ||
                (std::isalpha(p) && std::isdigit(c) && std::islower(p)) || (std::isdigit(p) && std::isalpha(c) && std::isupper(c))) out += ' ';
        }
        out += char(c);
    }
    return out;
}

std::uint64_t fnv(const std::string& s) { std::uint64_t h = 1469598103934665603ull; for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; } return h; }

bool naturalLess(const std::string& a, const std::string& b) {
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) && std::isdigit(static_cast<unsigned char>(b[j]))) {
            std::size_t i2 = i, j2 = j;
            while (i2 < a.size() && std::isdigit(static_cast<unsigned char>(a[i2]))) ++i2;
            while (j2 < b.size() && std::isdigit(static_cast<unsigned char>(b[j2]))) ++j2;
            std::string x = a.substr(i, i2 - i), y = b.substr(j, j2 - j);
            x.erase(0, std::min(x.find_first_not_of('0'), x.size())); y.erase(0, std::min(y.find_first_not_of('0'), y.size()));
            if (x.size() != y.size()) return x.size() < y.size();
            if (x != y) return x < y;
            i = i2; j = j2;
        } else {
            const char ca = char(std::tolower(static_cast<unsigned char>(a[i]))), cb = char(std::tolower(static_cast<unsigned char>(b[j])));
            if (ca != cb) return ca < cb;
            ++i; ++j;
        }
    }
    return a.size() - i < b.size() - j;
}

}

std::string libraryTitle(const std::string& fileName) {
    std::string s = fs::path(fileName).stem().string();
    if (const auto p = lowerOf(s).find(".scp"); p != std::string::npos) s.resize(p);   // dumps named *.scp.HxC / *.scp.image.aufit.1.3
    s = stripGroups(s);
    const bool noSpaces = s.find(' ') == std::string::npos;
    if (noSpaces && s.find('_') != std::string::npos) {                                // Title_Publisher_Disk1of1_AtariST_Dump0
        std::string out; std::size_t i = 0;
        while (i <= s.size()) {
            const std::size_t j = std::min(s.find('_', i), s.size());
            const std::string tok = s.substr(i, j - i);
            if (!tok.empty()) { if (isMarker(tok)) break; out += (out.empty() ? "" : " ") + splitCamel(tok); }
            i = j + 1;
        }
        s = out;
    } else {
        for (auto& c : s) if (c == '_') c = ' ';
        static const std::regex disk("[ -]*\\b(disk|disc|side)[ ]*[0-9a-z]+([ ]*(of|-)[ ]*[0-9]+)?\\b", std::regex::icase);
        s = std::regex_replace(s, disk, "");
        if (noSpaces) s = splitCamel(s);
    }
    s = collapse(s);
    for (const char* art : {", The", ", A", ", An"}) {                                 // "Night Breed, The" -> "The Night Breed"
        const std::string a = art;
        if (s.size() > a.size() && lowerOf(s.substr(s.size() - a.size())) == lowerOf(a)) { s = a.substr(2) + " " + s.substr(0, s.size() - a.size()); break; }
        const std::size_t p = lowerOf(s).find(lowerOf(a) + " ");
        if (p != std::string::npos && p > 0) { s = a.substr(2) + " " + s.substr(0, p) + s.substr(p + a.size()); s = collapse(s); break; }
    }
    if (!s.empty() && std::none_of(s.begin(), s.end(), [](unsigned char c) { return std::isupper(c); })) {   // all lower case (old dumps): Title Case
        bool start = true;
        for (auto& c : s) { if (start && std::isalpha(static_cast<unsigned char>(c))) c = char(std::toupper(static_cast<unsigned char>(c))); start = c == ' ' || c == '-'; }
    }
    s = collapse(s);
    return s.empty() ? fs::path(fileName).stem().string() : s;
}

std::string libraryKey(const std::string& title) {
    std::string k;
    for (unsigned char c : title) if (std::isalnum(c)) k += char(std::tolower(c));
    if (k.size() > 6 && k.compare(0, 3, "the") == 0) k.erase(0, 3);
    return k;
}

std::string libraryEntryId(const std::string& category, const std::string& title) {
    char id[20]; std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(fnv(category + "\n" + libraryKey(title))));
    return id;
}

std::string libraryMediaId(const std::string& title) {
    char id[20]; std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(fnv("media\n" + libraryKey(title))));
    return id;
}

bool libraryScan(const std::vector<LibCategory>& cats, std::vector<LibEntry>& out, LibCache& cache, LibProgress* progress,
                 const std::atomic<bool>* cancel, const std::function<void()>& checkpoint) {
    struct Cand { std::size_t cat; std::string path, name; int kind; std::uint64_t size; std::int64_t mtime; };   // kind: 0 floppy image, 1 program, 2 zip
    std::vector<Cand> cands;
    auto cancelled = [&] { return cancel && cancel->load(); };
    if (progress) { progress->phase = 0; progress->total = 0; progress->done = 0; }
    for (std::size_t ci = 0; ci < cats.size(); ++ci) {                                       // phase 0: list the candidate files
        const LibCategory& cat = cats[ci];
        for (const std::string& folder : cat.folders) {
            std::error_code ec;
            if (fs::is_regular_file(folder, ec)) {                                           // a hard-disk image named on purpose: its games are indexed in place
                const std::string ext = lowerOf(fs::path(folder).extension().string());
                if (ext == ".img" || ext == ".hd" || ext == ".hdf" || ext == ".vhd") cands.push_back(Cand{ci, folder, fs::path(folder).filename().string(), 3, 0, 0});
                continue;
            }
            if (!fs::is_directory(folder, ec)) continue;
            fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
            for (; !ec && it != end; it.increment(ec)) {
                if (cancelled()) return false;
                if (it.depth() > 10) { it.disable_recursion_pending(); continue; }
                std::error_code e2;
                if (!it->is_regular_file(e2)) continue;
                if (progress) ++progress->done;
                const fs::path p = it->path();
                const std::string ext = lowerOf(p.extension().string()), name = p.filename().string();
                if (name.rfind("._", 0) == 0) continue;
                int kind = -1;
                if (ext == ".st" || ext == ".msa" || ext == ".stx") kind = 0;
                else if (ext == ".zip") kind = 2;
                else if (cat.programs && (ext == ".prg" || ext == ".app" || ext == ".tos" || ext == ".ttp")) kind = 1;
                if (kind < 0) continue;
                Cand c{ci, p.string(), name, kind, 0, 0};
                if (kind == 2) {
                    std::error_code e3;
                    c.size = it->file_size(e3);
                    c.mtime = static_cast<std::int64_t>(it->last_write_time(e3).time_since_epoch().count());
                }
                cands.push_back(std::move(c));
            }
        }
    }
    if (progress) { progress->phase = 1; progress->total = static_cast<unsigned>(cands.size()); progress->done = 0; }
    std::vector<LibEntry> res;
    std::map<std::string, std::size_t> index;                                                 // category + key -> entry
    auto add = [&](const LibCategory& cat, const std::string& title, const std::string& file, const std::vector<std::string>* alts = nullptr, const std::string& notes = std::string()) {
        const std::string key = libraryKey(title);
        if (key.empty()) return;
        const std::string k = cat.name + "\n" + key;
        auto it = index.find(k);
        if (it == index.end()) {
            LibEntry e; e.title = title; e.category = cat.name; e.files.push_back(file);
            if (alts) e.alts = *alts;
            e.notes = notes;
            char id[20]; std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(fnv(k)));
            e.id = id;
            index[k] = res.size(); res.push_back(std::move(e));
        } else if (std::find(res[it->second].files.begin(), res[it->second].files.end(), file) == res[it->second].files.end()) res[it->second].files.push_back(file);
    };
    auto last = std::chrono::steady_clock::now();
    for (const Cand& c : cands) {                                                             // phase 1: analyse (ZIPs are read; the rest is by name)
        if (cancelled()) { if (checkpoint) checkpoint(); return false; }
        const LibCategory& cat = cats[c.cat];
        if (c.kind == 3) {
            std::vector<ImageGame> games; std::string err;
            bool first = true; unsigned listed = 0;
            const bool ok = imageGames(c.path, games, err, cancel, [&](unsigned, unsigned total) {
                listed = total;
                if (progress && first) { progress->total += total; first = false; }              // every game of the list is one more step
            });
            if (!ok) { if (cancelled()) { if (checkpoint) checkpoint(); return false; } }
            else {
                for (const ImageGame& g : games) for (const auto& p : g.programs) add(cat, g.title, imageSpec(c.path, g.part, g.dir, p), &g.alts, g.notes);
                if (progress) progress->done += listed;
            }
        }
        else if (c.kind != 2) add(cat, libraryTitle(c.name), c.path);
        else {
            auto it = cache.find(c.path);
            if (it == cache.end() || it->second.size != c.size || it->second.mtime != c.mtime) {
                LibZipInfo zi; zi.size = c.size; zi.mtime = c.mtime;
                const std::size_t disks = zipDiskNames(c.path).size();
                if (disks >= 1 && disks <= 24) zi.kind = 1;
                else if (disks == 0 && !zipProgramNames(c.path).empty()) zi.kind = 2;
                it = cache.insert_or_assign(c.path, zi).first;
            }
            if (it->second.kind == 1 || (it->second.kind == 2 && cat.programs)) add(cat, libraryTitle(c.name), c.path);
        }
        if (progress) ++progress->done;
        const auto now = std::chrono::steady_clock::now();
        if (checkpoint && now - last > std::chrono::seconds(2)) { checkpoint(); last = now; }
    }
    for (auto& e : res) {
        std::string i1, d1, s1; unsigned p1 = 0;
        if (e.files.empty() || !imageSplitSpec(e.files[0], i1, p1, d1, s1)) std::sort(e.files.begin(), e.files.end(), naturalLess);   // the starters of a game in an image keep their own order (the collection's starter first)
    }
    std::sort(res.begin(), res.end(), [](const LibEntry& a, const LibEntry& b) { return naturalLess(a.title, b.title); });
    for (auto it = cache.begin(); it != cache.end();) {                                       // forget ZIPs that are gone
        bool seen = false;
        for (const Cand& c : cands) if (c.kind == 2 && c.path == it->first) { seen = true; break; }
        it = seen ? std::next(it) : cache.erase(it);
    }
    out = std::move(res);
    if (checkpoint) checkpoint();
    return true;
}

bool libraryCacheLoad(const fs::path& file, LibCache& cache) {
    std::ifstream in(file);
    if (!in) return false;
    json j = json::parse(in, nullptr, false);
    if (!j.is_object() || !j.contains("zips") || !j["zips"].is_object()) return false;
    for (auto it = j["zips"].begin(); it != j["zips"].end(); ++it) {
        const json& v = it.value();
        if (!v.is_array() || v.size() != 3) continue;
        LibZipInfo zi; zi.size = v[0].get<std::uint64_t>(); zi.mtime = v[1].get<std::int64_t>(); zi.kind = v[2].get<int>();
        cache[it.key()] = zi;
    }
    return true;
}

bool librarySaveCache(const fs::path& file, const LibCache& cache) {
    json j = json::object(), z = json::object();
    for (const auto& [k, v] : cache) z[k] = json::array({v.size, v.mtime, v.kind});
    j["zips"] = z;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    const fs::path tmp = file.string() + ".tmp";
    { std::ofstream o(tmp, std::ios::trunc); if (!o) return false; o << j.dump(-1, ' ', false, json::error_handler_t::replace) << "\n"; if (!o) return false; }
    fs::rename(tmp, file, ec);
    return !ec;
}

bool libraryLoad(const fs::path& file, Library& lib) {
    std::ifstream in(file);
    if (!in) return false;
    json j = json::parse(in, nullptr, false);
    if (!j.is_object()) return false;
    lib = Library{};
    if (j.contains("scanComplete") && j["scanComplete"].is_boolean()) lib.scanComplete = j["scanComplete"].get<bool>();
    if (j.contains("categories") && j["categories"].is_array())
        for (const auto& c : j["categories"]) {
            if (!c.is_object() || !c.contains("name") || !c["name"].is_string()) continue;
            LibCategory cat; cat.name = c["name"].get<std::string>();
            if (c.contains("folders") && c["folders"].is_array()) for (const auto& f : c["folders"]) if (f.is_string()) cat.folders.push_back(f.get<std::string>());
            if (c.contains("programs") && c["programs"].is_boolean()) cat.programs = c["programs"].get<bool>();
            if (c.contains("profile") && c["profile"].is_string()) cat.profile = c["profile"].get<std::string>();
            lib.categories.push_back(std::move(cat));
        }
    if (j.contains("entries") && j["entries"].is_array())
        for (const auto& e : j["entries"]) {
            if (!e.is_object() || !e.contains("id") || !e["id"].is_string() || !e.contains("title") || !e["title"].is_string()) continue;
            LibEntry x; x.id = e["id"].get<std::string>(); x.title = e["title"].get<std::string>();
            if (e.contains("category") && e["category"].is_string()) x.category = e["category"].get<std::string>();
            if (e.contains("files") && e["files"].is_array()) for (const auto& f : e["files"]) if (f.is_string()) x.files.push_back(f.get<std::string>());
            if (e.contains("alts") && e["alts"].is_array()) for (const auto& f : e["alts"]) if (f.is_string()) x.alts.push_back(f.get<std::string>());
            if (e.contains("notes") && e["notes"].is_string()) x.notes = e["notes"].get<std::string>();
            if (!x.files.empty()) lib.entries.push_back(std::move(x));
        }
    return true;
}

bool librarySave(const fs::path& file, const Library& lib) {
    json j = json::object();
    j["scanComplete"] = lib.scanComplete;
    j["categories"] = json::array();
    for (const auto& c : lib.categories) j["categories"].push_back({{"name", c.name}, {"folders", c.folders}, {"programs", c.programs}, {"profile", c.profile}});
    j["entries"] = json::array();
    for (const auto& e : lib.entries) { json je = {{"id", e.id}, {"title", e.title}, {"category", e.category}, {"files", e.files}}; if (!e.alts.empty()) je["alts"] = e.alts; if (!e.notes.empty()) je["notes"] = e.notes; j["entries"].push_back(je); }
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    const fs::path tmp = file.string() + ".tmp";
    { std::ofstream o(tmp, std::ios::trunc); if (!o) return false; o << j.dump(1, ' ', false, json::error_handler_t::replace) << "\n"; if (!o) return false; }
    fs::rename(tmp, file, ec);
    return !ec;
}

}
