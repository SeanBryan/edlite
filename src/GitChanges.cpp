// SPDX-License-Identifier: GPL-3.0-only

#include "GitChanges.h"

#include "FileStorage.h"
#include "ProjectSearch.h"
#include "TextDiff.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <zlib.h>

namespace edlite {
namespace {

namespace fs = std::filesystem;
using Bytes = std::string_view;
using Cancel = std::atomic<bool>;

constexpr std::size_t ObjectLimit = 2 * diffByteLimit;
constexpr std::size_t CompressedLimit = ObjectLimit + 65536;
constexpr std::size_t PackReadLimit = 64 * 1024 * 1024;

bool Cancelled(const Cancel& cancel)
{
    return cancel.load(std::memory_order_relaxed);
}

wxString AsWx(const fs::path& path)
{
#ifdef _WIN32
    return wxString(path.native());
#else
    return wxString::FromUTF8(path.native().c_str());
#endif
}

unsigned Byte(Bytes bytes, std::size_t at)
{
    return static_cast<unsigned char>(bytes[at]);
}

std::uint64_t BigEndian(Bytes bytes, std::size_t at, unsigned width = 4)
{
    std::uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i)
        value = (value << 8) | Byte(bytes, at + i);
    return value;
}

std::string HexObjectId(Bytes id)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    for (unsigned char byte : id) {
        hex += digits[byte >> 4];
        hex += digits[byte & 15];
    }
    return hex;
}

std::optional<std::string> Inflate(Bytes bytes, std::size_t limit, const Cancel& cancel)
{
    z_stream stream{};
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(bytes.data()));
    stream.avail_in = static_cast<uInt>(bytes.size());
    if (inflateInit(&stream) != Z_OK)
        return {};

    std::string output;
    std::array<char, 16384> chunk{};
    int status = Z_OK;
    while (status == Z_OK && !Cancelled(cancel)) {
        stream.next_out = reinterpret_cast<Bytef*>(chunk.data());
        stream.avail_out = static_cast<uInt>(chunk.size());
        status = inflate(&stream, Z_NO_FLUSH);
        const auto count = chunk.size() - stream.avail_out;
        if (count > limit - output.size()) {
            status = Z_MEM_ERROR;
            break;
        }
        output.append(chunk.data(), count);
    }
    inflateEnd(&stream);
    if (status != Z_STREAM_END)
        return {};
    return output;
}

std::optional<std::string> ReadLooseBlob(const fs::path& objects, Bytes id, const Cancel& cancel)
{
    const std::string name = HexObjectId(id);
    const auto path = objects / name.substr(0, 2) / name.substr(2);
    std::string compressed;
    FileRevision revision;
    wxString error;
    if (!ReadLocalFileBytes(AsWx(path), compressed, revision, error, CompressedLimit))
        return {};
    const auto object = Inflate(compressed, ObjectLimit, cancel);
    if (!object)
        return {};
    const auto separator = object->find('\0');
    if (separator == std::string::npos)
        return {};
    const std::string expected = "blob " + std::to_string(object->size() - separator - 1);
    if (object->compare(0, separator, expected) != 0)
        return {};
    return object->substr(separator + 1);
}

// The v2 pack index uses a fanout table followed by sorted object IDs, CRCs,
// 32-bit pack offsets, and any large offsets in a separate 64-bit table.
std::optional<std::uint64_t> PackOffset(Bytes index, Bytes id)
{
    constexpr std::size_t NameTable = 8 + 256 * 4;
    const std::size_t hashSize = id.size();
    if (index.size() < NameTable + 2 * hashSize || BigEndian(index, 0) != 0xff744f63
        || BigEndian(index, 4) != 2)
        return {};
    const auto count = BigEndian(index, NameTable - 4);
    const auto trailer = index.size() - 2 * hashSize;
    if (count > (trailer - NameTable) / (hashSize + 8))
        return {};

    const unsigned firstByte = Byte(id, 0);
    auto low = firstByte == 0 ? 0 : BigEndian(index, 4 + firstByte * 4);
    auto high = BigEndian(index, 8 + firstByte * 4);
    if (low > high || high > count)
        return {};
    while (low < high) {
        const auto middle = low + (high - low) / 2;
        const auto name = NameTable + middle * hashSize;
        const int comparison = std::memcmp(index.data() + name, id.data(), hashSize);
        if (comparison < 0) {
            low = middle + 1;
        } else if (comparison > 0) {
            high = middle;
        } else {
            const auto offset = BigEndian(index, NameTable + count * (hashSize + 4) + middle * 4);
            if ((offset & 0x80000000) == 0)
                return offset;
            const auto largeTable = NameTable + count * (hashSize + 8);
            const auto slot = offset & 0x7fffffff;
            if (slot >= (trailer - largeTable) / 8)
                return {};
            return BigEndian(index, largeTable + slot * 8, 8);
        }
    }
    return {};
}

