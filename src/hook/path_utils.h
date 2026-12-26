// Path helpers: turn a child PIDL inside a CFSFolder into a filesystem path, and classify
// paths that Everything cannot answer (non-indexed volumes, UNC, reparse points).
#pragma once
#include <windows.h>
#include <shlobj.h>
#include <string>

namespace paths {

enum class Probe {
    indexed,        // local fixed NTFS volume -> ask Everything
    notIndexed,     // UNC / network / removable / unknown drive type -> skip
    reparsePoint,   // directory entry is a junction/symlink -> skip (Everything reports 0 for these)
    invalid,
};

// Binds to the child folder described by `child` under the CFSFolder instance `cfsFolder`
// (which is an IShellFolder) and converts its absolute PIDL to a filesystem path.
// Returns false (and clears `out`) for non-filesystem items.
bool BuildChildPath(void* cfsFolder, const ITEMID_CHILD* child, std::wstring& out);

// Classifies `path` for querying.
Probe Classify(const std::wstring& path);

} // namespace paths
