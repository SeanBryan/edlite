// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <wx/string.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace edlite {

enum class TextEncoding { Utf8, Utf8Bom, Utf16LE, Utf16BE, Latin1, Windows1252, Utf16LEBom, Utf16BEBom };
enum class SavePrivacy { Normal, Private };

struct FileRevision {
    wxString targetPath;
    bool exists = false;
    std::uint64_t volume = 0;
    std::uint64_t identity = 0;
    std::uint64_t size = 0;
    std::uint64_t links = 0;
    std::int64_t modified = 0;
    std::int64_t modifiedFraction = 0;
    std::int64_t changed = 0;
    std::int64_t changedFraction = 0;

    bool operator==(const FileRevision& other) const;
    bool operator!=(const FileRevision& other) const { return !(*this == other); }
};

struct TextFile {
    std::string utf8;
    TextEncoding encoding = TextEncoding::Utf8;
    FileRevision revision;
};

wxString EncodingName(TextEncoding encoding);
// Compare canonical paths or filesystem identities without comparing times or size.
bool SameFileIdentity(const FileRevision& first, const FileRevision& second);

// Inspect metadata without reading file contents. A missing file in an existing
// directory is a valid revision, with exists == false.
bool InspectFile(const wxString& path, FileRevision& revision, wxString& error);
bool CreateRecoveryDirectory(const wxString& path);
// A missing file is allowed when checking the destination of a recovery save.
bool IsPrivateRecoveryPath(const wxString& path, bool directory);
bool ReadTextFile(const wxString& path, TextFile& file, wxString& error,
                  std::optional<TextEncoding> encoding = {},
                  std::uint64_t maxBytes = std::numeric_limits<int>::max() - 1,
                  bool allowSymlinks = true, bool requirePrivate = false);
// Read bounded project metadata through the same checked, no-symlink path.
bool ReadLocalFileBytes(const wxString& path, std::string& bytes, FileRevision& revision,
                        wxString& error, std::uint64_t maxBytes);
// Read up to maxBytes starting at offset from a regular file without following
// symbolic links. The returned revision still describes the entire file.
bool ReadLocalFileSlice(const wxString& path, std::uint64_t offset, std::string& bytes,
                        FileRevision& revision, wxString& error, std::uint64_t maxBytes);
bool DecodeStoredText(std::string_view bytes, std::string& utf8);

// The caller approves an existing revision before saving. Recheck it after
// staging and flushing the replacement, immediately before committing. Private
// saves require private staging even on mounts with synthesized permissions.
bool SaveTextFile(const wxString& path, std::string_view utf8, TextEncoding encoding,
                  const FileRevision& expected, FileRevision& saved, wxString& error,
                  SavePrivacy privacy = SavePrivacy::Normal);

}  // namespace edlite