// Git stores delta sizes in little-endian groups of seven bits.
std::optional<std::size_t> DeltaSize(Bytes delta, std::size_t& position)
{
    std::uint64_t size = 0;
    for (unsigned shift = 0; shift <= 28 && position < delta.size(); shift += 7) {
        const auto part = Byte(delta, position++);
        size |= std::uint64_t{part & 127} << shift;
        if ((part & 128) == 0 && size <= ObjectLimit)
            return static_cast<std::size_t>(size);
        if ((part & 128) == 0)
            break;
    }
    return {};
}

std::optional<std::string> ApplyDelta(Bytes base, Bytes delta, const Cancel& cancel)
{
    std::size_t position = 0;
    const auto baseSize = DeltaSize(delta, position);
    const auto targetSize = DeltaSize(delta, position);
    if (baseSize != base.size() || !targetSize)
        return {};
    std::string target;
    target.reserve(*targetSize);
    while (position < delta.size() && !Cancelled(cancel)) {
        const unsigned instruction = Byte(delta, position++);
        Bytes source;
        if (instruction & 128) {
            std::array<unsigned, 7> fields{};
            for (unsigned field = 0; field < fields.size(); ++field) {
                if ((instruction & (1U << field)) == 0)
                    continue;
                if (position == delta.size())
                    return {};
                fields[field] = Byte(delta, position++);
            }
            const auto offset = fields[0] | (fields[1] << 8) | (fields[2] << 16) | (fields[3] << 24);
            const auto size = fields[4] | (fields[5] << 8) | (fields[6] << 16);
            const auto length = size != 0 ? size : 65536U;
            if (offset > base.size() || length > base.size() - offset)
                return {};
            source = base.substr(offset, length);
        } else {
            if (instruction == 0 || instruction > delta.size() - position)
                return {};
            source = delta.substr(position, instruction);
            position += instruction;
        }
        if (source.size() > *targetSize - target.size())
            return {};
        target.append(source);
    }
    if (position != delta.size() || target.size() != *targetSize)
        return {};
    return target;
}

struct PackedObject {
    unsigned type;
    std::uint64_t size;
    std::size_t headerLength;
};

std::optional<PackedObject> ReadObjectHeader(Bytes bytes)
{
    if (bytes.empty())
        return {};
    unsigned part = Byte(bytes, 0);
    PackedObject object{(part >> 4) & 7, part & 15, 1};
    for (unsigned shift = 4; part & 128; shift += 7) {
        if (shift > 25 || object.headerLength == bytes.size())
            return {};
        part = Byte(bytes, object.headerLength++);
        object.size |= std::uint64_t{part & 127} << shift;
    }
    if (object.size > ObjectLimit)
        return {};
    return object;
}

std::optional<std::uint64_t> DeltaDistance(Bytes bytes, std::size_t& position)
{
    if (position == bytes.size())
        return {};
    unsigned part = Byte(bytes, position++);
    std::uint64_t distance = part & 127;
    while (part & 128) {
        if (position == bytes.size() || distance >= (std::numeric_limits<std::uint64_t>::max() >> 7))
            return {};
        part = Byte(bytes, position++);
        distance = ((distance + 1) << 7) | (part & 127);
    }
    return distance;
}

class GitPack {
public:
    GitPack(wxString path, Bytes index, std::size_t hashSize, const Cancel& cancel)
        : path_(std::move(path)), index_(index), hashSize_(hashSize), cancel_(cancel) {}

    std::optional<std::string> Read(std::uint64_t offset)
    {
        std::string header;
        wxString error;
        if (!ReadLocalFileSlice(path_, 0, header, revision_, error, 12) || header.size() != 12
            || header.compare(0, 4, "PACK") != 0)
            return {};
        const auto version = BigEndian(header, 4);
        if (version != 2 && version != 3)
            return {};
        return ReadObject(offset, 0);
    }

private:
    std::optional<std::string> ReadObject(std::uint64_t offset, unsigned depth)
    {
        if (depth >= 32 || offset < 12 || offset >= revision_.size || !remaining_ || Cancelled(cancel_))
            return {};
        std::string raw;
        FileRevision revision;
        wxString error;
        if (!ReadLocalFileSlice(path_, offset, raw, revision, error, std::min(CompressedLimit, remaining_))
            || revision != revision_)
            return {};
        remaining_ -= raw.size();
        auto object = ReadObjectHeader(raw);
        if (!object)
            return {};

        std::optional<std::uint64_t> base;
        switch (object->type) {
        case 3: break; // Blob.
        case 6: {      // Offset delta points to an earlier object in this pack.
            const auto distance = DeltaDistance(raw, object->headerLength);
            if (!distance || *distance == 0 || *distance > offset - 12)
                return {};
            base = offset - *distance;
            break;
        }
        case 7:       // Reference delta names its base by object ID.
            if (hashSize_ > raw.size() - object->headerLength)
                return {};
            base = PackOffset(index_, Bytes(raw).substr(object->headerLength, hashSize_));
            object->headerLength += hashSize_;
            if (!base || *base == offset)
                return {};
            break;
        default:
            return {};
        }

        auto data = Inflate(Bytes(raw).substr(object->headerLength), object->size, cancel_);
        if (!data || data->size() != object->size)
            return {};
        std::string().swap(raw);
        if (!base)
            return data;
        const auto original = ReadObject(*base, depth + 1);
        return original ? ApplyDelta(*original, *data, cancel_) : std::nullopt;
    }

