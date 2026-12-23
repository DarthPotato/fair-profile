// The plugin's own files, next to its .asi. Unicode paths of any length, so a folder with letters outside the PC's own
// code page (a user name, say) works too. Include it once; call files::init in DllMain.
#pragma once
#include <share.h>
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <string>

namespace files {
inline std::wstring g_dir;  // with a trailing backslash; empty when it couldn't be found: then no file is touched
inline std::wstring g_name;  // the .asi's own name, without .asi

inline bool init(HMODULE self) {
    std::wstring p(512, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(self, &p[0], (DWORD)p.size());
        if (!n) return false;
        if (n < p.size()) { p.resize(n); break; }
        if (p.size() >= 32768) return false;
        p.resize(p.size() * 2);
    }
    const size_t slash = p.find_last_of(L'\\');
    if (slash == std::wstring::npos) return false;
    g_dir = p.substr(0, slash + 1);
    g_name = p.substr(slash + 1);
    g_name.erase((std::min)(g_name.find_last_of(L'.'), g_name.size()));
    return true;
}
inline std::wstring path(const wchar_t* name) { return g_dir.empty() ? std::wstring() : g_dir + name; }
inline FILE* open(const wchar_t* name, const wchar_t* mode) {
    return g_dir.empty() ? nullptr : _wfsopen(path(name).c_str(), mode, _SH_DENYWR);  // others can read a log that stays open
}
inline bool info(const wchar_t* name, WIN32_FILE_ATTRIBUTE_DATA* a) {
    return !g_dir.empty() && GetFileAttributesExW(path(name).c_str(), GetFileExInfoStandard, a);
}
inline std::wstring iniText(const wchar_t* name, const wchar_t* section, const wchar_t* key, const wchar_t* otherwise) {
    wchar_t v[64] = L"";
    if (g_dir.empty()) return otherwise;
    GetPrivateProfileStringW(section, key, otherwise, v, 64, path(name).c_str());
    return v;
}
inline bool iniWrite(const wchar_t* name, const wchar_t* section, const wchar_t* key, const wchar_t* value) {
    return !g_dir.empty() && WritePrivateProfileStringW(section, key, value, path(name).c_str());
}
}  // namespace files
