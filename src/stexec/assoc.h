#pragma once
// Windows file association for Atari programs/images (per-user, no admin).
#include <string>

namespace wst {

// Registers ProgID "WST.AtariProgram"/"WST.AtariDisk" under <classesRoot> (HKCU) and lists
// them in OpenWithProgids so WST shows in "Open with". With makeDefault the extension's default
// handler is replaced (previous value is saved and restored by unregister).
// classesRoot is "Software\\Classes" for real use; tests pass a scratch key.
bool registerAssociations(const std::wstring& stexecPath, bool makeDefault, std::string& error,
                          const std::wstring& classesRoot = L"Software\\Classes");
bool unregisterAssociations(std::string& error, const std::wstring& classesRoot = L"Software\\Classes");
bool isRegistered(const std::wstring& ext, const std::wstring& classesRoot = L"Software\\Classes");

}
