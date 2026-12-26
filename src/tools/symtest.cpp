// Console tool: verify that the 5 target symbols in windows.storage.dll resolve via PDB,
// print their RVAs, and dump the first bytes of each to confirm they look like function entries.
// Also measures the time taken (first run downloads the PDB).
// Build: see build.ps1 (links dbghelp.lib; ships dbghelp.dll + symsrv.dll from the Windows SDK).
#include "../common/symbol_resolver.h"
#include <windows.h>
#include <stdio.h>
#include <string>
#include <vector>

struct Target { const char* shortName; const wchar_t* pretty; };

// DbgHelp with SYMOPT_UNDNAME indexes symbols by their short undecorated form ("Class::Method").
// We pass the short name; the prototype form with return type/params is NOT what SymFromName wants.
static const Target kTargets[] = {
    { "CFSFolder::_GetSize",                                          L"CFSFolder::_GetSize" },
    { "CDefCollection::Item_GetValue",                                L"CDefCollection::Item_GetValue" },
    { "CDefCollection::_GetItemProperty",                             L"CDefCollection::_GetItemProperty" },
    { "CRecursiveFolderOperation::Prepare",                           L"CRecursiveFolderOperation::Prepare" },
    { "CRecursiveFolderOperation::Do",                                L"CRecursiveFolderOperation::Do" },
};

static std::wstring ExeDir() {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p; size_t k = s.find_last_of(L'\\'); return s.substr(0, k);
}

int wmain(int argc, wchar_t** argv) {
    std::wstring cacheDir = ExeDir() + L"\\symbols";
    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"-cache") == 0 && i + 1 < argc) cacheDir = argv[++i];
    }
    wprintf(L"symbol cache: %s\n", cacheDir.c_str());
    {
        wchar_t p[MAX_PATH]; HMODULE hd = GetModuleHandleW(L"dbghelp.dll");
        if (hd) { GetModuleFileNameW(hd, p, MAX_PATH); wprintf(L"dbghelp.dll  : %s\n", p); }
        else wprintf(L"dbghelp.dll  : (not loaded yet)\n");
    }

    std::wstring err;
    if (!symlite::Initialize(cacheDir, &err)) { wprintf(L"init FAILED: %s\n", err.c_str()); return 1; }

    // Make sure windows.storage.dll is mapped before asking for symbols.
    HMODULE ws = LoadLibraryW(L"windows.storage.dll");
    wprintf(L"windows.storage.dll base: 0x%p\n", ws);
    if (!ws) { wprintf(L"LoadLibrary failed: %lu\n", GetLastError()); return 1; }

    ULARGE_INTEGER t0, t1; GetSystemTimeAsFileTime((FILETIME*)&t0);
    int okCount = 0;
    for (const auto& t : kTargets) {
        symlite::ResolvedSymbol rs;
        symlite::ResolveError e = symlite::Resolve(L"windows.storage.dll", t.shortName, rs);
        if (e == symlite::ResolveError::ok) {
            okCount++;
            // Sanity: function entries on x64 typically start with push/sub rsp/mov [rsp..]/lea.
            const BYTE* b = (const BYTE*)rs.address;
            wprintf(L"[OK]   %-45s rva=0x%06lX  bytes: %02X %02X %02X %02X %02X %02X %02X %02X\n",
                t.pretty, rs.rva, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
        } else {
            wprintf(L"[FAIL] %-45s err=%d  %s\n", t.pretty, (int)e, symlite::LastErrorText().c_str());
        }
    }
    GetSystemTimeAsFileTime((FILETIME*)&t1);
    wprintf(L"\n%d/%zu resolved in %llu ms\n", okCount, _countof(kTargets), (unsigned long long)((t1.QuadPart - t0.QuadPart) / 10000));

    // Show what PDB got cached.
    WIN32_FIND_DATAW fd;
    std::wstring pat = cacheDir + L"\\*\\*";
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        wprintf(L"\ncached files:\n");
        do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            ULARGE_INTEGER sz; sz.LowPart = fd.nFileSizeLow; sz.HighPart = fd.nFileSizeHigh;
            wprintf(L"  %ls  (%llu bytes)\n", fd.cFileName, (unsigned long long)sz.QuadPart);
        } } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    symlite::Shutdown();
    return okCount == _countof(kTargets) ? 0 : 2;
}
