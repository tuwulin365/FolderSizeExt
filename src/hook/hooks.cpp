// Hook implementations. Everything in this file runs inside explorer.exe.
//
// Target: CFSFolder::_GetSize(CFSFolder* this, const ITEMID_CHILD* child, const IDFOLDER* idFolder,
//                            PROPVARIANT* pv). The original returns S_OK with pv->vt == VT_EMPTY for
// directories. We fill VT_UI8 with the size from Everything in that case.
//
// Companion hooks (needed for the value to actually surface in the details view):
//   CDefCollection::Item_GetValue    - remembers whether the current lookup is for System.Size
//   CDefCollection::_GetItemProperty - on a cache miss for System.Size, re-issues with kGipTypeExtract
//                                      so the request reaches CFSFolder::_GetSize instead of being
//                                      answered from WIN32_FIND_DATA (which has no folder size).
//   CRecursiveFolderOperation::Prepare / Do - marks the thread as being inside a recursive
//                                      operation (copy/delete dialogs); we must not query then.
#include "hooks.h"
#include "everything_pipe.h"
#include "path_utils.h"
#include "../common/symbol_resolver.h"
#include <detours.h>
#include <propkey.h>
#include <propsys.h>
#include <map>
#include <vector>
#include <string>

namespace hooks {

// ---- Types matching windows.storage.dll internals ----
using CFSFolder_GetSize_t = HRESULT(WINAPI*)(void* self, const ITEMID_CHILD* child, const void* idFolder, PROPVARIANT* pv);
using CDefCollection_Item_GetValue_t = HRESULT(WINAPI*)(void* self, const void* itemKey, int accessMode, const PROPERTYKEY& key, PROPVARIANT* pv, void* valueState);
using CDefCollection_GetItemProperty_t = HRESULT(WINAPI*)(void* self, void* itemStore, const void* itemKey, int gipType, const PROPERTYKEY& key, int* dirty, PROPVARIANT* pv);
using CRecursiveFolderOperation_Prepare_t = HRESULT(WINAPI*)(void* self);
using CRecursiveFolderOperation_Do_t = HRESULT(WINAPI*)(void* self);

static CFSFolder_GetSize_t g_origGetSize;
static CDefCollection_Item_GetValue_t g_origItemGetValue;
static CDefCollection_GetItemProperty_t g_origGetItemProperty;
static CRecursiveFolderOperation_Prepare_t g_origPrepare;
static CRecursiveFolderOperation_Do_t g_origDo;

// GIPTYPE value which makes _GetItemProperty extract the value if it isn't cached or the cached
// value is dirty (observed in Windows.Storage.pdb; same constant the Windhawk mod uses).
static const int kGipTypeExtract = 0;

// ---- State ----
static volatile LONG g_installed = 0;            // hooks are live
static volatile LONG g_enabled = 1;               // master switch (used if Everything is gone for a long time)
static thread_local bool t_inRecursiveOp;         // inside CRecursiveFolderOperation::Prepare/Do
static thread_local bool t_inSizeLookup;          // Item_GetValue is currently asking for System.Size
static thread_local bool t_inBuildPath;           // inside BuildChildPath (BindToObject may re-enter)
// The folder size we last handed out on this thread, so StrFormatKBSizeW can tell a folder's
// text apart from a file's (the formatter only sees the number).
static thread_local unsigned long long t_lastSizeValue = 0;
static thread_local DWORD t_lastSizeTick = 0;

// ---- Statistics (interlocked only; never a lock on the UI-thread hot path) ----
static Stats g_stats;

static inline LONG64 NowUs() {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return (LONG64)(c.QuadPart * 1000000LL / f.QuadPart);
}

Stats GetStats() {
    Stats s = {};
    s.getSizeCalls  = InterlockedCompareExchange64((volatile LONG64*)&g_stats.getSizeCalls, 0, 0);
    s.cacheHits     = InterlockedCompareExchange64((volatile LONG64*)&g_stats.cacheHits, 0, 0);
    s.cacheMisses   = InterlockedCompareExchange64((volatile LONG64*)&g_stats.cacheMisses, 0, 0);
    s.buildPathCalls= InterlockedCompareExchange64((volatile LONG64*)&g_stats.buildPathCalls, 0, 0);
    s.buildPathUs   = InterlockedCompareExchange64((volatile LONG64*)&g_stats.buildPathUs, 0, 0);
    s.pipeQueries   = InterlockedCompareExchange64((volatile LONG64*)&g_stats.pipeQueries, 0, 0);
    s.pipeUs        = InterlockedCompareExchange64((volatile LONG64*)&g_stats.pipeUs, 0, 0);
    s.pipeErrors    = InterlockedCompareExchange64((volatile LONG64*)&g_stats.pipeErrors, 0, 0);
    s.notIndexed    = InterlockedCompareExchange64((volatile LONG64*)&g_stats.notIndexed, 0, 0);
    s.getItemPropertyCalls  = InterlockedCompareExchange64((volatile LONG64*)&g_stats.getItemPropertyCalls, 0, 0);
    s.reextractCalls        = InterlockedCompareExchange64((volatile LONG64*)&g_stats.reextractCalls, 0, 0);
    s.itemGetValueSizeCalls = InterlockedCompareExchange64((volatile LONG64*)&g_stats.itemGetValueSizeCalls, 0, 0);
    s.igvRetUi8      = InterlockedCompareExchange64((volatile LONG64*)&g_stats.igvRetUi8, 0, 0);
    s.igvRetBstr     = InterlockedCompareExchange64((volatile LONG64*)&g_stats.igvRetBstr, 0, 0);
    s.igvRetOther    = InterlockedCompareExchange64((volatile LONG64*)&g_stats.igvRetOther, 0, 0);
    s.igvAccessMask  = InterlockedCompareExchange64((volatile LONG64*)&g_stats.igvAccessMask, 0, 0);
    s.fmtCalls       = InterlockedCompareExchange64((volatile LONG64*)&g_stats.fmtCalls, 0, 0);
    s.fmtAuto        = InterlockedCompareExchange64((volatile LONG64*)&g_stats.fmtAuto, 0, 0);
    s.fmtFileAuto    = InterlockedCompareExchange64((volatile LONG64*)&g_stats.fmtFileAuto, 0, 0);
    return s;
}

// Per-enumeration cache: (parent folder, child PIDL bytes) -> optional size. Lives on the UI thread
// that enumerates. Each entry carries its own TTL: a hit is short-lived (folder contents change), a
// NOT_FOUND is short (new folders enter Everything's index within seconds), while "not indexed at
// all" (network / non-NTFS / reparse point) is long - re-probing those means hitting a network share.
//
// Child PIDLs are relative to their parent folder, so the same bytes can denote different folders
// under a different parent: the parent CFSFolder pointer is part of the key. Explorer reuses one UI
// thread for several windows, so the cache is NOT flushed on folder switch - entries just expire.
struct CacheEntry { void* folder; std::vector<BYTE> pidl; unsigned long long size; bool has; DWORD tick; DWORD ttl; };
static thread_local std::vector<CacheEntry> t_cache;
static const DWORD kCacheHitTtlMs      = 1000;   // valid size
static const DWORD kCacheNotFoundTtlMs = 5000;   // Everything answered 404
static const DWORD kCacheNotIndexedTtlMs = 60000; // UNC / network / non-NTFS / reparse point / not a path

static void CacheSweep() {
    DWORD now = GetTickCount();
    if (t_cache.empty()) return;
    // Drop entries older than their own TTL; cheap because the cache is small (visible rows).
    for (size_t i = 0; i < t_cache.size();) {
        if (now - t_cache[i].tick > t_cache[i].ttl) t_cache.erase(t_cache.begin() + i); else ++i;
    }
}

static const CacheEntry* CacheFind(void* folder, const ITEMID_CHILD* child) {
    if (!child) return nullptr;
    size_t cb = child->mkid.cb;
    if (cb == 0 || cb > 2048) return nullptr;
    for (auto& e : t_cache) {
        if (e.folder == folder && e.pidl.size() == cb && memcmp(e.pidl.data(), child, cb) == 0) return &e;
    }
    return nullptr;
}

static void CachePut(void* folder, const ITEMID_CHILD* child, unsigned long long size, bool has, DWORD ttl) {
    if (!child) return;
    size_t cb = child->mkid.cb;
    if (cb == 0 || cb > 2048) return;
    if (t_cache.size() > 4096) t_cache.clear();
    CacheEntry e; e.folder = folder; e.pidl.assign((const BYTE*)child, (const BYTE*)child + cb);
    e.size = size; e.has = has; e.tick = GetTickCount(); e.ttl = ttl;
    t_cache.push_back(std::move(e));
}

// ---- The core hook ----
static HRESULT WINAPI Hook_CFSFolder_GetSize(void* self, const ITEMID_CHILD* child, const void* idFolder, PROPVARIANT* pv) {
    HRESULT hr = g_origGetSize(self, child, idFolder, pv);
    if (!g_installed || !g_enabled) return hr;
    if (hr != S_OK || !pv || pv->vt != VT_EMPTY) return hr;      // files and errors: untouched
    if (t_inRecursiveOp) return hr;                              // copy/delete dialogs: stay out
    if (t_inBuildPath) return hr;                                // nested call from BindToObject below
    if (!child) return hr;
    InterlockedIncrement64(&g_stats.getSizeCalls);

    // Cache hit?
    CacheSweep();
    if (const CacheEntry* e = CacheFind(self, child)) {
        InterlockedIncrement64(&g_stats.cacheHits);
        if (e->has) { pv->uhVal.QuadPart = e->size; pv->vt = VT_UI8; t_lastSizeValue = e->size; t_lastSizeTick = GetTickCount(); }
        return S_OK;
    }
    InterlockedIncrement64(&g_stats.cacheMisses);

    // Build the filesystem path of this child. BindToObject/SHGetPathFromIDListEx are documented
    // shell APIs; binding may itself query properties of the child, hence the t_inBuildPath guard.
    std::wstring path;
    LONG64 t0 = NowUs();
    t_inBuildPath = true;
    bool ok = paths::BuildChildPath(self, child, path);
    t_inBuildPath = false;
    InterlockedIncrement64(&g_stats.buildPathCalls);
    InterlockedAdd64(&g_stats.buildPathUs, NowUs() - t0);
    if (!ok) { InterlockedIncrement64(&g_stats.notIndexed); CachePut(self, child, 0, false, kCacheNotIndexedTtlMs); return hr; }   // not a filesystem path

    paths::Probe p = paths::Classify(path);
    if (p != paths::Probe::indexed) { InterlockedIncrement64(&g_stats.notIndexed); CachePut(self, child, 0, false, kCacheNotIndexedTtlMs); return hr; }

    unsigned long long size = 0;
    t0 = NowUs();
    everything::QueryResult qr = everything::GetFolderSize(path, size);
    InterlockedIncrement64(&g_stats.pipeQueries);
    InterlockedAdd64(&g_stats.pipeUs, NowUs() - t0);
    switch (qr) {
        case everything::QueryResult::ok:
            pv->uhVal.QuadPart = size; pv->vt = VT_UI8;
            t_lastSizeValue = size; t_lastSizeTick = GetTickCount();
            CachePut(self, child, size, true, kCacheHitTtlMs);
            return S_OK;
        case everything::QueryResult::notFound:
            CachePut(self, child, 0, false, kCacheNotFoundTtlMs);   // new folders enter the index within seconds
            return hr;
        case everything::QueryResult::notRunning:
            // Do NOT cache: if Everything starts later, the next refresh should succeed.
            return hr;
        case everything::QueryResult::error:
        default:
            // Transient (pipe busy, IO). Retry soon rather than pinning a blank for a minute.
            InterlockedIncrement64(&g_stats.pipeErrors);
            CachePut(self, child, 0, false, kCacheNotFoundTtlMs);
            return hr;
    }
}

// ---- Companion hooks ----
static HRESULT WINAPI Hook_CDefCollection_ItemGetValue(void* self, const void* itemKey, int accessMode, const PROPERTYKEY& key, PROPVARIANT* pv, void* valueState) {
    bool prev = t_inSizeLookup;
    t_inSizeLookup = IsEqualPropertyKey(key, PKEY_Size);
    if (t_inSizeLookup) {
        InterlockedIncrement64(&g_stats.itemGetValueSizeCalls);
        InterlockedOr64((volatile LONG64*)&g_stats.igvAccessMask, (LONG64)(unsigned int)accessMode);
    }
    HRESULT hr = g_origItemGetValue(self, itemKey, accessMode, key, pv, valueState);
    if (t_inSizeLookup && SUCCEEDED(hr) && pv) {
        if (pv->vt == VT_UI8 || pv->vt == VT_UI4)      InterlockedIncrement64(&g_stats.igvRetUi8);
        else if (pv->vt == VT_BSTR)                    InterlockedIncrement64(&g_stats.igvRetBstr);
        else                                           InterlockedIncrement64(&g_stats.igvRetOther);
    }
    t_inSizeLookup = prev;
    return hr;
}

static HRESULT WINAPI Hook_CDefCollection_GetItemProperty(void* self, void* itemStore, const void* itemKey, int gipType, const PROPERTYKEY& key, int* dirty, PROPVARIANT* pv) {
    HRESULT hr = g_origGetItemProperty(self, itemStore, itemKey, gipType, key, dirty, pv);
    // When Item_GetValue only looks up the cached size, on a cache miss it takes the size from the
    // item's WIN32_FIND_DATA, which has no size for folders. Extract the size instead, which goes
    // through CFSFolder::_GetSize. Conditions mirror the Windhawk mod exactly:
    //   caller is in a System.Size lookup, this call was NOT already an extract, the call failed or
    //   reported the value dirty, and the key is System.Size.
    InterlockedIncrement64(&g_stats.getItemPropertyCalls);
    if (g_installed && g_enabled && !t_inRecursiveOp && t_inSizeLookup &&
        gipType != kGipTypeExtract && IsEqualPropertyKey(key, PKEY_Size) &&
        (FAILED(hr) || (dirty && *dirty))) {
        InterlockedIncrement64(&g_stats.reextractCalls);
        PropVariantClear(pv);
        HRESULT hr2 = g_origGetItemProperty(self, itemStore, itemKey, kGipTypeExtract, key, nullptr, pv);
        if (SUCCEEDED(hr2)) { if (dirty) *dirty = 0; return hr2; }
    }
    return hr;
}

static HRESULT WINAPI Hook_CRecursiveFolderOperation_Prepare(void* self) {
    t_inRecursiveOp = true;
    HRESULT hr = g_origPrepare(self);
    t_inRecursiveOp = false;
    return hr;
}

static HRESULT WINAPI Hook_CRecursiveFolderOperation_Do(void* self) {
    t_inRecursiveOp = true;
    HRESULT hr = g_origDo(self);
    t_inRecursiveOp = false;
    return hr;
}

// ---- Size text formatting (FolderSizeHook.ini: FolderUnit / FileUnit = kb|auto; default auto) ----
//
// Explorer's Details view turns a VT_UI8 size into text through the property system:
// IPropertyDescription::FormatValue -> propsys!PSFormatForDisplayAlloc with PDFF_ALWAYSKB for the
// Size column - verified byte-for-byte ("583 KB", "3,667,788 KB", "0 KB"). Sorting uses the numeric
// VT_UI8 (measured: Item_GetValue returns VT_UI8 only, never a string), so replacing the text is
// purely cosmetic. The formatter only sees the PROPVARIANT, so for folders we remember the value
// we just handed out on this thread and match it (the UI thread formats a row right after asking
// for its value; a 50 ms same-thread window is a safe discriminator). Files are everything else.
using PSFormatForDisplayAlloc_t = HRESULT (WINAPI*)(REFPROPERTYKEY, REFPROPVARIANT, PROPDESC_FORMAT_FLAGS, PWSTR*);
static PSFormatForDisplayAlloc_t g_origFormatAlloc;
static volatile LONG g_sizeUnitAuto = 0;      // SizeUnit::auto_ for folders
static volatile LONG g_fileSizeUnitAuto = 0;  // SizeUnit::auto_ for files

static std::wstring SelfDirW() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&SelfDirW, &self);
    wchar_t p[MAX_PATH]; GetModuleFileNameW(self, p, MAX_PATH);
    std::wstring s = p; return s.substr(0, s.find_last_of(L'\\'));
}

