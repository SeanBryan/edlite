// SPDX-License-Identifier: GPL-3.0-only

#include "FileStorage.h"

#include <wx/file.h>
#include <wx/filename.h>
#include <wx/log.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <wx/msw/wrapwin.h>
#include <aclapi.h>
#include <fcntl.h>
#include <io.h>
#include <objbase.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/fs.h>
#include <linux/magic.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <sys/xattr.h>
#elif defined(__APPLE__)
#include <sys/acl.h>
#include <sys/mount.h>
#endif
#endif

namespace edlite {
namespace {

namespace fs = std::filesystem;

fs::path NativePath(const wxString& path)
{
#ifdef _WIN32
    return fs::path(path.ToStdWstring());
#else
    const auto utf8 = path.utf8_str();
    return utf8.data() ? fs::u8path(utf8.data()) : fs::path();
#endif
}

wxString DisplayPath(const fs::path& path)
{
#ifdef _WIN32
    return wxString(path.native());
#else
    return wxString::FromUTF8(path.native().c_str());
#endif
}

bool HasNoLinks(const fs::path& absolute)
{
    fs::path prefix = absolute.root_path();
    for (const auto& component : absolute.relative_path()) {
        if (component == "..")
            return false;
        prefix /= component;
        std::error_code failure;
        const auto status = fs::symlink_status(prefix, failure);
        if (failure || fs::is_symlink(status))
            return false;
#ifdef _WIN32
        const DWORD attributes = GetFileAttributesW(prefix.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
#endif
    }
    return true;
}

std::optional<fs::path> ResolveTarget(const wxString& path, wxString& error, bool allowSymlinks = true)
{
    const auto native = NativePath(path);
    if (native.empty() || path.find('\0') != wxString::npos) {
        error = "The file path is invalid.";
        return std::nullopt;
    }
    std::error_code failure;
    const fs::path source = fs::absolute(native, failure);
    if (!failure) {
        if (!allowSymlinks) {
            if (HasNoLinks(source))
                return source.lexically_normal();
            error = "The search path contains an unavailable file or symbolic link.";
            return std::nullopt;
        }
        const fs::path resolved = fs::canonical(source, failure);
        if (!failure)
            return resolved;

        // Resolve the parent for a new file. A dangling symlink must not become
        // a regular file simply because the existing target is unavailable.
        if (failure == std::errc::no_such_file_or_directory) {
            const auto status = fs::symlink_status(source, failure);
            if (status.type() == fs::file_type::not_found) {
                const fs::path parent = fs::canonical(source.parent_path(), failure);
                if (!failure && !source.filename().empty())
                    return parent / source.filename();
            }
            if (fs::is_symlink(status)) {
                error = "The symbolic link target is unavailable.";
                return std::nullopt;
            }
        }
    }
    error = "The path or its parent directory is unavailable.";
    return std::nullopt;
}

#ifdef _WIN32
struct CurrentUser {
    TOKEN_USER info{};
    BYTE sidSpace[SECURITY_MAX_SID_SIZE]{};

    PSID Sid()
    {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return nullptr;
        DWORD size = 0;
        const bool ok = GetTokenInformation(token, TokenUser, this, sizeof(*this), &size);
        CloseHandle(token);
        return ok ? info.User.Sid : nullptr;
    }
};

std::int64_t FileTimeValue(FILETIME time)
{
    return static_cast<std::int64_t>((static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime);
}

bool ReadRevision(HANDLE file, FileRevision& revision)
{
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO times{};
    if (GetFileType(file) != FILE_TYPE_DISK
        || !GetFileInformationByHandle(file, &info)
        || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return false;
    revision.exists = true;
    revision.volume = info.dwVolumeSerialNumber;
    revision.identity = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
    revision.size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    revision.links = info.nNumberOfLinks;
    if (GetFileInformationByHandleEx(file, FileBasicInfo, &times, sizeof(times))) {
        revision.modified = times.LastWriteTime.QuadPart;
        revision.changed = times.ChangeTime.QuadPart;
    } else {
        revision.modified = FileTimeValue(info.ftLastWriteTime);
        revision.changed = FileTimeValue(info.ftCreationTime);
    }
    return true;
}

bool HasPrivateDacl(HANDLE file, PSID user, bool allowLegacy = false)
{
    PSID owner = nullptr;
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!user || GetSecurityInfo(file, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                        &owner, nullptr, &acl, nullptr, &descriptor) != ERROR_SUCCESS)
        return false;

    SECURITY_DESCRIPTOR_CONTROL control{};
    DWORD revision = 0;
    void* entry = nullptr;
    bool matches = owner && EqualSid(owner, user) && acl && acl->AceCount != 0;
    if (!allowLegacy)
        matches = matches && acl->AceCount == 1
            && GetSecurityDescriptorControl(descriptor, &control, &revision) && (control & SE_DACL_PROTECTED);
    for (WORD i = 0; matches && i < acl->AceCount; ++i) {
        if (!GetAce(acl, i, &entry)) {
            matches = false;
            break;
        }
        const auto* header = static_cast<ACE_HEADER*>(entry);
        if (allowLegacy && header->AceType == ACCESS_DENIED_ACE_TYPE)
            continue;
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) {
            matches = false;
            break;
        }
        auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(entry);
        PSID sid = &ace->SidStart;
        // Existing AppData directories may also grant access to Windows and local administrators.
        matches = allowLegacy ? (EqualSid(sid, user) || IsWellKnownSid(sid, WinLocalSystemSid)
                                  || IsWellKnownSid(sid, WinBuiltinAdministratorsSid))
                              : (ace->Header.AceFlags == 0 && ace->Mask == FILE_ALL_ACCESS && EqualSid(sid, user));
    }
    LocalFree(descriptor);
    return matches;
}

struct PrivateSecurity {
    struct {
        ACL header;
        ACCESS_ALLOWED_ACE entry;
        BYTE sidSpace[SECURITY_MAX_SID_SIZE];
    } acl{};
    SECURITY_DESCRIPTOR descriptor{};
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), &descriptor, FALSE};

