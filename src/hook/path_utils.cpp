#include "path_utils.h"
#include <shlwapi.h>

#pragma comment(lib, "shlwapi.lib")

namespace paths {

bool BuildChildPath(void* cfsFolder, const ITEMID_CHILD* child, std::wstring& out) {
    out.clear();
    if (!cfsFolder || !child) return false;
    // Proven approach (same as the Windhawk mod): bind to the child folder, ask the shell for its
    // absolute PIDL, then convert to a filesystem path. GetDisplayNameOf on the parent would also
    // work for plain folders but fails for some item kinds; BindToObject is the general path.
    IShellFolder2* parent = nullptr;
    if (FAILED(((IUnknown*)cfsFolder)->QueryInterface(IID_PPV_ARGS(&parent))) || !parent) return false;
    IShellFolder2* childFolder = nullptr;
    HRESULT hr = parent->BindToObject(child, nullptr, IID_PPV_ARGS(&childFolder));
    parent->Release();
    if (FAILED(hr) || !childFolder) return false;
    LPITEMIDLIST pidl = nullptr;
    hr = SHGetIDListFromObject(childFolder, &pidl);
    childFolder->Release();
    if (FAILED(hr) || !pidl) return false;
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        if (SHGetPathFromIDListEx(pidl, &buf[0], (DWORD)buf.size(), GPFIDL_DEFAULT)) break;
        if (buf.size() >= 32767 + 256) { CoTaskMemFree(pidl); return false; }
        buf.resize(buf.size() * 2);
    }
    CoTaskMemFree(pidl);
    out.assign(buf.c_str());
    // Strip the \\?\ prefix SHGetPathFromIDListEx may add for long paths; Everything wants X:\... .
    if (out.rfind(L"\\\\?\\", 0) == 0) out.erase(0, 4);
    // Only plain drive paths are indexed: "X:\...". Reject UNC, shell: URIs, ::{CLSID}.
    if (out.size() < 3 || out[1] != L':' || out[2] != L'\\') { out.clear(); return false; }
    return true;
}

Probe Classify(const std::wstring& path) {
    if (path.empty()) return Probe::invalid;
    // Reparse points (junctions, symlinks, OneDrive placeholders): Everything reports 0 for these,
    // which would mislead. Show nothing instead.
    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return Probe::invalid;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return Probe::reparsePoint;
    // Only local fixed NTFS volumes are indexed by Everything's MFT reader.
    wchar_t root[4] = { path[0], L':', L'\\', 0 };
    if (GetDriveTypeW(root) != DRIVE_FIXED) return Probe::notIndexed;
    wchar_t fs[16];
    if (!GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, fs, 16)) return Probe::notIndexed;
    if (_wcsicmp(fs, L"NTFS") != 0) return Probe::notIndexed;
    return Probe::indexed;
}

} // namespace paths