// Default "auto" when the key is missing: a brand-new install ships FolderUnit=auto in the ini, and an
// ini from an older version (which only had "Unit=") deliberately gets the new default as well.
static bool IniIsAuto(const wchar_t* key) {
    std::wstring ini = SelfDirW() + L"\\FolderSizeHook.ini";
    wchar_t v[32] = L"";
    GetPrivateProfileStringW(L"FolderSize", key, L"auto", v, 32, ini.c_str());
    return _wcsicmp(v, L"auto") == 0 || _wcsicmp(v, L"mb") == 0 || _wcsicmp(v, L"gb") == 0;
}

void ReloadConfig() {
    // The hooks never read the .ini; values are cached in the two interlocked flags.
    InterlockedExchange(&g_sizeUnitAuto, IniIsAuto(L"FolderUnit") ? 1 : 0);
    InterlockedExchange(&g_fileSizeUnitAuto, IniIsAuto(L"FileUnit") ? 1 : 0);
}

SizeUnit GetSizeUnit() { return g_sizeUnitAuto ? SizeUnit::auto_ : SizeUnit::kb; }
SizeUnit GetFileSizeUnit() { return g_fileSizeUnitAuto ? SizeUnit::auto_ : SizeUnit::kb; }

// Size text in "auto" mode. Below 1 MB keep Explorer's own text (integer KB, locale separator).
// From 1 MB up, use the property system's own PDFF_DEFAULT formatting ("3.49 GB", "1.00 TB") - it
// honours the user's locale for the decimal separator and is what every other Windows UI shows.
static HRESULT FormatSizeAuto(const PROPVARIANT& pv, PWSTR* out) {
    unsigned long long bytes = pv.uhVal.QuadPart;
    if (bytes < 1024ULL * 1024) return g_origFormatAlloc(PKEY_Size, pv, PDFF_ALWAYSKB, out);
    return g_origFormatAlloc(PKEY_Size, pv, PDFF_DEFAULT, out);
}

