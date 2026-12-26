// SPDX-License-Identifier: GPL-3.0-only

#include "Settings.h"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/clrpicker.h>
#include <wx/config.h>
#include <wx/dialog.h>
#include <wx/dirdlg.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/fontpicker.h>
#include <wx/listbox.h>
#include <wx/msgdlg.h>
#include <wx/notebook.h>
#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/slider.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/tokenzr.h>

#include <algorithm>
#include <iterator>

namespace edlite {

// Shared path rules implemented alongside the application's file commands.
bool SamePath(const wxString& first, const wxString& second);
wxString CanonicalFolder(const wxString& path);

namespace {

struct ServerSetting {
    const char* key;
    const char* label;
    ServerSettings Settings::*member;
};

constexpr ServerSetting servers[] = {
    {"/Completion/Pyrefly", "Pyrefly (Python)", &Settings::pyrefly},
    {"/Completion/Clangd", "clangd (C/C++)", &Settings::clangd},
    {"/Completion/RustAnalyzer", "rust-analyzer (Rust)", &Settings::rustAnalyzer},
    {"/Completion/Gopls", "gopls (Go)", &Settings::gopls},
    {"/Completion/TypeScript", "TypeScript language server", &Settings::typescriptServer},
};

struct SettingsPage {
    wxScrolledWindow* window;
    wxBoxSizer* layout;
};

SettingsPage AddPage(wxNotebook& tabs, const wxString& label)
{
    auto* page = new wxScrolledWindow(&tabs, wxID_ANY);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    page->SetScrollRate(0, 12);
    page->SetSizer(layout);
    tabs.AddPage(page, label);
    return {page, layout};
}

void ReadServer(wxConfigBase& config, const wxString& key, ServerSettings& server)
{
    config.Read(key + "/Enabled", &server.enabled, server.enabled);
    config.Read(key + "/Executable", &server.executable, server.executable);
    config.Read(key + "/Arguments", &server.arguments, server.arguments);
}

void WriteServer(wxConfigBase& config, const wxString& key, const ServerSettings& server)
{
    config.Write(key + "/Enabled", server.enabled);
    config.Write(key + "/Executable", server.executable);
    config.Write(key + "/Arguments", server.arguments);
}

wxString ColorKey(std::size_t index)
{
    return wxString::Format("/Colors/%zu", index);
}

constexpr auto trustedFolderCountKey = "/TrustedFolders/Count";

long TrustedFolderCount(const wxConfigBase& config)
{
    return std::clamp(config.ReadLong(trustedFolderCountKey, 0), 0L,
                      static_cast<long>(Settings::maxTrustedFolders));
}

wxString TrustedFolderKey(long index)
{
    return wxString::Format("/TrustedFolders/Folder%ld", index);
}

wxCheckBox* AddCheckBox(wxWindow* parent, wxSizer& layout, const wxString& label,
                       bool checked, int border = wxTOP, int spacing = 6)
{
    auto* checkbox = new wxCheckBox(parent, wxID_ANY, label);
    checkbox->SetValue(checked);
    layout.Add(checkbox, 0, border, spacing);
    return checkbox;
}

struct ServerFields {
    wxCheckBox* enabled;
    wxTextCtrl* executable;
    wxTextCtrl* arguments;

