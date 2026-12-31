#include "assoc.h"

#include <windows.h>
#include <shlobj.h>

#include <vector>

namespace wst {
namespace {

struct Ext { const wchar_t* ext; const wchar_t* progId; const wchar_t* desc; };
const Ext kExts[] = {
    {L".prg", L"WST.AtariProgram", L"Atari ST program"},
    {L".tos", L"WST.AtariProgram", L"Atari ST program"},
    {L".ttp", L"WST.AtariProgram", L"Atari ST program"},
    {L".app", L"WST.AtariProgram", L"Atari ST program"},
    {L".st",  L"WST.AtariDisk",    L"Atari ST disk image"},
    {L".msa", L"WST.AtariDisk",    L"Atari ST disk image"},
    {L".stx", L"WST.AtariDisk",    L"Atari ST disk image"},
};
const wchar_t* kBackup = L"WST.PreviousDefault";

bool setStr(HKEY root, const std::wstring& path, const wchar_t* name, const std::wstring& v) {
    HKEY k;
    if (RegCreateKeyExW(root, path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    const LONG r = RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()), DWORD((v.size() + 1) * 2));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}
bool getStr(HKEY root, const std::wstring& path, const wchar_t* name, std::wstring& out) {
    HKEY k;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return false;
    wchar_t buf[1024]; DWORD sz = sizeof(buf), type = 0;
    const LONG r = RegQueryValueExW(k, name, nullptr, &type, reinterpret_cast<BYTE*>(buf), &sz);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || type != REG_SZ) return false;
    out.assign(buf);
    return true;
}
void delValue(HKEY root, const std::wstring& path, const wchar_t* name) {
    HKEY k;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) { RegDeleteValueW(k, name); RegCloseKey(k); }
}
void notify(const std::wstring& root) { if (root == L"Software\\Classes") SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr); }
}

bool registerAssociations(const std::wstring& exe, bool makeDefault, std::string& error, const std::wstring& root) {
    const std::wstring cmd = L"\"" + exe + L"\" \"%1\"";
    for (const wchar_t* prog : {L"WST.AtariProgram", L"WST.AtariDisk"}) {
        const std::wstring base = root + L"\\" + prog;
        const bool disk = std::wstring(prog) == L"WST.AtariDisk";
        if (!setStr(HKEY_CURRENT_USER, base, nullptr, disk ? L"Atari ST disk image" : L"Atari ST program") ||
            !setStr(HKEY_CURRENT_USER, base + L"\\DefaultIcon", nullptr, exe + L",0") ||
            !setStr(HKEY_CURRENT_USER, base + L"\\shell\\open", nullptr, L"Run in WST") ||
            !setStr(HKEY_CURRENT_USER, base + L"\\shell\\open\\command", nullptr, cmd)) {
            error = "cannot write registry (ProgID)";
            return false;
        }
    }
    for (const Ext& e : kExts) {
        const std::wstring key = root + L"\\" + e.ext;
        HKEY k;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, (key + L"\\OpenWithProgids").c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) {
            error = "cannot write registry (OpenWithProgids)";
            return false;
        }
        RegSetValueExW(k, e.progId, 0, REG_NONE, nullptr, 0);
        RegCloseKey(k);
        if (makeDefault) {
            std::wstring prev;
            if (getStr(HKEY_CURRENT_USER, key, nullptr, prev) && prev != e.progId) setStr(HKEY_CURRENT_USER, key, kBackup, prev);
            setStr(HKEY_CURRENT_USER, key, nullptr, e.progId);
        }
    }
    notify(root);
    return true;
}

bool unregisterAssociations(std::string& error, const std::wstring& root) {
    for (const Ext& e : kExts) {
        const std::wstring key = root + L"\\" + e.ext;
        HKEY k;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, (key + L"\\OpenWithProgids").c_str(), 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
            RegDeleteValueW(k, e.progId);
            RegCloseKey(k);
        }
        std::wstring cur, prev;
        if (getStr(HKEY_CURRENT_USER, key, nullptr, cur) && cur == e.progId) {
            if (getStr(HKEY_CURRENT_USER, key, kBackup, prev)) setStr(HKEY_CURRENT_USER, key, nullptr, prev);
            else delValue(HKEY_CURRENT_USER, key, nullptr);
        }
        delValue(HKEY_CURRENT_USER, key, kBackup);
    }
    for (const wchar_t* prog : {L"WST.AtariProgram", L"WST.AtariDisk"})
        RegDeleteTreeW(HKEY_CURRENT_USER, (root + L"\\" + prog).c_str());
    notify(root);
    error.clear();
    return true;
}

bool isRegistered(const std::wstring& ext, const std::wstring& root) {
    for (const Ext& e : kExts) {
        if (ext != e.ext) continue;
        HKEY k;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, (root + L"\\" + ext + L"\\OpenWithProgids").c_str(), 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return false;
        const bool ok = RegQueryValueExW(k, e.progId, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
        RegCloseKey(k);
        return ok;
    }
    return false;
}

}