static HRESULT WINAPI Hook_PSFormatForDisplayAlloc(REFPROPERTYKEY key, REFPROPVARIANT pv, PROPDESC_FORMAT_FLAGS flags, PWSTR* out) {
    InterlockedIncrement64(&g_stats.fmtCalls);
    // Only the Size column, only numbers, and only the always-KB presentation Explorer asks for.
    if (g_installed && g_enabled && out && pv.vt == VT_UI8 && pv.uhVal.QuadPart > 0 &&
        IsEqualPropertyKey(key, PKEY_Size) && (flags & PDFF_ALWAYSKB)) {
        // Folder: the value we just returned from _GetSize on this thread. File: everything else.
        bool isFolder = pv.uhVal.QuadPart == t_lastSizeValue && GetTickCount() - t_lastSizeTick < 50;
        if (isFolder ? g_sizeUnitAuto : g_fileSizeUnitAuto) {
            HRESULT hr = FormatSizeAuto(pv, out);
            if (SUCCEEDED(hr)) {
                if (isFolder) InterlockedIncrement64(&g_stats.fmtAuto); else InterlockedIncrement64(&g_stats.fmtFileAuto);
                return hr;
            }
        }
    }
    return g_origFormatAlloc(key, pv, flags, out);
}

// ---- Installation ----
struct Target { const char* name; void** orig; void* hook; bool required; };