    bool Initialize(PSID sid)
    {
        return sid && InitializeAcl(&acl.header, sizeof(acl), ACL_REVISION)
            && AddAccessAllowedAce(&acl.header, ACL_REVISION, FILE_ALL_ACCESS, sid)
            && InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION)
            && SetSecurityDescriptorOwner(&descriptor, sid, FALSE)
            && SetSecurityDescriptorDacl(&descriptor, TRUE, &acl.header, FALSE)
            && SetSecurityDescriptorControl(&descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED);
    }
};

HANDLE CreatePrivateSaveFile(const fs::path& path)
{
    CurrentUser user;
    PrivateSecurity security;
    const PSID sid = user.Sid();
    if (!security.Initialize(sid))
        return INVALID_HANDLE_VALUE;

    // Set permissions at creation, before another process can open the file.
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE,
                                   0, &security.attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE || HasPrivateDacl(file, sid))
        return file;

    // Some filesystems cannot store or enforce the requested DACL.
    FILE_DISPOSITION_INFO remove{TRUE};
    SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove));
    CloseHandle(file);
    return INVALID_HANDLE_VALUE;
}
#else
bool HasPrivatePermissions(int descriptor, const struct stat& info)
{
    if (info.st_uid != geteuid() || (info.st_mode & 077))
        return false;
#ifdef __APPLE__
    const auto acl = acl_get_fd_np(descriptor, ACL_TYPE_EXTENDED);
    if (!acl)
        return errno == ENOENT;
    acl_free(acl);
    return false;
#else
    (void)descriptor;
    return true;
#endif
}

bool ReadRevision(const struct stat& info, FileRevision& revision)
{
    if (!S_ISREG(info.st_mode) || info.st_size < 0)
        return false;
    revision.exists = true;
    revision.volume = info.st_dev;
    revision.identity = info.st_ino;
    revision.size = info.st_size;
    revision.links = info.st_nlink;
#ifdef __APPLE__
    const auto modified = info.st_mtimespec;
    const auto changed = info.st_ctimespec;
#else
    const auto modified = info.st_mtim;
    const auto changed = info.st_ctim;
#endif
    revision.modified = modified.tv_sec;
    revision.modifiedFraction = modified.tv_nsec;
    revision.changed = changed.tv_sec;
    revision.changedFraction = changed.tv_nsec;
    return true;
}

int OpenReadDescriptor(const fs::path& absolute, bool allowSymlinks)
{
    constexpr int fileFlags = O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC;
    constexpr int folderFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    if (allowSymlinks)
        return open(absolute.c_str(), fileFlags);

    // Reopen each child relative to the already-open directory. An exchanged
    // ancestor cannot silently resolve outside the original search tree.
    int descriptor = open(absolute.root_path().c_str(), folderFlags);
    const auto components = absolute.relative_path();
    for (auto next = components.begin(); next != components.end() && descriptor >= 0;) {
        const auto name = *next++;
        const int flags = next == components.end() ? fileFlags : folderFlags;
        const int child = openat(descriptor, name.c_str(), flags);
        close(descriptor);
        descriptor = child;
    }
    return descriptor;
}
#endif

// Decode one scalar value using strict UTF-8. The editor stores byte offsets
// and cannot round-trip embedded NULs through its text API.
bool NextUtf8(std::string_view text, std::size_t& index, char32_t& value)
{
    const auto lead = static_cast<unsigned char>(text[index++]);
    if (lead < 0x80) {
        value = lead;
        return value != 0;
    }
    int trailing = 0;
    char32_t minimum = 0;
    if (lead >= 0xc2 && lead <= 0xdf) {
        value = lead & 0x1f;
        trailing = 1;
        minimum = 0x80;
    } else if (lead >= 0xe0 && lead <= 0xef) {
        value = lead & 0x0f;
        trailing = 2;
        minimum = 0x800;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        value = lead & 0x07;
        trailing = 3;
        minimum = 0x10000;
    } else {
        return false;
    }
    if (text.size() - index < static_cast<std::size_t>(trailing))
        return false;
    while (trailing-- > 0) {
        const auto byte = static_cast<unsigned char>(text[index++]);
        if ((byte & 0xc0) != 0x80)
            return false;
        value = (value << 6) | (byte & 0x3f);
    }
    return value >= minimum && value <= 0x10ffff && !(value >= 0xd800 && value <= 0xdfff);
}

