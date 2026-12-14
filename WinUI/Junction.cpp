#include "corepch.h"
#include "Junction.h"

#include <winioctl.h>

#include <string>
#include <vector>

// REPARSE_DATA_BUFFER (variante MountPoint) no esta en los encabezados de modo usuario.
struct MountPointReparseBuffer {
    DWORD ReparseTag;
    WORD ReparseDataLength;
    WORD Reserved;
    WORD SubstituteNameOffset;
    WORD SubstituteNameLength;
    WORD PrintNameOffset;
    WORD PrintNameLength;
    WCHAR PathBuffer[1];
};
static constexpr size_t kMountPointHeader = offsetof(MountPointReparseBuffer, PathBuffer);  // 16
static constexpr size_t kReparseHeader = offsetof(MountPointReparseBuffer, SubstituteNameOffset);  // 8

namespace {

struct Stat {
    DWORD attrs = 0;
    DWORD tag = 0;
    uint64_t size = 0;
};

// Datos de p sin seguirlo si es un enlace (FindFirstFile describe la entrada misma).
bool statNoFollow(const fs::path& p, Stat& st) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(p.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    st.attrs = fd.dwFileAttributes;
    st.tag = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ? fd.dwReserved0 : 0;
    st.size = (uint64_t(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
    return true;
}

// Union o enlace simbolico ("sustituto de nombre"). Los marcadores de OneDrive y similares no lo son:
// son carpetas/archivos de verdad y se recorren normalmente.
bool isLink(const Stat& st) {
    return (st.attrs & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(st.tag);
}

struct Entry {
    fs::path path;
    Stat st;
};

std::vector<Entry> listDir(const fs::path& dir) {
    std::vector<Entry> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((dir / L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        Entry e;
        e.path = dir / fd.cFileName;
        e.st.attrs = fd.dwFileAttributes;
        e.st.tag = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ? fd.dwReserved0 : 0;
        e.st.size = (uint64_t(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        out.push_back(std::move(e));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

bool removeEntry(const fs::path& p, const Stat& st) {
    if (st.attrs & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(p.c_str(), st.attrs & ~FILE_ATTRIBUTE_READONLY);
    if (isLink(st))  // solo el enlace; su destino no se toca
        return (st.attrs & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(p.c_str()) : DeleteFileW(p.c_str());
    if (!(st.attrs & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileW(p.c_str());
    bool ok = true;
    for (auto& e : listDir(p)) ok = removeEntry(e.path, e.st) && ok;
    return ok && RemoveDirectoryW(p.c_str());
}

bool walk(const fs::path& dir, const std::function<bool(const fs::path&, const Stat&)>& fn) {
    for (auto& e : listDir(dir)) {
        if (isLink(e.st)) continue;
        if (e.st.attrs & FILE_ATTRIBUTE_DIRECTORY) {
            if (!walk(e.path, fn)) return false;
        } else if (!fn(e.path, e.st)) {
            return false;
        }
    }
    return true;
}

HANDLE openReparse(const fs::path& p, DWORD access) {
    return CreateFileW(p.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
}

}  // namespace

bool isReparsePoint(const fs::path& p) {
    Stat st;
    return statNoFollow(p, st) && isLink(st);
}

bool createJunction(const fs::path& link, const fs::path& target) {
    std::error_code ec;
    fs::path abs = fs::absolute(target, ec).lexically_normal();
    if (ec || !fs::is_directory(abs, ec)) return false;
    std::wstring t = abs.wstring();
    while (t.size() > 3 && (t.back() == L'\\' || t.back() == L'/')) t.pop_back();
    if (t.rfind(L"\\\\?\\", 0) == 0) t.erase(0, 4);
    std::wstring subst = L"\\??\\" + t;

    bool created = false;
    Stat st;
    if (statNoFollow(link, st)) {
        // Solo una carpeta normal y vacia puede volverse union.
        if (isLink(st) || !(st.attrs & FILE_ATTRIBUTE_DIRECTORY) || !listDir(link).empty()) return false;
    } else {
        if (!CreateDirectoryW(link.c_str(), nullptr)) return false;
        created = true;
    }

    size_t substBytes = subst.size() * sizeof(wchar_t);
    size_t printBytes = t.size() * sizeof(wchar_t);
    size_t pathBytes = substBytes + sizeof(wchar_t) + printBytes + sizeof(wchar_t);
    std::vector<BYTE> buf(kMountPointHeader + pathBytes, 0);
    auto* r = reinterpret_cast<MountPointReparseBuffer*>(buf.data());
    r->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
    r->ReparseDataLength = WORD(kMountPointHeader - kReparseHeader + pathBytes);
    r->SubstituteNameOffset = 0;
    r->SubstituteNameLength = WORD(substBytes);
    r->PrintNameOffset = WORD(substBytes + sizeof(wchar_t));
    r->PrintNameLength = WORD(printBytes);
    memcpy(r->PathBuffer, subst.c_str(), substBytes);
    memcpy(reinterpret_cast<BYTE*>(r->PathBuffer) + r->PrintNameOffset, t.c_str(), printBytes);

    bool ok = false;
    HANDLE h = openReparse(link, GENERIC_WRITE);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD ret = 0;
        ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buf.data(), DWORD(buf.size()), nullptr, 0, &ret, nullptr);
        CloseHandle(h);
    }
    if (!ok && created) RemoveDirectoryW(link.c_str());
    return ok;
}

std::optional<fs::path> junctionTarget(const fs::path& link) {
    Stat st;
    if (!statNoFollow(link, st) || !(st.attrs & FILE_ATTRIBUTE_DIRECTORY) || st.tag != IO_REPARSE_TAG_MOUNT_POINT)
        return std::nullopt;
    HANDLE h = openReparse(link, FILE_READ_ATTRIBUTES);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    std::vector<BYTE> buf(MAXIMUM_REPARSE_DATA_BUFFER_SIZE, 0);
    DWORD ret = 0;
    BOOL ok = DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, nullptr, 0, buf.data(), DWORD(buf.size()), &ret, nullptr);
    CloseHandle(h);
    if (!ok || ret < kMountPointHeader) return std::nullopt;
    auto* r = reinterpret_cast<const MountPointReparseBuffer*>(buf.data());
    if (r->ReparseTag != IO_REPARSE_TAG_MOUNT_POINT) return std::nullopt;
    if (kMountPointHeader + size_t(r->SubstituteNameOffset) + r->SubstituteNameLength > ret) return std::nullopt;
    std::wstring s(reinterpret_cast<const wchar_t*>(reinterpret_cast<const BYTE*>(r->PathBuffer) + r->SubstituteNameOffset),
                   r->SubstituteNameLength / sizeof(wchar_t));
    if (s.rfind(L"\\??\\", 0) == 0) s.erase(0, 4);
    if (s.empty()) return std::nullopt;
    return fs::path(s);
}

bool removeJunction(const fs::path& link) {
    if (!junctionTarget(link)) return false;
    return RemoveDirectoryW(link.c_str()) != 0;  // quita la union; el destino queda intacto
}

bool removeTreeNoFollow(const fs::path& dir) {
    Stat st;
    if (!statNoFollow(dir, st)) {
        DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
    }
    return removeEntry(dir, st);
}

void forEachFileNoFollow(const fs::path& dir, const std::function<bool(const fs::path&)>& fn) {
    if (isReparsePoint(dir)) return;
    walk(dir, [&](const fs::path& p, const Stat&) { return fn(p); });
}

uint64_t treeSizeNoFollow(const fs::path& dir) {
    uint64_t total = 0;
    if (isReparsePoint(dir)) return 0;
    walk(dir, [&](const fs::path&, const Stat& st) {
        total += st.size;
        return true;
    });
    return total;
}
