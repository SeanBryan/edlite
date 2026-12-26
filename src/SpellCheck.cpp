// SPDX-License-Identifier: GPL-3.0-only

#include "SpellCheck.h"

#include "Completion.h"
#include "Settings.h"
#include "UnicodeWordRanges.h"

#include <wx/dynlib.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/strconv.h>

#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#endif

#include <algorithm>
#include <iterator>
#include <map>
#include <string_view>

namespace edlite {
namespace {

constexpr int spellIndicator = 20;
constexpr int bytesPerSlice = 12 * 1024;
constexpr std::size_t cachedWordLimit = 4096;
constexpr std::size_t suggestionLimit = 8;

bool LoadDictionaryLibrary(wxDynamicLibrary& library, const wxString& name)
{
#ifdef __WXMSW__
    const wxFileName app(wxStandardPaths::Get().GetExecutablePath());
    const wxFileName candidate(app.GetPath(), name);
    HMODULE handle = nullptr;
    if (candidate.IsAbsolute() && !candidate.GetFullPath().StartsWith("\\\\")) {
        const wxString volume = candidate.GetVolume() + ":\\";
        const auto type = ::GetDriveTypeW(volume.wc_str());
        if (type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_CDROM
            || type == DRIVE_RAMDISK) {
            handle = ::LoadLibraryExW(candidate.GetFullPath().wc_str(), nullptr,
                                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
    }
    if (!handle) {
        wchar_t directory[MAX_PATH + 1]{};
        const auto length = ::GetSystemDirectoryW(directory, static_cast<UINT>(std::size(directory)));
        if (length && length < std::size(directory)) {
            const wxFileName systemLibrary(wxString(directory, length), name);
            handle = ::LoadLibraryExW(systemLibrary.GetFullPath().wc_str(), nullptr,
                                     LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
    }
    if (handle)
        library.Attach(handle);
    return handle != nullptr;
#else
    return library.Load(name, wxDL_VERBATIM | wxDL_QUIET);
#endif
}

wxString DefaultDictionary(const wxString& libraryPath)
{
    const auto filenameIn = [](const wxString& directory) {
        return wxFileName(directory, "en_US.dic").GetFullPath();
    };
    if (!libraryPath.empty()) {
        wxFileName library(libraryPath);
        library.AppendDir("..");
        library.AppendDir("share");
        library.AppendDir("hunspell");
        const auto candidate = filenameIn(library.GetPath());
        if (wxFileExists(candidate))
            return candidate;
    }
    const auto executable = wxFileName(wxStandardPaths::Get().GetExecutablePath());
    const auto candidate = filenameIn(executable.GetPath());
    if (wxFileExists(candidate))
        return candidate;
#ifndef __WXMSW__
    for (const auto* directory : {"/usr/share/hunspell", "/usr/local/share/hunspell",
                                  "/usr/share/myspell/dicts", "/usr/share/myspell"}) {
        const auto path = filenameIn(directory);
        if (wxFileExists(path))
            return path;
    }
#endif
    return {};
}

wxString DictionaryFilename(const wxString& path)
{
#ifdef __WXMSW__
    // Hunspell accepts UTF-8 paths with the standard extended Windows prefix.
    if (path.StartsWith("\\\\?\\"))
        return path;
    if (path.StartsWith("\\\\"))
        return "\\\\?\\UNC\\" + path.Mid(2);
    return "\\\\?\\" + path;
#else
    return path;
#endif
}

unicode::WordClass Classify(unsigned codePoint)
{
    using unicode::WordClass;
    if ((codePoint >= 'a' && codePoint <= 'z') || (codePoint >= 'A' && codePoint <= 'Z'))
        return WordClass::Letter;
    if (codePoint >= '0' && codePoint <= '9')
        return WordClass::Number;
    if (codePoint < 0x80)
        return WordClass::Other;
    const auto first = std::begin(unicode::wordRanges);
    const auto end = std::end(unicode::wordRanges);
    const auto found = std::lower_bound(first, end, codePoint,
        [](const auto& range, unsigned value) { return range.last < value; });
    return found != end && found->first <= codePoint ? found->category : WordClass::Other;
}

bool IsApostrophe(unsigned codePoint)
{
    return codePoint == '\'' || codePoint == 0x2019;
}

bool IsWordPiece(unsigned codePoint)
{
    return codePoint == '_' || IsApostrophe(codePoint) || Classify(codePoint) != unicode::WordClass::Other;
}

wxString DictionaryWord(wxString word)
{
    word.Replace(wxString(wxUniChar(0x2019)), "'");
    return word;
}

struct CodePoint {
    unsigned value;
    std::size_t width;
};

CodePoint Decode(std::string_view bytes)
{
    const auto lead = static_cast<unsigned char>(bytes.front());
    if (lead < 0x80)
        return {lead, 1};
    const CodePoint invalid{0xfffd, 1};
    const std::size_t width = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
    if (lead < 0xc2 || lead > 0xf4 || width > bytes.size())
        return invalid;
    unsigned value = lead & (0x7fu >> width);
    for (std::size_t i = 1; i < width; ++i) {
        const auto continuation = static_cast<unsigned char>(bytes[i]);
        if ((continuation & 0xc0) != 0x80)
            return invalid;
        value = (value << 6) | (continuation & 0x3f);
    }
    constexpr unsigned minimum[] = {0, 0, 0x80, 0x800, 0x10000};
    if (value < minimum[width] || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
        return invalid;
    return {value, width};
}

bool AdjacentWordPiece(Editor& editor, int position)
{
    if (position < 0 || position >= editor.GetLength())
        return false;
    const int end = editor.PositionAfter(position);
    const auto bytes = editor.GetTextRangeRaw(position, end);
    return end > position && bytes.data()
        && IsWordPiece(Decode(std::string_view(bytes.data(), end - position)).value);
}

}  // namespace

class SpellCheck::Dictionary {
public:
    ~Dictionary()
    {
        if (handle_)
            destroy_(handle_);
    }

    bool Open(const wxString& configuredPath, wxString& error)
    {
#ifdef __WXMSW__
        const char* names[] = {"libhunspell-1.7-0.dll", "libhunspell-1.8-0.dll", "hunspell.dll"};
#else
        const char* names[] = {"libhunspell-1.7.so.0", "libhunspell-1.8.so.0",
                               "libhunspell-1.6.so.0", "libhunspell.so"};
#endif
        void* createSymbol = nullptr;
        for (const auto* name : names) {
            if (!LoadDictionaryLibrary(library_, name))
                continue;
            createSymbol = library_.GetSymbol("Hunspell_create");
            destroy_ = reinterpret_cast<Destroy>(library_.GetSymbol("Hunspell_destroy"));
            spell_ = reinterpret_cast<Spell>(library_.GetSymbol("Hunspell_spell"));
            encoding_ = reinterpret_cast<Encoding>(library_.GetSymbol("Hunspell_get_dic_encoding"));
            suggest_ = reinterpret_cast<Suggest>(library_.GetSymbol("Hunspell_suggest"));
            freeList_ = reinterpret_cast<FreeList>(library_.GetSymbol("Hunspell_free_list"));
            if (createSymbol && destroy_ && spell_ && encoding_)
                break;
            library_.Unload();
            createSymbol = nullptr;
        }
        if (!createSymbol) {
            error = "Spell check needs the Hunspell runtime.";
            return false;
        }

        wxString libraryPath;
        wxDynamicLibrary::GetModuleFromAddress(createSymbol, &libraryPath);
        const wxString path = configuredPath.empty() ? DefaultDictionary(libraryPath) : configuredPath;
        if (path.empty()) {
            error = "Install a Hunspell dictionary or select its .dic path in Settings.";
            return false;
        }

        wxFileName affix(path);
        affix.Normalize(wxPATH_NORM_TILDE);
        if (!affix.IsAbsolute()) {
            error = "Set the absolute path to the spell-check dictionary in Settings.";
            return false;
        }
        affix.Normalize(wxPATH_NORM_DOTS);
        affix.SetExt("aff");
        wxFileName words(affix);
        words.SetExt("dic");
        if (!affix.FileExists() || !words.FileExists()) {
            error = "Spell check needs matching .aff and .dic files.";
            return false;
        }

        const wxString affixName = DictionaryFilename(affix.GetFullPath());
        const wxString wordsName = DictionaryFilename(words.GetFullPath());
        const auto affixPath = affixName.utf8_str();
        const auto wordsPath = wordsName.utf8_str();
        const auto create = reinterpret_cast<Create>(createSymbol);
        handle_ = create(affixPath.data(), wordsPath.data());
        if (!handle_) {
            error = "Hunspell could not open the selected dictionary.";
            return false;
        }
        const auto* encoding = encoding_(handle_);
        if (encoding)
            conversion_ = std::make_unique<wxCSConv>(wxString::FromAscii(encoding));
        return true;
    }

    bool Accepts(const wxString& word)
    {
        const auto match = words_.find(word);
        if (match != words_.end())
            return match->second;

        const wxString normalized = DictionaryWord(word);
        const auto encoded = normalized.mb_str(Converter());
        // The configured dictionary may not represent every letter in the file.
        const bool accepted = !encoded.data() || spell_(handle_, encoded.data()) != 0;
        if (words_.size() < cachedWordLimit)
            words_.emplace(word, accepted);
        return accepted;
    }

    std::vector<wxString> Suggestions(const wxString& word) const
    {
        std::vector<wxString> suggestions;
        const wxString normalized = DictionaryWord(word);
        const auto encoded = normalized.mb_str(Converter());
        if (!suggest_ || !freeList_ || !encoded.data())
            return suggestions;
        char** list = nullptr;
        const int count = suggest_(handle_, &list, encoded.data());
        const auto release = [this, count](char** entries) { freeList_(handle_, &entries, count); };
        const std::unique_ptr<char*, decltype(release)> owned(list, release);
        for (int i = 0; list && i < count && suggestions.size() < suggestionLimit; ++i) {
            if (!list[i])
                continue;
            const wxString suggestion(list[i], Converter());
            if (!suggestion.empty() && suggestion.Find('\n') == wxNOT_FOUND
                && suggestion.Find('\r') == wxNOT_FOUND && suggestion.Find('\t') == wxNOT_FOUND
                && std::find(suggestions.begin(), suggestions.end(), suggestion) == suggestions.end())
                suggestions.push_back(suggestion);
        }
        return suggestions;
    }

private:
    const wxMBConv& Converter() const
    {
        return conversion_ ? static_cast<const wxMBConv&>(*conversion_)
                           : static_cast<const wxMBConv&>(wxConvUTF8);
    }

    // Hunspell's C API keeps the handle opaque. Loading it at runtime keeps
    // spell checking optional for Windows and Linux builds.
    using Create = void* (*)(const char*, const char*);
    using Destroy = void (*)(void*);
    using Spell = int (*)(void*, const char*);
    using Encoding = char* (*)(void*);
    using Suggest = int (*)(void*, char***, const char*);
    using FreeList = void (*)(void*, char***, int);

    wxDynamicLibrary library_;
    Destroy destroy_ = nullptr;
    Spell spell_ = nullptr;
    Encoding encoding_ = nullptr;
    Suggest suggest_ = nullptr;
    FreeList freeList_ = nullptr;
    void* handle_ = nullptr;
    std::unique_ptr<wxCSConv> conversion_;
    std::map<wxString, bool> words_;
};

SpellCheck::SpellCheck(const Settings& settings) : settings_(settings), timer_(this)
{
    Bind(wxEVT_TIMER, &SpellCheck::Tick, this, timer_.GetId());
}

SpellCheck::~SpellCheck()
{
    timer_.Stop();
}

void SpellCheck::ApplySettings()
{
    if (settings_.spellCheck && dictionary_ && dictionaryPath_ == settings_.spellDictionary) {
        if (editor_)
            TextChanged(*editor_);
        return;
    }

    timer_.Stop();
    ClearMarks();
    dictionary_.reset();
    status_.clear();
    if (settings_.spellCheck) {
        dictionary_ = std::make_unique<Dictionary>();
        if (!dictionary_->Open(settings_.spellDictionary, status_))
            dictionary_.reset();
        else
            dictionaryPath_ = settings_.spellDictionary;
    }
    if (editor_)
        TextChanged(*editor_);
}

void SpellCheck::Activate(Editor* editor)
{
    if (editor == editor_)
        return;
    timer_.Stop();
    ClearMarks();
    editor_ = editor;
    if (!editor_)
        return;
    editor_->IndicatorSetStyle(spellIndicator, wxSTC_INDIC_SQUIGGLE);
    editor_->IndicatorSetForeground(spellIndicator, wxColour(156, 57, 168));
    TextChanged(*editor_);
}

void SpellCheck::Forget(Editor& editor)
{
    if (&editor == editor_)
        Activate(nullptr);
}

void SpellCheck::TextChanged(Editor& editor)
{
    if (&editor != editor_ || !dictionary_)
        return;
    cursor_ = -1;
    timer_.StartOnce(180);
}

std::optional<SpellingSuggestions> SpellCheck::SuggestionsAt(Editor& editor, int position)
{
    if (&editor != editor_ || !dictionary_ || cursor_ < 0 || position < 0 || position > editor.GetLength())
        return std::nullopt;
    if (position == editor.GetLength() || !editor.IndicatorValueAt(spellIndicator, position)) {
        if (position == 0)
            return std::nullopt;
        position = editor.PositionBefore(position);
        if (!editor.IndicatorValueAt(spellIndicator, position))
            return std::nullopt;
    }
    const int start = editor.IndicatorStart(spellIndicator, position);
    const int end = editor.IndicatorEnd(spellIndicator, position);
    const wxString word = editor.GetTextRange(start, end);
    if (word.length() < 2 || word.length() > 80 || dictionary_->Accepts(word))
        return std::nullopt;
    return SpellingSuggestions{start, end, word, dictionary_->Suggestions(word)};
}

void SpellCheck::ClearMarks()
{
    if (!editor_ || !dictionary_)
        return;
    editor_->SetIndicatorCurrent(spellIndicator);
    editor_->IndicatorClearRange(0, editor_->GetLength());
}

void SpellCheck::Tick(wxTimerEvent&)
{
    if (!editor_ || !dictionary_)
        return;
    const int length = editor_->GetLength();
    if (cursor_ < 0) {
        ClearMarks();
        plainText_ = editor_->language == Language::Plain
            && wxFileName(editor_->path).GetExt().CmpNoCase("txt") == 0;
        comments_ = CommentStyles(editor_->language);
        if (!plainText_ && std::none_of(comments_.begin(), comments_.end(), [](bool v) { return v; }))
            return;
        // Check what the user can see first. Starting at an unstyled line
        // would force the lexer to process the whole preceding document here.
        const int top = editor_->DocLineFromVisible(editor_->GetFirstVisibleLine());
        const int visible = editor_->PositionFromLine(top);
        const bool canStartHere = plainText_ || visible < editor_->GetEndStyled();
        cursor_ = visible > 0 && visible < length && canStartHere ? visible : 0;
        scanEnd_ = length;
        wrapEnd_ = cursor_;
    }

    if (cursor_ >= scanEnd_)
        return;
    int end = cursor_ + std::min(bytesPerSlice, scanEnd_ - cursor_);
    if (end < scanEnd_) {
        const int lineStart = editor_->PositionFromLine(editor_->LineFromPosition(end));
        end = lineStart > cursor_ ? lineStart : editor_->PositionBefore(end);
    }
    if (!plainText_ && editor_->GetEndStyled() < end)
        editor_->Colourise(editor_->GetEndStyled(), end);
    CheckRange(cursor_, end);
    cursor_ = end;
    if (cursor_ == scanEnd_ && wrapEnd_ > 0) {
        cursor_ = 0;
        scanEnd_ = wrapEnd_;
        wrapEnd_ = 0;
    }
    if (cursor_ < scanEnd_)
        timer_.StartOnce(12);
}

void SpellCheck::CheckRange(int start, int end)
{
    using unicode::WordClass;
    const auto buffer = editor_->GetTextRangeRaw(start, end);
    if (!buffer.data())
        return;
    const std::string_view text(buffer.data(), end - start);
    const bool continuedAtEnd = AdjacentWordPiece(*editor_, end);
    bool partial = start > 0 && AdjacentWordPiece(*editor_, editor_->PositionBefore(start));
    editor_->SetIndicatorCurrent(spellIndicator);

    for (std::size_t next = 0; next < text.size();) {
        const auto [first, width] = Decode(text.substr(next));
        if (!IsWordPiece(first) || IsApostrophe(first)) {
            if (!IsApostrophe(first))
                partial = false;
            next += width;
            continue;
        }

        const auto firstByte = next;
        auto lastByte = next;
        std::size_t length = 0;
        bool natural = Classify(first) == WordClass::Letter;
        while (next < text.size()) {
            const auto [value, size] = Decode(text.substr(next));
            const auto category = Classify(value);
            const bool apostrophe = IsApostrophe(value);
            if (category == WordClass::Other && !apostrophe && value != '_')
                break;
            next += size;
            ++length;
            if (category == WordClass::Letter || category == WordClass::Mark)
                lastByte = next;
            else if (!apostrophe)
                natural = false;
        }
        if (partial || !natural || length < 2 || length >= 80
            || (next == text.size() && continuedAtEnd))
            continue;
        const wxString word = wxString::FromUTF8(text.data() + firstByte, lastByte - firstByte);
        if (word.length() < 2 || lastByte == firstByte + width)
            continue;

        const int wordStart = start + static_cast<int>(firstByte);
        const int wordEnd = start + static_cast<int>(lastByte);
        if (!plainText_) {
            const auto firstStyle = static_cast<unsigned char>(editor_->GetStyleAt(wordStart));
            const auto lastStyle = static_cast<unsigned char>(editor_->GetStyleAt(wordEnd - 1));
            if (!comments_[firstStyle] || !comments_[lastStyle])
                continue;
        }
        if (!dictionary_->Accepts(word))
            editor_->IndicatorFillRange(wordStart, wordEnd - wordStart);
    }
}

}  // namespace edlite
