// Phase K: file association registry logic, against a scratch key (never touches real associations).
#include "assoc.h"

#include <windows.h>
#include <cstdio>

#define REQUIRE(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main() {
    const std::wstring root = L"Software\\WST-Test\\Classes";
    std::string err;
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\WST-Test");
    // A pre-existing default handler for .st must be restored by unregister.
    HKEY k;
    RegCreateKeyExW(HKEY_CURRENT_USER, (root + L"\\.st").c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr);
    RegSetValueExW(k, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(L"Other.Handler"), 28);
    RegCloseKey(k);

    REQUIRE(!wst::isRegistered(L".prg", root));
    REQUIRE(wst::registerAssociations(L"C:\\Program Files\\WST\\stexec.exe", false, err, root));
    REQUIRE(wst::isRegistered(L".prg", root) && wst::isRegistered(L".msa", root) && !wst::isRegistered(L".txt", root));
    // Not default: the existing handler is untouched.
    wchar_t buf[256]; DWORD sz = sizeof(buf);
    RegGetValueW(HKEY_CURRENT_USER, (root + L"\\.st").c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &sz);
    REQUIRE(std::wstring(buf) == L"Other.Handler");
    sz = sizeof(buf);
    REQUIRE(RegGetValueW(HKEY_CURRENT_USER, (root + L"\\WST.AtariProgram\\shell\\open\\command").c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS);
    REQUIRE(std::wstring(buf) == L"\"C:\\Program Files\\WST\\stexec.exe\" \"%1\"");

    REQUIRE(wst::registerAssociations(L"C:\\Program Files\\WST\\stexec.exe", true, err, root));
    sz = sizeof(buf);
    RegGetValueW(HKEY_CURRENT_USER, (root + L"\\.st").c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &sz);
    REQUIRE(std::wstring(buf) == L"WST.AtariDisk");

    REQUIRE(wst::unregisterAssociations(err, root));
    REQUIRE(!wst::isRegistered(L".prg", root));
    sz = sizeof(buf);
    RegGetValueW(HKEY_CURRENT_USER, (root + L"\\.st").c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &sz);
    REQUIRE(std::wstring(buf) == L"Other.Handler");          // restored
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\WST-Test");
    std::puts("PASS phase K");
    return 0;
}