    ServerSettings Read() const
    {
        wxString path = executable->GetValue();
        path.Trim().Trim(false);
        return {enabled->GetValue(), path, arguments->GetValue()};
    }
};

wxTextCtrl* AddTextField(wxWindow* parent, wxSizer& column, const wxString& label,
                         const wxString& value, int height = -1)
{
    column.Add(new wxStaticText(parent, wxID_ANY, label), 0, wxTOP | wxBOTTOM, 3);
    auto* field = new wxTextCtrl(parent, wxID_ANY, value, wxDefaultPosition,
        wxSize(-1, height), height < 0 ? 0 : wxTE_MULTILINE | wxTE_DONTWRAP);
    column.Add(field, 0, wxEXPAND | wxBOTTOM, 6);
    return field;
}

ServerFields AddServerFields(wxWindow* parent, wxSizer& column, const wxString& name,
                             const ServerSettings& server)
{
    auto* enabled = AddCheckBox(parent, column, "Enable " + name, server.enabled);
    auto* executable = AddTextField(parent, column, "Executable name or full path", server.executable);
    auto* arguments = AddTextField(parent, column, "Extra arguments, one per line",
                                   server.arguments, parent->FromDIP(49));
    return {enabled, executable, arguments};
}

wxListBox* AddTrustedFoldersPage(wxNotebook& tabs, const wxArrayString& folders)
{
    auto* page = new wxPanel(&tabs);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    page->SetSizer(layout);
    auto* instructions = new wxStaticText(page, wxID_ANY,
        "Approve specific workspace folders for code intelligence. Language servers can read project files "
        "and run tools with your account's permissions. Changes are saved when you click OK.");
    instructions->Wrap(page->FromDIP(400));
    layout->Add(instructions, 0, wxEXPAND | wxALL, 8);

    auto* list = new wxListBox(page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                               folders, wxLB_SINGLE | wxLB_HSCROLL);
    list->SetName("Trusted folders");
    layout->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, 8);
    auto* buttons = new wxBoxSizer(wxHORIZONTAL);
    auto* add = new wxButton(page, wxID_ANY, "Add Folder...");
    auto* remove = new wxButton(page, wxID_ANY, "Remove");
    buttons->Add(add, 0, wxRIGHT, 8);
    buttons->Add(remove);
    layout->Add(buttons, 0, wxALL, 8);
    remove->Disable();

    add->Bind(wxEVT_BUTTON, [page, list, add, remove](wxCommandEvent&) {
        wxDirDialog chooser(page, "Choose a folder to trust", {}, wxDD_DIR_MUST_EXIST);
        if (chooser.ShowModal() != wxID_OK)
            return;
        const auto folder = CanonicalTrustDirectory(chooser.GetPath());
        if (folder.empty()) {
            wxMessageBox("Choose an existing folder.", "Trusted Folders", wxOK | wxICON_WARNING, page);
            return;
        }
        int index = TrustedFolderIndex(list->GetStrings(), folder);
        if (index == wxNOT_FOUND)
            index = list->Append(folder);
        list->SetSelection(index);
        remove->Enable(index != wxNOT_FOUND);
        add->Enable(list->GetCount() < Settings::maxTrustedFolders);
    });
    remove->Bind(wxEVT_BUTTON, [list, add, remove](wxCommandEvent&) {
        const int index = list->GetSelection();
        if (index != wxNOT_FOUND)
            list->Delete(static_cast<unsigned>(index));
        remove->Enable(list->GetSelection() != wxNOT_FOUND);
        add->Enable();
    });
    list->Bind(wxEVT_LISTBOX, [remove](wxCommandEvent& event) {
        remove->Enable(event.GetSelection() != wxNOT_FOUND);
    });
    add->Enable(list->GetCount() < Settings::maxTrustedFolders);
    tabs.AddPage(page, "Trusted Folders");
    return list;
}

}  // namespace

int TrustedFolderIndex(const wxArrayString& folders, const wxString& path)
{
    if (path.empty())
        return wxNOT_FOUND;
    for (std::size_t index = 0; index < folders.size(); ++index) {
        if (SamePath(folders[index], path))
            return static_cast<int>(index);
    }
    return wxNOT_FOUND;
}

wxString CanonicalTrustDirectory(const wxString& path)
{
    if (path.empty() || path.find(wxUniChar(0)) != wxString::npos)
        return {};
    const auto folder = CanonicalFolder(path);
    return !folder.empty() && wxDirExists(folder) ? folder : wxString();
}

wxArrayString ServerSettings::ArgumentList() const
{
    wxArrayString result;
    wxStringTokenizer lines(arguments, "\n", wxTOKEN_STRTOK);
    while (lines.HasMoreTokens()) {
        wxString argument = lines.GetNextToken();
        argument.Trim().Trim(false);
        if (!argument.empty())
            result.Add(argument);
    }
    return result;
}

Settings::Settings() : font(wxFontInfo(11).Family(wxFONTFAMILY_TELETYPE))
{
}

