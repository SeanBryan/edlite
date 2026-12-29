// SPDX-License-Identifier: GPL-3.0-only

#include "FileStorage.h"

#include <wx/init.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <stdlib.h>

namespace {

namespace fs = std::filesystem;

constexpr std::size_t MaxInputBytes = 64 * 1024;
constexpr std::array<edlite::TextEncoding, 8> Encodings = {
    edlite::TextEncoding::Utf8, edlite::TextEncoding::Utf8Bom,
    edlite::TextEncoding::Utf16LE, edlite::TextEncoding::Utf16BE,
    edlite::TextEncoding::Latin1, edlite::TextEncoding::Windows1252,
    edlite::TextEncoding::Utf16LEBom, edlite::TextEncoding::Utf16BEBom
};

struct FuzzFilePaths {
    fs::path directory;
    fs::path file;

    FuzzFilePaths()
    {
        auto pattern = (fs::temp_directory_path() / "edlite-file-storage-fuzz-XXXXXX").string();
        const auto created = mkdtemp(pattern.data());
        if (!created)
            std::abort();
        directory = created;
        file = directory / "input";
    }

    ~FuzzFilePaths()
    {
        std::error_code ignored;
        fs::remove_all(directory, ignored);
    }
};

const FuzzFilePaths& FuzzFiles()
{
    static const FuzzFilePaths paths;
    return paths;
}

std::string Utf8FromBytes(const std::uint8_t* data, std::size_t size)
{
    std::string text;
    text.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        if (data[i] < 0x80) {
            text.push_back(static_cast<char>(data[i]));
        } else {
            text.push_back(static_cast<char>(0xc0 | (data[i] >> 6)));
            text.push_back(static_cast<char>(0x80 | (data[i] & 0x3f)));
        }
    }
    return text;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    static wxInitializer wx;
    if (!wx.IsOk())
        __builtin_trap();
    if (size > MaxInputBytes)
        return 0;

    const auto& filePath = FuzzFiles().file;

    {
        std::ofstream file(filePath, std::ios::binary | std::ios::trunc);
        if (!file)
            __builtin_trap();
        if (size)
            file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!file)
            __builtin_trap();
    }

    const auto pathUtf8 = filePath.u8string();
    const auto wxPath = wxString::FromUTF8(pathUtf8.c_str());
    const char* inputBytes = size ? reinterpret_cast<const char*>(data) : "";
    const std::string_view input(inputBytes, size);
    std::string decoded;
    const bool decodedOk = edlite::DecodeStoredText(input, decoded);

    edlite::TextFile opened;
    wxString error;
    const bool openedOk = edlite::ReadTextFile(wxPath, opened, error, {}, MaxInputBytes);

    edlite::FileRevision expected;
    if (!edlite::InspectFile(wxPath, expected, error))
        return 0;

    const auto encoding = Encodings[size ? data[0] % Encodings.size() : 0];
    edlite::FileRevision saved;
    const auto output = openedOk ? opened.utf8
        : decodedOk ? decoded : Utf8FromBytes(data, size);
    if (edlite::SaveTextFile(wxPath, output, encoding, expected, saved, error,
                             edlite::SavePrivacy::Private)) {
        edlite::TextFile reopened;
        edlite::ReadTextFile(wxPath, reopened, error, encoding, MaxInputBytes * 2);
    }
    return 0;
}