void AppendUtf8(std::string& out, char32_t value)
{
    if (value < 0x80) {
        out += static_cast<char>(value);
    } else if (value < 0x800) {
        out += static_cast<char>(0xc0 | (value >> 6));
        out += static_cast<char>(0x80 | (value & 0x3f));
    } else if (value < 0x10000) {
        out += static_cast<char>(0xe0 | (value >> 12));
        out += static_cast<char>(0x80 | ((value >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (value & 0x3f));
    } else {
        out += static_cast<char>(0xf0 | (value >> 18));
        out += static_cast<char>(0x80 | ((value >> 12) & 0x3f));
        out += static_cast<char>(0x80 | ((value >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (value & 0x3f));
    }
}

constexpr std::array<char32_t, 32> Windows1252Special = {
    0x20ac, 0x81,   0x201a, 0x192,  0x201e, 0x2026, 0x2020, 0x2021,
    0x2c6,  0x2030, 0x160,  0x2039, 0x152,  0x8d,   0x17d,  0x8f,
    0x90,   0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x2dc,  0x2122, 0x161,  0x203a, 0x153,  0x9d,   0x17e,  0x178
};

bool IsUtf16(TextEncoding encoding)
{
    return encoding == TextEncoding::Utf16LE || encoding == TextEncoding::Utf16BE
        || encoding == TextEncoding::Utf16LEBom || encoding == TextEncoding::Utf16BEBom;
}

bool IsLittleEndian(TextEncoding encoding)
{
    return encoding == TextEncoding::Utf16LE || encoding == TextEncoding::Utf16LEBom;
}

bool HasPrefix(std::string_view text, std::string_view prefix)
{
    return text.substr(0, prefix.size()) == prefix;
}

bool DecodeText(std::string_view bytes, std::optional<TextEncoding> requested, TextFile& file)
{
    const bool utf8Bom = HasPrefix(bytes, "\xef\xbb\xbf");
    const bool leBom = HasPrefix(bytes, "\xff\xfe");
    const bool beBom = HasPrefix(bytes, "\xfe\xff");
    auto encoding = requested.value_or(utf8Bom ? TextEncoding::Utf8Bom
        : leBom ? TextEncoding::Utf16LEBom : beBom ? TextEncoding::Utf16BEBom : TextEncoding::Utf8);

    if (encoding == TextEncoding::Utf8 || encoding == TextEncoding::Utf8Bom) {
        encoding = utf8Bom ? TextEncoding::Utf8Bom : TextEncoding::Utf8;
        if (utf8Bom)
            bytes.remove_prefix(3);
        for (std::size_t at = 0; at < bytes.size();) {
            char32_t value;
            if (!NextUtf8(bytes, at, value))
                return false;
        }
        file.utf8.assign(bytes);
    } else if (IsUtf16(encoding)) {
        const bool little = IsLittleEndian(encoding);
        if (little ? beBom : leBom)
            return false;
        const bool bom = little ? leBom : beBom;
        encoding = little ? (bom ? TextEncoding::Utf16LEBom : TextEncoding::Utf16LE)
                          : (bom ? TextEncoding::Utf16BEBom : TextEncoding::Utf16BE);
        if (bom)
            bytes.remove_prefix(2);
        if (bytes.size() % 2 != 0)
            return false;
        const auto unit = [bytes, little](std::size_t at) -> char32_t {
            const auto first = static_cast<unsigned char>(bytes[at]);
            const auto second = static_cast<unsigned char>(bytes[at + 1]);
            return little ? first | (second << 8) : second | (first << 8);
        };
        for (std::size_t at = 0; at < bytes.size(); at += 2) {
            char32_t value = unit(at);
            if (value >= 0xd800 && value <= 0xdbff) {
                at += 2;
                if (at >= bytes.size())
                    return false;
                const auto low = unit(at);
                if (low < 0xdc00 || low > 0xdfff)
                    return false;
                value = 0x10000 + ((value - 0xd800) << 10) + (low - 0xdc00);
            } else if (value == 0 || (value >= 0xdc00 && value <= 0xdfff)) {
                return false;
            }
            AppendUtf8(file.utf8, value);
        }
    } else {
        for (unsigned char byte : bytes) {
            if (byte == 0)
                return false;
            const char32_t value = (encoding == TextEncoding::Windows1252 && byte >= 0x80 && byte < 0xa0)
                ? Windows1252Special[byte - 0x80] : byte;
            AppendUtf8(file.utf8, value);
        }
    }
    file.encoding = encoding;
    return file.utf8.size() < static_cast<std::size_t>(std::numeric_limits<int>::max());
}

bool EncodeText(std::string_view utf8, TextEncoding encoding, std::string& bytes)
{
    switch (encoding) {
    case TextEncoding::Utf8Bom: bytes = "\xef\xbb\xbf"; break;
    case TextEncoding::Utf16LEBom: bytes = "\xff\xfe"; break;
    case TextEncoding::Utf16BEBom: bytes = "\xfe\xff"; break;
    default: break;
    }
    const bool utf16 = IsUtf16(encoding);
    const bool utf8Encoding = encoding == TextEncoding::Utf8 || encoding == TextEncoding::Utf8Bom;
    const bool little = IsLittleEndian(encoding);
    const auto addUnit = [&bytes, little](char32_t value) {
        const auto low = static_cast<char>(value & 0xff);
        const auto high = static_cast<char>(value >> 8);
        bytes += little ? low : high;
        bytes += little ? high : low;
    };
    for (std::size_t at = 0; at < utf8.size();) {
        char32_t value;
        if (!NextUtf8(utf8, at, value))
            return false;
        if (utf8Encoding)
            continue;
        if (utf16) {
            if (value >= 0x10000) {
                value -= 0x10000;
                addUnit(0xd800 + (value >> 10));
                value = 0xdc00 + (value & 0x3ff);
            }
            addUnit(value);
        } else if (encoding == TextEncoding::Windows1252 && (value >= 0x100 || (value >= 0x80 && value < 0xa0))) {
            const auto mapped = std::find(Windows1252Special.begin(), Windows1252Special.end(), value);
            if (mapped == Windows1252Special.end())
                return false;
            bytes += static_cast<char>(0x80 + (mapped - Windows1252Special.begin()));
        } else {
            if (value > 0xff)
                return false;
            bytes += static_cast<char>(value);
        }
    }
    if (utf8Encoding)
        bytes.append(utf8);
    return true;
}

#ifndef _WIN32
#ifdef __linux__
bool AttributeNames(int descriptor, std::vector<char>& names)
{
    const auto size = flistxattr(descriptor, nullptr, 0);
    if (size < 0)
        return errno == ENOTSUP || errno == EOPNOTSUPP;
    names.resize(static_cast<std::size_t>(size));
    return !size || flistxattr(descriptor, names.data(), names.size()) == size;
}

std::optional<std::vector<char>> AttributeValue(int descriptor, const char* name)
{
    const auto size = fgetxattr(descriptor, name, nullptr, 0);
    if (size < 0)
        return std::nullopt;
    std::vector<char> value(static_cast<std::size_t>(size));
    if (size && fgetxattr(descriptor, name, value.data(), value.size()) != size)
        return std::nullopt;
    return value;
}

bool IsCopyableAttribute(std::string_view name)
{
    return name.substr(0, 5) == "user." || name == "system.posix_acl_access";
}

bool PreserveAttributes(int original, int replacement, bool& managedAttributesDiffer)
{
    std::vector<char> sourceNames, targetNames;
    if (!AttributeNames(original, sourceNames) || !AttributeNames(replacement, targetNames))
        return false;
    for (std::size_t at = 0; at < targetNames.size();) {
        const char* name = targetNames.data() + at;
        if (IsCopyableAttribute(name) && !AttributeValue(original, name)) {
            if (errno != ENODATA || fremovexattr(replacement, name) != 0)
                return false;
        } else if (!IsCopyableAttribute(name) && !AttributeValue(original, name)) {
            managedAttributesDiffer = true;
        }
        at += std::char_traits<char>::length(name) + 1;
    }
    for (std::size_t at = 0; at < sourceNames.size();) {
        const char* name = sourceNames.data() + at;
        at += std::char_traits<char>::length(name) + 1;
        const auto expected = AttributeValue(original, name);
        if (!IsCopyableAttribute(name)) {
            // Security labels, capabilities and other policy-managed metadata
            // are assigned by the filesystem to the replacement inode.
            if (!expected || expected != AttributeValue(replacement, name))
                managedAttributesDiffer = true;
            continue;
        }
        if (!expected)
            return false;
        if (expected != AttributeValue(replacement, name)
            && fsetxattr(replacement, name, expected->data(), expected->size(), 0) != 0)
            return false;
    }
    return true;
}
#endif

bool PreserveMetadata(const FileRevision& expected, wxFile& replacement, wxString& warning)
{
    wxFile original;
    const int descriptor = open(NativePath(expected.targetPath).c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (descriptor < 0)
        return false;
    original.Attach(descriptor);
    struct stat oldInfo{}, newInfo{};
    FileRevision opened;
    opened.targetPath = expected.targetPath;
    if (fstat(original.fd(), &oldInfo) != 0 || !ReadRevision(oldInfo, opened) || opened != expected
        || fstat(replacement.fd(), &newInfo) != 0)
        return false;
    bool preserveOwner = true;
    if ((oldInfo.st_uid != newInfo.st_uid || oldInfo.st_gid != newInfo.st_gid)
        && fchown(replacement.fd(), oldInfo.st_uid, oldInfo.st_gid) != 0) {
        // A group member can replace a shared file but cannot assign its old
        // owner. A different group would change who can access the file.
        if ((errno != EPERM && errno != EINVAL) || oldInfo.st_uid == newInfo.st_uid
            || (oldInfo.st_gid != newInfo.st_gid
                && fchown(replacement.fd(), static_cast<uid_t>(-1), oldInfo.st_gid) != 0))
            return false;
        preserveOwner = false;
        warning = "Saved with your account as owner. The original group and ordinary permissions were kept.";
    }
    const mode_t permissions = oldInfo.st_mode & (preserveOwner ? 07777 : 01777);
    // Mounts with synthesized permissions can reject chmod even when the
    // replacement already has the requested mode. A successful chown may
    // also clear special mode bits, so use the current mode after chown.
    if (fstat(replacement.fd(), &newInfo) != 0
        || ((newInfo.st_mode & 07777) != permissions && fchmod(replacement.fd(), permissions) != 0))
        return false;
#ifdef __linux__
    bool managedAttributesDiffer = false;
    if (!PreserveAttributes(original.fd(), replacement.fd(), managedAttributesDiffer))
        return false;
    if (managedAttributesDiffer) {
        if (!warning.empty())
            warning += "\n";
        warning += "Saved using the filesystem's policy for security attributes.";
    }
#endif
    return fstat(replacement.fd(), &newInfo) == 0
        && permissions == (newInfo.st_mode & 07777)
        && (!preserveOwner || oldInfo.st_uid == newInfo.st_uid)
        && oldInfo.st_gid == newInfo.st_gid;
}

bool SameDirectory(const struct stat& first, const struct stat& second)
{
    return S_ISDIR(first.st_mode) && S_ISDIR(second.st_mode)
        && first.st_dev == second.st_dev && first.st_ino == second.st_ino;
}

bool MaySynthesizeModes(int descriptor)
{
#ifdef __linux__
    struct statfs filesystem{};
    if (fstatfs(descriptor, &filesystem) != 0)
        return false;
    switch (static_cast<std::uint32_t>(filesystem.f_type)) {
    case V9FS_MAGIC: // WSL2 DrvFs uses 9p.
    case MSDOS_SUPER_MAGIC:
    case 0x2011bab0: // exFAT, including builds against older userspace headers.
    case 0x5346544e: // NTFS / NTFS3.
    case SMB_SUPER_MAGIC:
    case CIFS_SUPER_MAGIC:
    case 0xfe534d42: // SMB2.
    case FUSE_SUPER_MAGIC: // Includes user-space exFAT and NTFS drivers.
        return true;
    default:
        return false;
    }
#elif defined(__APPLE__)
    struct statfs filesystem{};
    if (fstatfs(descriptor, &filesystem) != 0)
        return false;
    const std::string_view name(filesystem.f_fstypename);
    return name == "msdos" || name == "exfat" || name == "ntfs" || name == "smbfs"
        || name == "osxfuse" || name == "macfuse";
#else
    (void)descriptor;
    return false;
#endif
}
#endif

struct StagedFile {
    wxString path;
    FileRevision identity;
#ifndef _WIN32
    fs::path directory;
    int parentFd = -1;
    int directoryFd = -1;
    struct stat parentIdentity{};
    struct stat directoryIdentity{};
    bool synthesizedModes = false;
#endif

    bool Create(const fs::path& parent, wxFile& file, SavePrivacy privacy)
    {
#ifdef _WIN32
        if (privacy == SavePrivacy::Normal) {
            path = wxFileName::CreateTempFileName(DisplayPath(parent / ".edlite-save-"), &file);
            return !path.empty() && file.IsOpened() && Capture(file);
        }

        GUID id{};
        constexpr int guidStringSize = 39;
        wchar_t suffix[guidStringSize]{};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, guidStringSize))
            return false;
        const auto temporary = parent / (std::wstring(L".edlite-save-") + suffix);
        path = DisplayPath(temporary);
        const HANDLE handle = CreatePrivateSaveFile(temporary);
        if (handle == INVALID_HANDLE_VALUE)
            return false;
        const int descriptor = _open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_BINARY | _O_NOINHERIT);
        if (descriptor >= 0) {
            file.Attach(descriptor);
            if (Capture(file))
                return true;
        }
        FILE_DISPOSITION_INFO remove{TRUE};
        SetFileInformationByHandle(handle, FileDispositionInfo, &remove, sizeof(remove));
        if (descriptor >= 0)
            file.Close();
        else
            CloseHandle(handle);
        return false;
#else
        // Hold directory handles so a rename cannot redirect the replacement
        // through a swapped staging or parent path.
        parentFd = open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (parentFd < 0 || fstat(parentFd, &parentIdentity) != 0)
            return false;
        auto name = (parent / ".edlite-save-XXXXXX").native();
        if (!mkdtemp(name.data()))
            return false;
        directory = name;
        const auto leaf = directory.filename();
        if (fstatat(parentFd, leaf.c_str(), &directoryIdentity, AT_SYMLINK_NOFOLLOW) != 0
            || !S_ISDIR(directoryIdentity.st_mode) || directoryIdentity.st_uid != geteuid())
            return false;
        directoryFd = openat(parentFd, leaf.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (directoryFd < 0)
            return false;
        struct stat opened{};
        if (fstat(directoryFd, &opened) != 0 || !SameDirectory(opened, directoryIdentity)
            || opened.st_uid != geteuid())
            return false;
        if (opened.st_mode & 077) {
            // WSL-mounted Windows volumes, FAT, and some network mounts
            // present mount-wide mode bits instead of storing 0700 on mkdir.
            // Never use their shared staging mode for recovery data.
            if (privacy == SavePrivacy::Private
                || (opened.st_mode & 077 & ~parentIdentity.st_mode)
                || !MaySynthesizeModes(directoryFd))
                return false;
            synthesizedModes = true;
        }
        if (privacy == SavePrivacy::Private && !HasPrivatePermissions(directoryFd, opened))
            return false;
        // Let the kernel apply umask and a default ACL to ordinary new files.
        const mode_t permissions = privacy == SavePrivacy::Private ? 0600 : 0666;
        const int descriptor = openat(directoryFd, "text", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                                      permissions);
        if (descriptor < 0)
            return false;
        path = DisplayPath(directory / "text");
        file.Attach(descriptor);
        if (!Capture(file))
            return false;
        struct stat staged{};
        return fstat(descriptor, &staged) == 0 && staged.st_uid == geteuid() && staged.st_nlink == 1
            && (privacy != SavePrivacy::Private || HasPrivatePermissions(descriptor, staged));
#endif
    }

#ifndef _WIN32
    bool CanWrite(const FileRevision& expected, wxFile& file) const
    {
        if (!synthesizedModes || !expected.exists)
            return true;
        const auto leaf = NativePath(expected.targetPath).filename();
        const int descriptor = openat(parentFd, leaf.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
        if (descriptor < 0)
            return false;
        wxFile original;
        original.Attach(descriptor);
        struct stat oldInfo{}, stagedInfo{};
        FileRevision opened;
        opened.targetPath = expected.targetPath;
        if (fstat(descriptor, &oldInfo) != 0 || !ReadRevision(oldInfo, opened) || opened != expected
            || fstat(file.fd(), &stagedInfo) != 0 || (stagedInfo.st_mode & 077 & ~oldInfo.st_mode)
            || ((stagedInfo.st_mode & 070) && stagedInfo.st_gid != oldInfo.st_gid))
            return false;
#ifdef __linux__
        // A named POSIX ACL can grant access beyond the mode's group class.
        // Do not put buffer data into a shared stage with a different ACL.
        if (AttributeValue(descriptor, "system.posix_acl_access")
            != AttributeValue(file.fd(), "system.posix_acl_access"))
            return false;
#endif
        return true;
    }

    bool VerifyPaths() const
    {
        struct stat parent{}, holder{}, staged{};
        const auto leaf = directory.filename();
        FileRevision found;
        found.targetPath = path;
        return lstat(directory.parent_path().c_str(), &parent) == 0 && SameDirectory(parent, parentIdentity)
            && fstatat(parentFd, leaf.c_str(), &holder, AT_SYMLINK_NOFOLLOW) == 0
            && SameDirectory(holder, directoryIdentity) && holder.st_uid == geteuid()
            && (holder.st_mode & 077) == (directoryIdentity.st_mode & 077)
            && fstatat(directoryFd, "text", &staged, AT_SYMLINK_NOFOLLOW) == 0
            && ReadRevision(staged, found) && found == identity;
    }
#endif

    bool Owns(const FileRevision& found) const
    {
        return identity.exists && found.exists && found.targetPath == identity.targetPath
            && found.volume == identity.volume && found.identity == identity.identity;
    }

    bool Capture(wxFile& file)
    {
        identity.targetPath = path;
#ifdef _WIN32
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(reinterpret_cast<HANDLE>(_get_osfhandle(file.fd())), &info))
            return false;
        identity.exists = true;
        identity.volume = info.dwVolumeSerialNumber;
        identity.identity = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
        identity.size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        return true;
#else
        struct stat info{};
        return fstat(file.fd(), &info) == 0 && ReadRevision(info, identity);
#endif
    }

    void Clean()
    {
#ifdef _WIN32
        FileRevision found;
        wxString ignored;
        if (identity.exists && InspectFile(path, found, ignored) && Owns(found)) {
            std::error_code failure;
            if (fs::remove(NativePath(path), failure))
                identity.exists = false;
        }
#else
        struct stat current{};
        FileRevision found;
        found.targetPath = path;
        if (directoryFd >= 0) {
            if (fstatat(directoryFd, "text", &current, AT_SYMLINK_NOFOLLOW) == 0
                && ReadRevision(current, found) && Owns(found) && unlinkat(directoryFd, "text", 0) == 0)
                identity.exists = false;
            close(directoryFd);
            directoryFd = -1;
        }
        if (parentFd >= 0 && !directory.empty()) {
            const auto leaf = directory.filename();
            if (fstatat(parentFd, leaf.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0
                && SameDirectory(current, directoryIdentity) && unlinkat(parentFd, leaf.c_str(), AT_REMOVEDIR) == 0)
                directory.clear();
        }
#endif
    }

    ~StagedFile()
    {
        Clean();
#ifndef _WIN32
        if (parentFd >= 0)
            close(parentFd);
#endif
    }
};

bool CommitFile(const StagedFile& staging, const FileRevision& expected, [[maybe_unused]] SavePrivacy privacy,
                wxString& error)
{
#ifdef _WIN32
    const auto source = NativePath(staging.path);
    const auto target = NativePath(expected.targetPath);
    if (expected.exists && privacy == SavePrivacy::Normal) {
        // ReplaceFile preserves ACLs and named streams. Keep the original
        // available during the operation even on a partial ReplaceFile failure.
        auto backup = source;
        backup += L".original";
        if (ReplaceFileW(target.c_str(), source.c_str(), backup.c_str(), 0, nullptr, nullptr)) {
            DeleteFileW(backup.c_str());
            return true;
        }
        const DWORD cause = GetLastError();
        if (GetFileAttributesW(backup.c_str()) != INVALID_FILE_ATTRIBUTES
            && !MoveFileExW(backup.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) {
            error = "Windows retained the original at " + DisplayPath(backup);
            return false;
        }
        error = wxString::Format("Windows could not replace the file (error %lu).",
                                  static_cast<unsigned long>(cause));
        return false;
    }
    // Keep the new private DACL even when replacing an older recovery file.
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (expected.exists ? MOVEFILE_REPLACE_EXISTING : 0);
    if (MoveFileExW(source.c_str(), target.c_str(), flags))
        return true;
#else
    const auto target = NativePath(expected.targetPath).filename();
    if (expected.exists) {
        if (renameat(staging.directoryFd, "text", staging.parentFd, target.c_str()) == 0)
            return true;
    } else {
#if defined(__linux__) && defined(SYS_renameat2)
        // No-replace rename also works on Linux filesystems without hard links.
        if (syscall(SYS_renameat2, staging.directoryFd, "text", staging.parentFd, target.c_str(), RENAME_NOREPLACE) == 0)
            return true;
#elif defined(__APPLE__) && defined(RENAME_EXCL)
        if (renameatx_np(staging.directoryFd, "text", staging.parentFd, target.c_str(), RENAME_EXCL) == 0)
            return true;
#endif
        if (linkat(staging.directoryFd, "text", staging.parentFd, target.c_str(), 0) == 0)
            return true;
    }
#endif
    error = "Could not commit the save. Check that the file and its parent directory are writable.";
    return false;
}

}  // namespace

bool FileRevision::operator==(const FileRevision& other) const
{
    return std::tie(targetPath, exists, volume, identity, size, links, modified, modifiedFraction,
                    changed, changedFraction)
        == std::tie(other.targetPath, other.exists, other.volume, other.identity, other.size, other.links,
                    other.modified, other.modifiedFraction, other.changed, other.changedFraction);
}

bool SameFileIdentity(const FileRevision& first, const FileRevision& second)
{
    if (!first.exists || !second.exists)
        return false;
    if (first.identity != 0 && second.identity != 0
        && first.volume == second.volume && first.identity == second.identity)
        return true;
#ifdef _WIN32
    return first.targetPath.CmpNoCase(second.targetPath) == 0;
#else
    return first.targetPath == second.targetPath;
#endif
}

wxString EncodingName(TextEncoding encoding)
{
    switch (encoding) {
    case TextEncoding::Utf8: return "UTF-8";
    case TextEncoding::Utf8Bom: return "UTF-8 with BOM";
    case TextEncoding::Utf16LE: return "UTF-16 LE";
    case TextEncoding::Utf16BE: return "UTF-16 BE";
    case TextEncoding::Utf16LEBom: return "UTF-16 LE with BOM";
    case TextEncoding::Utf16BEBom: return "UTF-16 BE with BOM";
    case TextEncoding::Latin1: return "ISO-8859-1";
    case TextEncoding::Windows1252: return "Windows-1252";
    }
    return {};
}

static bool InspectPath(const wxString& path, FileRevision& revision, wxString& error, bool allowSymlinks)
{
    error.clear();
    const auto target = ResolveTarget(path, error, allowSymlinks);
    if (!target)
        return false;
    FileRevision result;
    result.targetPath = DisplayPath(*target);
#ifdef _WIN32
    const HANDLE file = CreateFileW(target->c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) {
            error = "Could not inspect the file.";
            return false;
        }
    } else {
        const bool ok = ReadRevision(file, result);
        CloseHandle(file);
        if (!ok) {
            error = "Only regular files can be opened.";
            return false;
        }
    }
#else
    struct stat info{};
    if (lstat(target->c_str(), &info) != 0) {
        if (errno != ENOENT) {
            error = "Could not inspect the file.";
            return false;
        }
    } else if (!ReadRevision(info, result)) {
        error = "Only regular files can be opened.";
        return false;
    }
#endif
    revision = std::move(result);
    return true;
}

bool InspectFile(const wxString& path, FileRevision& revision, wxString& error)
{
    return InspectPath(path, revision, error, true);
}

bool CreateRecoveryDirectory(const wxString& path)
{
#ifdef _WIN32
    CurrentUser user;
    PrivateSecurity security;
    return security.Initialize(user.Sid())
        && (CreateDirectoryW(path.wc_str(), &security.attributes) || GetLastError() == ERROR_ALREADY_EXISTS);
#else
    return wxFileName::DirExists(path) || wxFileName::Mkdir(path, 0700, wxPATH_MKDIR_FULL);
#endif
}

bool IsPrivateRecoveryPath(const wxString& path, bool directory)
{
#ifdef _WIN32
    const HANDLE file = CreateFileW(path.wc_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return !directory && GetLastError() == ERROR_FILE_NOT_FOUND;
    CurrentUser user;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info)
        && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        && directory == bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        && HasPrivateDacl(file, user.Sid(), true);
    CloseHandle(file);
#else
    const int fd = open(NativePath(path).c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return !directory && errno == ENOENT;
    struct stat info{};
    const bool ok = fstat(fd, &info) == 0 && (directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode))
        && HasPrivatePermissions(fd, info);
    close(fd);
#endif
    return ok;
}

static bool ReadFileBytes(const wxString& path, std::string& bytes, FileRevision& revision,
                          wxString& error, std::uint64_t maxBytes, bool allowSymlinks,
                          std::optional<std::uint64_t> offset = {}, bool requirePrivate = false)
{
    wxLogNull quiet;
    FileRevision inspectedRevision;
    if (!InspectPath(path, inspectedRevision, error, allowSymlinks))
        return false;
    if (!inspectedRevision.exists || (!offset && inspectedRevision.size > maxBytes)
        || (offset && (*offset > inspectedRevision.size
            || *offset > static_cast<std::uint64_t>(std::numeric_limits<wxFileOffset>::max())))) {
        error = "The file is missing or too large.";
        return false;
    }
    const auto length = offset ? std::min(maxBytes, inspectedRevision.size - *offset) : inspectedRevision.size;
    if (length >= static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
        error = "The file is too large.";
        return false;
    }

    wxFile source;
    FileRevision opened;
    opened.targetPath = inspectedRevision.targetPath;
#ifdef _WIN32
    const HANDLE handle = CreateFileW(inspectedRevision.targetPath.wc_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    const int descriptor = handle == INVALID_HANDLE_VALUE ? -1
        : _open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_RDONLY | _O_BINARY | _O_NOINHERIT);
    if (descriptor < 0) {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
        error = "Could not open the file.";
        return false;
    }
    source.Attach(descriptor);
    const bool inspected = ReadRevision(handle, opened);
    CurrentUser user;
    const bool privateFile = !requirePrivate || HasPrivateDacl(handle, user.Sid(), true);
#else
    const int descriptor = OpenReadDescriptor(NativePath(inspectedRevision.targetPath), allowSymlinks);
    if (descriptor < 0) {
        error = "Could not open the file.";
        return false;
    }
    source.Attach(descriptor);
    struct stat info{};
    const bool inspected = fstat(descriptor, &info) == 0 && ReadRevision(info, opened);
    const bool privateFile = !requirePrivate || (inspected && HasPrivatePermissions(descriptor, info));
#endif
    if (!privateFile) {
        error = "The recovery file must be a private regular file.";
        return false;
    }
    if (!inspected || opened != inspectedRevision) {
        error = "The file changed while opening it.";
        return false;
    }
    if (offset && source.Seek(static_cast<wxFileOffset>(*offset)) == wxInvalidOffset) {
        error = "Could not seek to the requested file position.";
        return false;
    }
    std::string result(static_cast<std::size_t>(length), '\0');
    for (std::size_t at = 0; at < result.size();) {
        const auto count = source.Read(result.data() + at, result.size() - at);
        if (count <= 0) {
            error = "Could not read the whole file.";
            return false;
        }
        at += static_cast<std::size_t>(count);
    }
    FileRevision current;
    if (!InspectPath(path, current, error, allowSymlinks) || current != inspectedRevision) {
        error = "The file changed while reading it.";
        return false;
    }
    bytes = std::move(result);
    revision = std::move(inspectedRevision);
    return true;
}

bool ReadLocalFileBytes(const wxString& path, std::string& bytes, FileRevision& revision,
                        wxString& error, std::uint64_t maxBytes)
{
    return ReadFileBytes(path, bytes, revision, error, maxBytes, false);
}

bool ReadLocalFileSlice(const wxString& path, std::uint64_t offset, std::string& bytes,
                        FileRevision& revision, wxString& error, std::uint64_t maxBytes)
{
    return ReadFileBytes(path, bytes, revision, error, maxBytes, false, offset);
}

bool DecodeStoredText(std::string_view bytes, std::string& utf8)
{
    TextFile result;
    if (!DecodeText(bytes, {}, result))
        return false;
    utf8 = std::move(result.utf8);
    return true;
}

bool ReadTextFile(const wxString& path, TextFile& file, wxString& error, std::optional<TextEncoding> encoding,
                  std::uint64_t maxBytes, bool allowSymlinks, bool requirePrivate)
{
    TextFile result;
    std::string bytes;
    if (!ReadFileBytes(path, bytes, result.revision, error, maxBytes, allowSymlinks, {}, requirePrivate))
        return false;
    if (!DecodeText(bytes, encoding, result)) {
        error = encoding ? "The file cannot be read in the selected encoding."
                         : "The file is not UTF-8 or BOM-marked UTF-16 text. Choose an encoding to open it.";
        return false;
    }
    file = std::move(result);
    return true;
}

bool SaveTextFile(const wxString& path, std::string_view utf8, TextEncoding encoding,
                  const FileRevision& expected, FileRevision& saved, wxString& error, SavePrivacy privacy)
{
    wxLogNull quiet;
    FileRevision current;
    if (!InspectFile(path, current, error))
        return false;
    if (current != expected) {
        error = "The file changed on disk. Review it before saving.";
        return false;
    }
    if (expected.links > 1) {
        error = "This file has multiple hard links. Use Save As to write a separate file.";
        return false;
    }
    if (expected.exists && !wxFileName::IsFileWritable(expected.targetPath)) {
        error = "The existing file is read-only.";
        return false;
    }

    std::string bytes;
    if (!EncodeText(utf8, encoding, bytes)) {
        error = "The buffer cannot be represented in " + EncodingName(encoding) + ".";
        return false;
    }

    StagedFile cleanup;
    wxFile staged;
    const auto target = NativePath(expected.targetPath);
    auto stagingPrivacy = privacy;
#ifdef _WIN32
    if (expected.exists)
        stagingPrivacy = SavePrivacy::Private;
#endif
    if (!cleanup.Create(target.parent_path(), staged, stagingPrivacy)) {
        error = stagingPrivacy == SavePrivacy::Private ? "Could not create a private temporary file on this filesystem."
                                                       : "Could not create a temporary file in the target directory.";
        return false;
    }
#ifndef _WIN32
    if (!cleanup.VerifyPaths() || !cleanup.CanWrite(expected, staged)) {
        error = "The save path changed, or the mount would give the temporary file broader access than the original.";
        return false;
    }
#endif
    for (std::size_t at = 0; at < bytes.size();) {
        const auto count = staged.Write(bytes.data() + at, bytes.size() - at);
        if (!count) {
            error = "Could not write the temporary file.";
            return false;
        }
        at += count;
    }
    wxString metadataWarning;
#ifndef _WIN32
    if (expected.exists && !PreserveMetadata(expected, staged, metadataWarning)) {
        error = "Could not preserve the original file's permissions or metadata, or the file changed.";
        return false;
    }
#endif
    if (!staged.Flush() || !cleanup.Capture(staged) || !staged.Close()) {
        error = "Could not flush the temporary file.";
        return false;
    }

    if (!InspectFile(path, current, error) || current != expected) {
        error = "The file changed on disk before the save could finish.";
        return false;
    }
    bool stagingMatches = false;
#ifdef _WIN32
    FileRevision staging;
    stagingMatches = InspectFile(cleanup.path, staging, error) && cleanup.Owns(staging) && staging.size == bytes.size();
#else
    stagingMatches = cleanup.VerifyPaths() && cleanup.identity.size == bytes.size();
#endif
    if (!stagingMatches) {
        error = "The temporary file changed before the save could finish.";
        return false;
    }
    if (!CommitFile(cleanup, expected, privacy, error))
        return false;
    // A new POSIX destination is linked in without replacement. Remove the
    // temporary link before recording the resulting link count and ctime.
    cleanup.Clean();
#ifndef _WIN32
    const bool directorySynced = fsync(cleanup.parentFd) == 0;
#endif
    // The commit already succeeded. A subsequent failure to inspect the saved
    // file is treated as a change on the next save, rather than a failed write.
    InspectFile(path, saved, error);
#ifndef _WIN32
    if (!directorySynced && error.empty())
        error = "Saved, but the directory entry could not be flushed to disk.";
#endif
    if (!metadataWarning.empty()) {
        if (!error.empty())
            error += "\n";
        error += metadataWarning;
    }
    return true;
}

}  // namespace edlite
