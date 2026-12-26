#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace hooks {

struct InstallReport {
    std::wstring error;
    std::vector<std::wstring> lines;
};

// Resolves the 5 target symbols via PDB and installs Detours hooks. Blocking: on first run for a
// given windows.storage.dll build this downloads ~26 MB from msdl. Call from a worker thread.
bool Install(const std::wstring& symbolCacheDir, InstallReport& report);

// How the Size column text is formatted. Read from FolderSizeHook.ini next to the DLL at install
// time (keys "FolderUnit" for folders and "FileUnit" for files under [FolderSize], default auto);
// reloadable with ReloadConfig().
enum class SizeUnit { kb, auto_ };    // kb: Explorer's native "N KB"; auto: "N KB / N.N MB / N.NN GB"
SizeUnit GetSizeUnit();               // folders
SizeUnit GetFileSizeUnit();           // files
void ReloadConfig();

void SetEnabled(bool on);
bool IsInstalled();

// Cumulative counters since the hooks were installed. Plain interlocked counters - safe to read
// from any thread, may be slightly inconsistent across fields.
struct Stats {
    long long getSizeCalls;     // _GetSize entered with vt == VT_EMPTY (a folder)
    long long cacheHits;
    long long cacheMisses;
    long long buildPathCalls;
    long long buildPathUs;      // cumulative time in BindToObject/SHGetIDListFromObject
    long long pipeQueries;
    long long pipeUs;           // cumulative time in the Everything pipe round-trip
    long long pipeErrors;
    long long notIndexed;       // UNC / network / non-NTFS / reparse point / non-path
    long long getItemPropertyCalls;  // _GetItemProperty hook entries (any key)
    long long reextractCalls;        // times we re-issued with kGipTypeExtract
    long long itemGetValueSizeCalls; // Item_GetValue entries asking for System.Size
    long long igvRetUi8;             // Item_GetValue(System.Size) returned VT_UI8
    long long igvRetBstr;            // Item_GetValue(System.Size) returned VT_BSTR (pre-formatted)
    long long igvRetOther;           // ... anything else (VT_EMPTY etc.)
    long long igvAccessMask;         // OR of every accessMode seen on a System.Size lookup
    long long fmtCalls;              // PSFormatForDisplayAlloc hook entries
    long long fmtAuto;               // ... folder sizes reformatted by us (FolderUnit=auto)
    long long fmtFileAuto;           // ... file sizes reformatted by us (FileUnit=auto)
};
Stats GetStats();

} // namespace hooks