    wxString path_;
    Bytes index_;
    std::size_t hashSize_;
    const Cancel& cancel_;
    FileRevision revision_;
    std::size_t remaining_ = PackReadLimit;
};

std::optional<std::string> ReadPackedBlob(const fs::path& objects, Bytes id, const Cancel& cancel)
{
    const auto directory = objects / "pack";
    std::error_code error;
    if (fs::canonical(directory, error) != directory || error)
        return {};

    std::size_t remaining = PackReadLimit;
    unsigned visited = 0;
    fs::directory_iterator entry(directory, error), end;
    for (; !error && entry != end && visited < 256 && remaining && !Cancelled(cancel); entry.increment(error)) {
        auto path = entry->path();
        ++visited;
        if (path.extension() != ".idx")
            continue;
        std::string index;
        FileRevision revision;
        wxString readError;
        if (!ReadLocalFileBytes(AsWx(path), index, revision, readError, remaining))
            continue;
        remaining -= index.size();
        const auto offset = PackOffset(index, id);
        if (offset) {
            path.replace_extension(".pack");
            GitPack pack(AsWx(path), index, id.size(), cancel);
            return pack.Read(*offset);
        }
    }
    return {};
}

std::optional<std::string> ReadIndexBlob(const GitIndexFile& index, const Cancel& cancel)
{
    if (index.objectId.empty())
        return std::string{};
    const auto metadata = index.directory.utf8_str();
    if (!metadata.data())
        return {};
    const auto objects = fs::u8path(metadata.data(), metadata.data() + metadata.length()) / "objects";
    auto blob = ReadLooseBlob(objects, index.objectId, cancel);
    if (!blob && !Cancelled(cancel))
        blob = ReadPackedBlob(objects, index.objectId, cancel);
    return blob;
}

}  // namespace

bool ReadGitBaseline(const wxString& project, const wxString& file, std::string& baseline,
                     wxString& error, const std::atomic<bool>& cancel)
{
    error.clear();
    baseline.clear();
    if (Cancelled(cancel) || project.empty() || file.empty())
        return false;
    const auto index = ReadGitIndexFile(project, file, cancel);
    if (Cancelled(cancel) || index.directory.empty() || !index.error.empty()) {
        error = index.error;
        return false;
    }
    const auto blob = ReadIndexBlob(index, cancel);
    if (Cancelled(cancel))
        return false;
    if (!blob) {
        error = "The staged Git file is unavailable in this local object store.";
        return false;
    }
    std::string decoded;
    if (!DecodeStoredText(*blob, decoded)) {
        error = "The staged Git file cannot be read as Unicode text.";
        return false;
    }
    if (decoded.size() > diffByteLimit) {
        error = "The staged Git file exceeds the 2 MiB comparison limit.";
        return false;
    }
    baseline = std::move(decoded);
    return true;
}

GitChanges FindGitChanges(const wxString& project, const wxString& file, std::string_view utf8,
                         const std::atomic<bool>& cancel)
{
    GitChanges result;
    if (Cancelled(cancel) || project.empty() || file.empty())
        return result;
    if (utf8.size() > diffByteLimit) {
        result.status = "Git line markers are unavailable for files larger than 2 MiB.";
        return result;
    }

    std::string baseline;
    if (!ReadGitBaseline(project, file, baseline, result.status, cancel))
        return result;

    const auto diff = CompareText(baseline, utf8, cancel);
    if (Cancelled(cancel))
        return result;
    result.available = diff.available;
    if (!diff.available)
        result.status = "Git line markers are unavailable for files with more than 200,000 lines.";
    else if (diff.limited)
        result.status = "Large Git changes are shown as a single block.";

    const int lastLine = std::max(0, diff.afterLines - 1);
    for (const auto& hunk : diff.hunks) {
        const int replaced = std::min(hunk.beforeCount, hunk.afterCount);
        for (int i = 0; i < hunk.afterCount; ++i)
            result.lines.push_back({hunk.afterStart + i, i < replaced ? GitChangeKind::Modified : GitChangeKind::Added});
        if (hunk.beforeCount > replaced)
            result.lines.push_back({std::min(hunk.afterStart + hunk.afterCount, lastLine), GitChangeKind::Deleted});
    }
    return result;
}

}  // namespace edlite
