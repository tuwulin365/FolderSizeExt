#include "symbol_resolver.h"
#include <dbghelp.h>
#include <cstdio>
#include <cstring>
#include <vector>

// We link against dbghelp.lib only for the struct/enum definitions at compile time, but load the
// DLL ourselves at runtime (see Initialize). Define the function pointer types explicitly so we
// never touch the import table, which would bind us to whatever dbghelp.dll the search order finds
// (system32's copy is old and cannot be paired with symsrv.dll).
namespace symlite {

namespace {

typedef DWORD (WINAPI* FnSymSetOptions)(DWORD);
typedef BOOL  (WINAPI* FnSymInitializeW)(HANDLE, PCWSTR, BOOL);
typedef BOOL  (WINAPI* FnSymSetSearchPathW)(HANDLE, PCWSTR);
typedef BOOL  (WINAPI* FnSymFromNameW)(HANDLE, PCWSTR, PSYMBOL_INFOW);
typedef DWORD64 (WINAPI* FnSymGetModuleBase64)(HANDLE, DWORD64);
typedef BOOL  (WINAPI* FnSymGetModuleInfo64)(HANDLE, DWORD64, PIMAGEHLP_MODULE64);
typedef BOOL  (WINAPI* FnSymCleanup)(HANDLE);
typedef DWORD64 (WINAPI* FnSymLoadModuleExW)(HANDLE, HANDLE, PCWSTR, PCWSTR, DWORD64, DWORD, PMODLOAD_DATA, DWORD);

struct Api {
    HMODULE dbg = nullptr;
    FnSymSetOptions SetOptions = nullptr;
    FnSymInitializeW InitializeW = nullptr;
    FnSymSetSearchPathW SetSearchPathW = nullptr;
    FnSymFromNameW FromNameW = nullptr;
    FnSymGetModuleBase64 ModuleBase64 = nullptr;
    FnSymGetModuleInfo64 ModuleInfo64 = nullptr;
    FnSymLoadModuleExW LoadModuleExW = nullptr;
    FnSymCleanup Cleanup = nullptr;
};

Api g_api;
bool g_initialized = false;
std::wstring g_lastError;

void SetErr(const wchar_t* fmt, DWORD gle) {
    wchar_t buf[600];
    swprintf_s(buf, fmt, gle);
    g_lastError = buf;
}

std::wstring SelfDir() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&SelfDir, &self);
    wchar_t p[MAX_PATH]; GetModuleFileNameW(self, p, MAX_PATH);
    std::wstring s = p; return s.substr(0, s.find_last_of(L'\\'));
}

template <typename T> T Proc(HMODULE m, const char* n) { return (T)GetProcAddress(m, n); }

} // namespace

std::wstring LastErrorText() { return g_lastError; }

