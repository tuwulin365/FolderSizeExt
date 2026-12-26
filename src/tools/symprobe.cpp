// Console tool: try a list of candidate symbol names against a module's PDB via SymFromName.
// SymEnumSymbols does not enumerate under SYMOPT_DEFERRED_LOADS, so name probing is the way.
// Usage: symprobe.exe <module.dll> [-cache <dir>] <name1> [name2 ...]
//        Names may be given one per line on stdin with "-" as the name list argument.
#include "../common/symbol_resolver.h"
#include <windows.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <iostream>

int wmain(int argc, wchar_t** argv) {
    std::wstring cacheDir; std::wstring mod;
    std::vector<std::string> names;
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        if (a == L"-cache" && i + 1 < argc) { cacheDir = argv[++i]; continue; }
        if (mod.empty()) { mod = a; continue; }
        std::string s; for (wchar_t c : a) s += (char)c; names.push_back(s);
    }
    if (mod.empty() || names.empty()) { wprintf(L"usage: symprobe.exe <module.dll> [-cache dir] <name>...\n"); return 1; }
    if (cacheDir.empty()) {
        wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); std::wstring s = p; cacheDir = s.substr(0, s.find_last_of(L'\\')) + L"\\symbols";
    }
    std::wstring err;
    if (!symlite::Initialize(cacheDir, &err)) { wprintf(L"init FAILED: %s\n", err.c_str()); return 1; }
    if (!LoadLibraryW(mod.c_str())) { wprintf(L"LoadLibrary(%s) failed %lu\n", mod.c_str(), GetLastError()); return 1; }
    int ok = 0;
    for (const auto& n : names) {
        std::wstring w(n.begin(), n.end());
        symlite::ResolvedSymbol rs;
        symlite::ResolveError e = symlite::Resolve(mod.c_str(), n.c_str(), rs);
        if (e == symlite::ResolveError::ok) {
            const BYTE* b = (const BYTE*)rs.address;
            wprintf(L"[OK]   rva=0x%06lX  %02X %02X %02X %02X  %hs\n", rs.rva, b[0], b[1], b[2], b[3], n.c_str());
            ok++;
        } else {
            wprintf(L"[--]   %hs  (%d)\n", n.c_str(), (int)e);
        }
    }
    wprintf(L"\n%d/%zu found\n", ok, names.size());
    symlite::Shutdown();
    return 0;
}
