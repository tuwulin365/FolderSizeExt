#pragma once
#include <windows.h>
#include <string>

namespace symlite {

struct ResolvedSymbol {
    void* address = nullptr;   // absolute address in the current process
    DWORD rva = 0;             // relative to module base
};

enum class ResolveError {
    ok = 0,
    dbghelpNotLoaded,     // dbghelp.dll not found next to our module
    symInitFailed,        // SymInitialize failed
    pdbDownloadFailed,    // module has no symbols (PDB not available / download failed)
    symbolNotFound,
};

// Initialize DbgHelp for the current process. symbolCacheDir is the downstream store; the
// Microsoft symbol server is appended as upstream. Must be called once per process.
// dbghelp.dll and symsrv.dll are loaded from the directory of the module containing this code.
bool Initialize(const std::wstring& symbolCacheDir, std::wstring* error);

// Resolve a fully-qualified C++ symbol (e.g. "protected: static long __cdecl CFSFolder::_GetSize(...)")
// inside the already-loaded module `moduleName` (e.g. L"windows.storage.dll").
ResolveError Resolve(const wchar_t* moduleName, const char* symbolText, ResolvedSymbol& out);

// Human-readable description of the last error.
std::wstring LastErrorText();

void Shutdown();

} // namespace symlite