bool Initialize(const std::wstring& symbolCacheDir, std::wstring* error) {
    if (g_initialized) return true;
    std::wstring dir = SelfDir();

    // symsrv.dll depends on dbghelp.dll and is loaded by dbghelp via bare name. Pre-load both
    // from our directory with LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR so their mutual imports also
    // resolve inside that directory (not to system32 copies).
    std::wstring dbgPath = dir + L"\\dbghelp.dll";
    g_api.dbg = LoadLibraryExW(dbgPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!g_api.dbg) { SetErr(L"LoadLibrary(dbghelp.dll from %s) failed, error %lu", GetLastError()); if (error) *error = g_lastError + L" [" + dbgPath + L"]"; return false; }
    std::wstring srvPath = dir + L"\\symsrv.dll";
    if (GetFileAttributesW(srvPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        SetErr(L"symsrv.dll missing next to dbghelp.dll (error %lu)", ERROR_FILE_NOT_FOUND);
        if (error) *error = g_lastError; return false;
    }
    if (!LoadLibraryExW(srvPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)) {
        SetErr(L"LoadLibrary(symsrv.dll) failed, error %lu", GetLastError()); if (error) *error = g_lastError; return false;
    }

    g_api.SetOptions      = Proc<FnSymSetOptions>(g_api.dbg, "SymSetOptions");
    g_api.InitializeW     = Proc<FnSymInitializeW>(g_api.dbg, "SymInitializeW");
    g_api.SetSearchPathW  = Proc<FnSymSetSearchPathW>(g_api.dbg, "SymSetSearchPathW");
    g_api.FromNameW       = Proc<FnSymFromNameW>(g_api.dbg, "SymFromNameW");
    g_api.ModuleBase64    = Proc<FnSymGetModuleBase64>(g_api.dbg, "SymGetModuleBase64");
    g_api.ModuleInfo64    = Proc<FnSymGetModuleInfo64>(g_api.dbg, "SymGetModuleInfo64");
    g_api.LoadModuleExW   = Proc<FnSymLoadModuleExW>(g_api.dbg, "SymLoadModuleExW");
    g_api.Cleanup         = Proc<FnSymCleanup>(g_api.dbg, "SymCleanup");
    if (!g_api.SetOptions || !g_api.InitializeW || !g_api.SetSearchPathW || !g_api.FromNameW || !g_api.ModuleBase64 || !g_api.ModuleInfo64 || !g_api.LoadModuleExW || !g_api.Cleanup) {
        SetErr(L"dbghelp.dll is missing required exports (error %lu)", ERROR_PROC_NOT_FOUND);
        if (error) *error = g_lastError; return false;
    }

    // SYMOPT_UNDNAME: undecorated names. SYMOPT_DEFERRED_LOADS: load a module's PDB only when a
    // symbol in it is requested. SYMOPT_EXACT_SYMBOLS: never accept an export-table match when a
    // private symbol was asked for. SYMOPT_FAIL_CRITICAL_ERRORS: no UI on download failure.
    g_api.SetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_EXACT_SYMBOLS | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (!g_api.InitializeW(GetCurrentProcess(), nullptr, FALSE)) {
        SetErr(L"SymInitialize failed, error %lu", GetLastError()); if (error) *error = g_lastError; return false;
    }
    // Downstream store (local cache) first, Microsoft symbol server as upstream.
    std::wstring search = L"srv*" + symbolCacheDir + L"*https://msdl.microsoft.com/download/symbols";
    if (!g_api.SetSearchPathW(GetCurrentProcess(), search.c_str())) {
        SetErr(L"SymSetSearchPath failed, error %lu", GetLastError()); if (error) *error = g_lastError; return false;
    }
    g_initialized = true;
    if (error) error->clear();
    return true;
}

void Shutdown() {
    if (g_initialized) {
        g_api.Cleanup(GetCurrentProcess());
        g_initialized = false;
    }
}

ResolveError Resolve(const wchar_t* moduleName, const char* symbolText, ResolvedSymbol& out) {
    out = {};
    if (!g_initialized) { g_lastError = L"not initialized"; return ResolveError::symInitFailed; }
    HMODULE mod = GetModuleHandleW(moduleName);
    if (!mod) { g_lastError = L"GetModuleHandle failed"; return ResolveError::symbolNotFound; }

    // We call SymInitialize with fInvadeProcess=FALSE, so dbghelp does not know about any module
    // until we register it. Registering is NOT idempotent in the sense one might expect: calling
    // SymLoadModuleExW again for an already-registered module returns 0 (not the base), so check
    // SymGetModuleInfo64 first. Registration is what triggers the PDB lookup/download.
    IMAGEHLP_MODULE64 mi0 = {}; mi0.SizeOfStruct = sizeof(mi0);
    if (!g_api.ModuleInfo64(GetCurrentProcess(), (DWORD64)mod, &mi0)) {
        wchar_t modPath[MAX_PATH];
        if (!GetModuleFileNameW(mod, modPath, MAX_PATH)) { g_lastError = L"GetModuleFileName failed"; return ResolveError::symbolNotFound; }
        if (!g_api.LoadModuleExW(GetCurrentProcess(), nullptr, modPath, nullptr, (DWORD64)mod, 0, nullptr, 0)) {
            wchar_t eb[300]; swprintf_s(eb, L"SymLoadModuleExW failed, error %lu", GetLastError());
            g_lastError = eb;
            return ResolveError::pdbDownloadFailed;
        }
    }

    // SymFromName takes the symbol text as it appears in the PDB. The undecorated prototype form
    // (e.g. "protected: static long __cdecl CFSFolder::_GetSize(class CFSFolder *,...)") is stable
    // across builds, unlike RVAs, and is what we ship.
    const int nameLen = (int)strlen(symbolText) + 1;
    std::wstring w(symbolText, symbolText + nameLen - 1);
    std::vector<BYTE> buf(sizeof(SYMBOL_INFOW) + (nameLen) * sizeof(wchar_t));
    SYMBOL_INFOW* si = (SYMBOL_INFOW*)buf.data();
    si->SizeOfStruct = sizeof(SYMBOL_INFOW);
    si->MaxNameLen = nameLen;

    if (!g_api.FromNameW(GetCurrentProcess(), w.c_str(), si)) {
        // Distinguish "no such symbol" from "module has no PDB at all" (download failure).
        IMAGEHLP_MODULE64 mi = {}; mi.SizeOfStruct = sizeof(mi);
        if (g_api.ModuleInfo64(GetCurrentProcess(), (DWORD64)mod, &mi) && mi.SymType == SymNone) {
            g_lastError = L"module has no symbols (PDB unavailable or download failed)";
            return ResolveError::pdbDownloadFailed;
        }
        wchar_t b[700]; swprintf_s(b, L"SymFromName failed, error %lu", GetLastError());
        g_lastError = b;
        return ResolveError::symbolNotFound;
    }
    DWORD64 modBase = g_api.ModuleBase64(GetCurrentProcess(), si->Address);
    if (modBase != (DWORD64)mod) {
        wchar_t b[300]; swprintf_s(b, L"symbol resolved into another module (0x%llX, expected 0x%llX)", (unsigned long long)modBase, (unsigned long long)mod);
        g_lastError = b;
        return ResolveError::symbolNotFound;
    }
    out.address = (void*)si->Address;
    out.rva = (DWORD)(si->Address - modBase);

    // Guard against resolving to a C++ EH funclet thunk (names like "X::f'::`1'::dtor$N" share the
    // prefix) or to a non-function: a real x64 function entry starts with a typical prologue.
    // 0x48 (REX.W) / 0x40-0x4F (push r16-r15 / REX) / 0x55 (push rbp) / 0x53 (push rbx) / 0x56 (push rsi)
    // / 0x57 (push rdi) / 0x41 (REX.B) / 0x4C (REX.WR) / 0xCC (int3 padding -> not a function).
    const BYTE* b = (const BYTE*)out.address;
    BYTE f = b[0];
    bool looksLikePrologue = (f == 0x48 || f == 0x4C || f == 0x55 || f == 0x53 || f == 0x56 || f == 0x57 ||
                              (f >= 0x40 && f <= 0x4F) || f == 0x8B || f == 0x88 || f == 0xB8);
    if (!looksLikePrologue) {
        wchar_t pb[200]; swprintf_s(pb, L"resolved address does not look like a function entry (first byte 0x%02X)", f);
        g_lastError = pb;
        out = {};
        return ResolveError::symbolNotFound;
    }
    return ResolveError::ok;
}

} // namespace symlite