void Settings::Load()
{
    auto& config = *wxConfigBase::Get();
    wxString description;
    wxFont savedFont;
    if (config.Read("/Editor/Font", &description) && savedFont.SetNativeFontInfo(description))
        font = savedFont;
    config.Read("/Editor/SpellCheck", &spellCheck, false);
    config.Read("/Editor/SpellDictionary", &spellDictionary, "");
    config.Read("/Editor/HardTabs", &hardTabs, false);
    config.Read("/Editor/AutoIndent", &autoIndent, true);
    config.Read("/Editor/RememberSession", &rememberSession, false);
    indentWidth = static_cast<int>(std::clamp(config.ReadLong("/Editor/IndentWidth", 4), 1L, 16L));
    long opacity = minimapOpacity;
    config.Read("/Editor/MinimapOpacity", &opacity, opacity);
    minimapOpacity = static_cast<int>(std::clamp(opacity, 15L, 100L));
    long zoom = minimapZoom;
    config.Read("/Editor/MinimapZoom", &zoom, zoom);
    minimapZoom = static_cast<int>(std::clamp<long>(zoom, minMinimapZoom, maxMinimapZoom));
    for (std::size_t i = 0; i < colors.size(); ++i) {
        if (!config.Read(ColorKey(i), &description))
            continue;
        wxColour color(description);
        if (color.IsOk())
            colors[i] = color;
    }
    config.Read("/Completion/Automatic", &automaticCompletion, true);
    long delay = completionDelayMs;
    config.Read("/Completion/DelayMs", &delay, delay);
    completionDelayMs = static_cast<int>(std::clamp(delay, 1L, static_cast<long>(maxCompletionDelayMs)));
    for (const auto& server : servers)
        ReadServer(config, server.key, this->*server.member);
    config.Read("/Completion/ClangdBackgroundIndex", &clangdBackgroundIndex, false);
    config.Read("/Completion/PythonInterpreter", &pythonInterpreter, "");
    config.Read("/Completion/VhdlRoots", &vhdlRoots, "");
    config.Read("/Completion/MatlabRoots", &matlabRoots, "");

    trustedFolders.Clear();
    const long count = TrustedFolderCount(config);
    const bool expandEnvironment = config.IsExpandingEnvVars();
    config.SetExpandEnvVars(false);
    for (long index = 0; index < count; ++index) {
        wxString folder;
        // Keep the approved path as recorded, even if it is temporarily unavailable.
        // Resolving it here could turn an old approval into trust for a new symlink target.
        if (config.Read(TrustedFolderKey(index), &folder) && !folder.empty()
            && folder.find(wxUniChar(0)) == wxString::npos && wxFileName::DirName(folder).IsAbsolute()
            && TrustedFolderIndex(trustedFolders, folder) == wxNOT_FOUND) {
            trustedFolders.Add(folder);
        }
    }
    config.SetExpandEnvVars(expandEnvironment);
}

bool Settings::Save() const
{
    auto& config = *wxConfigBase::Get();
    config.Write("/Editor/Font", font.GetNativeFontInfoDesc());
    config.Write("/Editor/SpellCheck", spellCheck);
    config.Write("/Editor/SpellDictionary", spellDictionary);
    config.Write("/Editor/HardTabs", hardTabs);
    config.Write("/Editor/AutoIndent", autoIndent);
    config.Write("/Editor/IndentWidth", static_cast<long>(indentWidth));
    config.Write("/Editor/RememberSession", rememberSession);
    config.Write("/Editor/MinimapOpacity", static_cast<long>(minimapOpacity));
    config.Write("/Editor/MinimapZoom", static_cast<long>(minimapZoom));
    for (std::size_t i = 0; i < colors.size(); ++i)
        config.Write(ColorKey(i), colors[i].GetAsString(wxC2S_HTML_SYNTAX));
    config.Write("/Completion/Automatic", automaticCompletion);
    config.Write("/Completion/DelayMs", static_cast<long>(completionDelayMs));
    for (const auto& server : servers)
        WriteServer(config, server.key, this->*server.member);
    config.Write("/Completion/ClangdBackgroundIndex", clangdBackgroundIndex);
    config.Write("/Completion/PythonInterpreter", pythonInterpreter);
    config.Write("/Completion/VhdlRoots", vhdlRoots);
    config.Write("/Completion/MatlabRoots", matlabRoots);

    const long previousCount = TrustedFolderCount(config);
    const long count = static_cast<long>(std::min(trustedFolders.size(), maxTrustedFolders));
    bool saved = true;
    for (long index = 0; index < count; ++index)
        saved = config.Write(TrustedFolderKey(index), trustedFolders[static_cast<std::size_t>(index)]) && saved;
    for (long index = count; index < previousCount; ++index) {
        const auto key = TrustedFolderKey(index);
        if (config.HasEntry(key))
            saved = config.DeleteEntry(key, false) && saved;
    }
    saved = config.Write(trustedFolderCountKey, count) && saved;
    return config.Flush() && saved;
}