static Target g_targets[] = {
    { "CFSFolder::_GetSize",                     (void**)&g_origGetSize,          (void*)Hook_CFSFolder_GetSize,             true  },
    { "CDefCollection::Item_GetValue",           (void**)&g_origItemGetValue,     (void*)Hook_CDefCollection_ItemGetValue,    false },
    { "CDefCollection::_GetItemProperty",        (void**)&g_origGetItemProperty,  (void*)Hook_CDefCollection_GetItemProperty, false },
    { "CRecursiveFolderOperation::Prepare",      (void**)&g_origPrepare,          (void*)Hook_CRecursiveFolderOperation_Prepare, false },
    { "CRecursiveFolderOperation::Do",           (void**)&g_origDo,               (void*)Hook_CRecursiveFolderOperation_Do,    false },
};

bool Install(const std::wstring& symbolCacheDir, InstallReport& report) {
    report = {};
    std::wstring err;
    if (!symlite::Initialize(symbolCacheDir, &err)) {
        report.error = L"dbghelp init: " + err;
        return false;
    }
    // Resolve everything first so we never attach partial hooks.
    void* addrs[_countof(g_targets)] = {};
    for (size_t i = 0; i < _countof(g_targets); i++) {
        symlite::ResolvedSymbol rs;
        symlite::ResolveError e = symlite::Resolve(L"windows.storage.dll", g_targets[i].name, rs);
        if (e == symlite::ResolveError::ok) {
            addrs[i] = rs.address;
        } else {
            wchar_t line[600];
            swprintf_s(line, L"[%ls] %hs -> %d %s", g_targets[i].required ? L"required" : L"optional", g_targets[i].name, (int)e, symlite::LastErrorText().c_str());
            report.lines.push_back(line);
            if (g_targets[i].required) { report.error = L"required symbol not resolved"; return false; }
        }
    }
    // PSFormatForDisplayAlloc is a documented propsys export: no PDB needed. Optional - if it is
    // missing (impossible on Win10, but be defensive) the column simply keeps Explorer's "N KB".
    HMODULE propsys = GetModuleHandleW(L"propsys.dll");
    g_origFormatAlloc = propsys ? (PSFormatForDisplayAlloc_t)GetProcAddress(propsys, "PSFormatForDisplayAlloc") : nullptr;

    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    bool anyFailed = false;
    for (size_t i = 0; i < _countof(g_targets); i++) {
        if (!addrs[i]) continue;
        *g_targets[i].orig = addrs[i];
        if (DetourAttach(g_targets[i].orig, g_targets[i].hook) != NO_ERROR) {
            anyFailed = true;
            wchar_t line[300]; swprintf_s(line, L"DetourAttach failed: %hs", g_targets[i].name); report.lines.push_back(line);
        }
    }
    if (g_origFormatAlloc) {
        if (DetourAttach(&(void*&)g_origFormatAlloc, (void*)Hook_PSFormatForDisplayAlloc) != NO_ERROR) {
            g_origFormatAlloc = nullptr;
            report.lines.push_back(L"DetourAttach failed: PSFormatForDisplayAlloc (unit option unavailable)");
        }
    } else {
        report.lines.push_back(L"PSFormatForDisplayAlloc not found (unit option unavailable)");
    }
    LONG tx = DetourTransactionCommit();
    if (tx != NO_ERROR || anyFailed) {
        // Nothing is attached if the transaction failed as a whole; if individual attaches failed
        // inside a committed transaction, the others ARE live, which is unsafe for the required one.
        report.error = L"Detours transaction failed";
        return false;
    }
    InterlockedExchange(&g_installed, 1);
    ReloadConfig();
    {
        wchar_t line[200];
        swprintf_s(line, L"unit: folders %ls, files %ls",
                   GetSizeUnit() == SizeUnit::auto_ ? L"auto (KB/MB/GB)" : L"kb (Explorer native)",
                   GetFileSizeUnit() == SizeUnit::auto_ ? L"auto (KB/MB/GB)" : L"kb (Explorer native)");
        report.lines.push_back(line);
    }
    report.lines.push_back(L"hooks installed");
    return true;
}

void SetEnabled(bool on) { InterlockedExchange(&g_enabled, on ? 1 : 0); }
bool IsInstalled() { return g_installed != 0; }

} // namespace hooks