bool EditSettings(wxWindow* parent, Settings& settings)
{
    wxDialog dialog(parent, wxID_ANY, "edlite Settings", wxDefaultPosition,
                    wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* outer = new wxBoxSizer(wxVERTICAL);
    auto* tabs = new wxNotebook(&dialog, wxID_ANY);
    outer->Add(tabs, 1, wxEXPAND | wxALL, 8);
    outer->Add(dialog.CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 8);
    dialog.SetSizer(outer);

    auto [editor, editorLayout] = AddPage(*tabs, "Editor");
    editorLayout->Add(new wxStaticText(editor, wxID_ANY, "Editor font and size"), 0, wxALL, 8);
    auto* font = new wxFontPickerCtrl(editor, wxID_ANY, settings.font, wxDefaultPosition,
        wxDefaultSize, wxFNTP_DEFAULT_STYLE | wxFNTP_USE_TEXTCTRL);
    editorLayout->Add(font, 0, wxEXPAND | wxLEFT | wxRIGHT, 8);
    auto* textSettings = new wxBoxSizer(wxVERTICAL);
    editorLayout->Add(textSettings, 0, wxEXPAND | wxALL, 8);
    auto* dictionary = AddTextField(editor, *textSettings, "Spell dictionary (.dic, optional)",
                                    settings.spellDictionary);
    auto* minimapSettings = new wxGridSizer(2, 0, editor->FromDIP(12));
    textSettings->Add(minimapSettings, 0, wxEXPAND);
    const auto addMinimapSlider = [parent = editor, minimapSettings](const wxString& label, int value,
                                                                    int minimum, int maximum) {
        auto* column = new wxBoxSizer(wxVERTICAL);
        minimapSettings->Add(column, 0, wxEXPAND);
        column->Add(new wxStaticText(parent, wxID_ANY, label), 0, wxTOP | wxBOTTOM, 3);
        auto* slider = new wxSlider(parent, wxID_ANY, value, minimum, maximum,
                                    wxDefaultPosition, wxDefaultSize, wxSL_HORIZONTAL | wxSL_LABELS);
        slider->SetName(label);
        column->Add(slider, 0, wxEXPAND);
        return slider;
    };
    auto* opacity = addMinimapSlider("Minimap text opacity (%)", settings.minimapOpacity, 15, 100);
    auto* zoom = addMinimapSlider("Minimap zoom (%)", settings.minimapZoom,
                                  Settings::minMinimapZoom, Settings::maxMinimapZoom);
    zoom->SetToolTip("Preview text size as a percentage of the editor font size.");
    auto* indentation = new wxBoxSizer(wxHORIZONTAL);
    textSettings->Add(indentation, 0, wxTOP | wxEXPAND, 8);
    indentation->Add(new wxStaticText(editor, wxID_ANY, "Indent and tab width"),
                     0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    auto* indentWidth = new wxSpinCtrl(editor, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                       wxDefaultSize, wxSP_ARROW_KEYS, 1, 16, settings.indentWidth);
    indentation->Add(indentWidth);
    auto* hardTabs = AddCheckBox(editor, *textSettings, "Indent with tabs (always used for Makefiles and Go)",
                                 settings.hardTabs);
    auto* autoIndent = AddCheckBox(editor, *textSettings, "Copy indentation when pressing Enter", settings.autoIndent);
    auto* rememberSession = AddCheckBox(editor, *textSettings, "Keep a local session and crash recovery copy",
                                        settings.rememberSession);

    auto [colors, colorLayout] = AddPage(*tabs, "Syntax Colors");
    auto* grid = new wxFlexGridSizer(2, 5, 12);
    grid->AddGrowableCol(0);
    std::array<wxColourPickerCtrl*, static_cast<std::size_t>(ColorRole::Count)> pickers{};
    for (std::size_t i = 0; i < pickers.size(); ++i) {
        grid->Add(new wxStaticText(colors, wxID_ANY, ColorRoleLabel(static_cast<ColorRole>(i))),
                  0, wxALIGN_CENTER_VERTICAL);
        pickers[i] = new wxColourPickerCtrl(colors, wxID_ANY, settings.colors[i]);
        grid->Add(pickers[i], 0, wxEXPAND);
    }
    colorLayout->Add(grid, 0, wxEXPAND | wxALL, 8);
    auto* resetColors = new wxButton(colors, wxID_ANY, "Restore Default Colors");
    auto* darkColors = new wxButton(colors, wxID_ANY, "Use Dark Colors");
    auto* presets = new wxBoxSizer(wxHORIZONTAL);
    presets->Add(resetColors, 0, wxRIGHT, 8);
    presets->Add(darkColors);
    colorLayout->Add(presets, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
    const auto bindPalette = [&pickers](wxButton* button, Palette (*palette)()) {
        button->Bind(wxEVT_BUTTON, [&pickers, palette](wxCommandEvent&) {
            const auto colors = palette();
            for (std::size_t i = 0; i < pickers.size(); ++i)
                pickers[i]->SetColour(colors[i]);
        });
    };
    bindPalette(resetColors, DefaultPalette);
    bindPalette(darkColors, DarkPalette);

    auto [completion, completionLayout] = AddPage(*tabs, "Autocomplete");
    auto* fields = new wxBoxSizer(wxVERTICAL);
    completionLayout->Add(fields, 0, wxEXPAND | wxALL, 8);
    auto* automatic = AddCheckBox(completion, *fields, "Show suggestions while typing",
                                   settings.automaticCompletion, wxBOTTOM, 4);
    auto* delayRow = new wxBoxSizer(wxHORIZONTAL);
    auto* delayLabel = new wxStaticText(completion, wxID_ANY, "Suggestion delay (ms)");
    delayRow->Add(delayLabel, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    auto* delay = new wxSpinCtrl(completion, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                 wxDefaultSize, wxSP_ARROW_KEYS, 1, Settings::maxCompletionDelayMs,
                                 settings.completionDelayMs);
    delay->SetName(delayLabel->GetLabel());
    delay->SetToolTip("Wait after the last typed character before requesting suggestions.");
    delayRow->Add(delay);
    fields->Add(delayRow, 0, wxBOTTOM, 4);
    wxTextCtrl* interpreter = nullptr;
    wxCheckBox* backgroundIndex = nullptr;
    std::array<ServerFields, std::size(servers)> serverFields;
    for (std::size_t i = 0; i < serverFields.size(); ++i) {
        const auto& server = servers[i];
        serverFields[i] = AddServerFields(completion, *fields, server.label, settings.*server.member);
        if (server.member == &Settings::pyrefly)
            interpreter = AddTextField(completion, *fields, "Python interpreter path (optional)",
                                       settings.pythonInterpreter);
        if (server.member == &Settings::clangd)
            backgroundIndex = AddCheckBox(completion, *fields, "Allow clangd to write its background index",
                                          settings.clangdBackgroundIndex);
    }
    auto* vhdl = AddTextField(completion, *fields, "VHDL library paths, one per line",
                              settings.vhdlRoots, completion->FromDIP(56));
    auto* matlab = AddTextField(completion, *fields, "MATLAB / Octave library paths, one per line",
                                settings.matlabRoots, completion->FromDIP(56));
    auto* trusted = AddTrustedFoldersPage(*tabs, settings.trustedFolders);

    dialog.SetMinSize(dialog.FromDIP(wxSize(455, 340)));
    dialog.SetSize(dialog.FromDIP(wxSize(525, 590)));
    dialog.CentreOnParent();
    if (dialog.ShowModal() != wxID_OK)
        return false;

    settings.font = font->GetSelectedFont();
    settings.spellDictionary = dictionary->GetValue();
    settings.spellDictionary.Trim().Trim(false);
    settings.minimapOpacity = opacity->GetValue();
    settings.minimapZoom = zoom->GetValue();
    settings.indentWidth = indentWidth->GetValue();
    settings.hardTabs = hardTabs->GetValue();
    settings.autoIndent = autoIndent->GetValue();
    settings.rememberSession = rememberSession->GetValue();
    for (std::size_t i = 0; i < pickers.size(); ++i)
        settings.colors[i] = pickers[i]->GetColour();
    settings.automaticCompletion = automatic->GetValue();
    settings.completionDelayMs = delay->GetValue();
    for (std::size_t i = 0; i < serverFields.size(); ++i)
        settings.*servers[i].member = serverFields[i].Read();
    settings.clangdBackgroundIndex = backgroundIndex->GetValue();
    settings.pythonInterpreter = interpreter->GetValue();
    settings.pythonInterpreter.Trim().Trim(false);
    settings.vhdlRoots = vhdl->GetValue();
    settings.matlabRoots = matlab->GetValue();
    settings.trustedFolders = trusted->GetStrings();
    return true;
}

}  // namespace edlite
