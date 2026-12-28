// SPDX-License-Identifier: GPL-3.0-only

#include "MainFrame.h"

#include "AppIcon.h"
#include "EditorTools.h"
#include "RegexSearch.h"
#include "WindowChrome.h"

#include <wx/aboutdlg.h>
#include <wx/app.h>
#include <wx/aui/auibook.h>
#include <wx/choicdlg.h>
#include <wx/config.h>
#include <wx/dnd.h>
#include <wx/filename.h>
#include <wx/frame.h>
#include <wx/imaglist.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/splitter.h>
#include <wx/statline.h>
#include <wx/statusbr.h>
#include <wx/toolbar.h>
#include <wx/treectrl.h>
#include <wx/utils.h>
#include <wx/version.h>
#include <wx/versioninfo.h>
#include <wx/weakref.h>
#include <wx/artprov.h>
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <utility>
#include <vector>

#ifdef __WXMSW__
#include <wx/bitmap.h>
#include <wx/image.h>
#endif

namespace edlite {

namespace {

wxBitmap WithAlpha(wxBitmap bitmap)
{
#ifdef __WXMSW__
    if (bitmap.IsOk())
        bitmap.UseAlpha();
#endif
    return bitmap;
}

}  // namespace

#ifdef __WXMSW__
namespace {

wxBitmap MakeToolbarBackgroundTransparent(wxBitmap bitmap)
{
    static const bool imageHandlersInitialized = [] {
        wxInitAllImageHandlers();
        return true;
    }();
    (void)imageHandlersInitialized;

    wxImage image = bitmap.ConvertToImage();
    if (!image.IsOk())
        return bitmap;

    static unsigned int diagnosticImageIndex = 0;
    const unsigned int diagnosticImageId = diagnosticImageIndex++;
    image.SaveFile(wxString::Format("toolbar-input-%u.png", diagnosticImageId), wxBITMAP_TYPE_PNG);

    const int width = image.GetWidth();
    const int height = image.GetHeight();
    if (!image.HasAlpha())
        image.InitAlpha();
    unsigned char* pixels = image.GetData();
    unsigned char* alpha = image.GetAlpha();
    if (!pixels || !alpha)
        return bitmap;

    {
        const auto pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        for (std::size_t offset = 0; offset < pixelCount; ++offset) {
            const int x = static_cast<int>(offset % static_cast<std::size_t>(width));
            const int y = static_cast<int>(offset / static_cast<std::size_t>(width));
            if (!image.IsTransparent(x, y))
                continue;
            auto* pixel = pixels + offset * 3;
            alpha[offset] = wxIMAGE_ALPHA_TRANSPARENT;
            pixel[0] = 255;
            pixel[1] = 0;
            pixel[2] = 255;
        }
    }

    std::vector<wxPoint> pending;
    std::vector<bool> visited(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), false);
    pending.reserve(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    const auto addBackgroundPixel = [&](int x, int y) {
        const auto offset = static_cast<std::size_t>(y) * static_cast<std::size_t>(width)
            + static_cast<std::size_t>(x);
        if (visited[offset])
            return;
        auto* pixel = pixels + offset * 3;
        const bool transparent = alpha[offset] == wxIMAGE_ALPHA_TRANSPARENT;
        const bool black = pixel[0] <= 16 && pixel[1] <= 16 && pixel[2] <= 16;
        if (transparent || black) {
            visited[offset] = true;
            alpha[offset] = wxIMAGE_ALPHA_TRANSPARENT;
            pixel[0] = 255;
            pixel[1] = 0;
            pixel[2] = 255;
            pending.emplace_back(x, y);
        }
    };

    for (int x = 0; x < width; ++x) {
        addBackgroundPixel(x, 0);
        if (height > 1)
            addBackgroundPixel(x, height - 1);
    }
    for (int y = 1; y + 1 < height; ++y) {
        addBackgroundPixel(0, y);
        if (width > 1)
            addBackgroundPixel(width - 1, y);
    }

    if (pending.empty()) {
        image.SaveFile(wxString::Format("toolbar-output-%u.png", diagnosticImageId), wxBITMAP_TYPE_PNG);
        return bitmap;
    }

    while (!pending.empty()) {
        const wxPoint point = pending.back();
        pending.pop_back();
        if (point.x > 0)
            addBackgroundPixel(point.x - 1, point.y);
        if (point.x + 1 < width)
            addBackgroundPixel(point.x + 1, point.y);
        if (point.y > 0)
            addBackgroundPixel(point.x, point.y - 1);
        if (point.y + 1 < height)
            addBackgroundPixel(point.x, point.y + 1);
    }
    image.ClearAlpha();
    image.SetMaskColour(255, 0, 255);
    wxBitmap result(image);
    result.SetMask(new wxMask(result, wxColour(255, 0, 255)));
    image.SaveFile(wxString::Format("toolbar-output-%u.png", diagnosticImageId), wxBITMAP_TYPE_PNG);
    return result;
}

class TransparentToolbarBitmapBundle final : public wxBitmapBundleImpl {
public:
    explicit TransparentToolbarBitmapBundle(wxBitmapBundle source) : source_(std::move(source)) {}

    wxSize GetDefaultSize() const override { return source_.GetDefaultSize(); }

    wxSize GetPreferredBitmapSizeAtScale(double scale) const override
    {
        return source_.GetPreferredBitmapSizeAtScale(scale);
    }

    wxBitmap GetBitmap(const wxSize& size) override
    {
        return MakeToolbarBackgroundTransparent(source_.GetBitmap(size));
    }

private:
    wxBitmapBundle source_;
};

}  // namespace
#endif

wxString AbsolutePath(const wxString& path)
{
    wxFileName file(path);
    file.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
    return file.GetFullPath();
}

bool SamePath(const wxString& first, const wxString& second)
{
#ifdef __WXMSW__
    return first.CmpNoCase(second) == 0;
#else
    return first == second;
#endif
}

bool InsideFolder(const wxString& path, const wxString& folder)
{
    if (path.empty() || folder.empty())
        return false;
    wxFileName relative(path);
    if (!relative.MakeRelativeTo(folder) || !relative.IsRelative())
        return false;
    const auto components = relative.GetDirs();
    return components.empty() || components.front() != "..";
}

wxString CanonicalFolder(const wxString& path)
{
    const auto utf8 = path.utf8_str();
    if (!utf8 || path.empty())
        return {};
    std::error_code error;
    const auto native = std::filesystem::canonical(std::filesystem::u8path(utf8.data()), error);
    if (error)
        return {};
    const auto encoded = native.u8string();
    return wxString::FromUTF8(reinterpret_cast<const char*>(encoded.data()), encoded.size());
}

namespace {

int IndentShortcut(const wxKeyEvent& event)
{
    if (event.GetModifiers() != wxMOD_CONTROL)
        return 0;
    const int codes[] = {
        event.GetKeyCode(),
        static_cast<int>(event.GetUnicodeKey()),
#ifdef __WXGTK__
        static_cast<int>(event.GetRawKeyCode()),
#endif
    };
    for (const int code : codes) {
        if (code == ']')
            return 1;
        if (code == '[')
            return -1;
    }
    return 0;
}

class FileDrop : public wxFileDropTarget {
public:
    explicit FileDrop(std::function<void(const wxArrayString&)> open) : open_(std::move(open)) {}

    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& paths) override
    {
        open_(paths);
        return true;
    }

private:
    std::function<void(const wxArrayString&)> open_;
};

std::vector<wxWeakRef<MainFrame>> EditorWindows()
{
    std::vector<wxWeakRef<MainFrame>> windows;
    for (auto node = wxTopLevelWindows.GetFirst(); node; node = node->GetNext()) {
        if (auto* frame = dynamic_cast<MainFrame*>(node->GetData()))
            windows.emplace_back(frame);
    }
    return windows;
}

}  // namespace

RecentPaths MainFrame::recentFiles_{MainFrame::firstRecentFileId, "/RecentFiles/"};
RecentPaths MainFrame::recentFolders_{MainFrame::firstRecentFolderId, "/RecentFolders/"};

RecentPaths::RecentPaths(wxWindowID firstCommand, const wxString& group)
    : history_(recentItemLimit, firstCommand), group_(group) {}

wxMenuItem* RecentPaths::AddToMenu(wxMenu& fileMenu, const wxString& label)
{
    if (submenus_.empty()) {
        auto* config = wxConfigBase::Get();
        const wxConfigPathChanger section(config, group_);
        history_.Load(*config);
    }

    auto* menu = new wxMenu;
    auto* submenu = fileMenu.AppendSubMenu(menu, label);
    history_.UseMenu(menu);
    history_.AddFilesToMenu(menu);
    submenu->Enable(history_.GetCount() != 0);
    submenus_.push_back(submenu);
    return submenu;
}

void RecentPaths::RemoveMenu(wxMenuItem* submenu)
{
    if (!submenu)
        return;
    history_.RemoveMenu(submenu->GetSubMenu());
    const auto found = std::find(submenus_.begin(), submenus_.end(), submenu);
    if (found != submenus_.end())
        submenus_.erase(found);
}

wxString RecentPaths::Get(std::size_t index) const
{
    return index < history_.GetCount() ? history_.GetHistoryFile(index) : wxString();
}

void RecentPaths::Add(const wxString& path)
{
    if (SamePath(path, Get(0)))
        return;
    history_.AddFileToHistory(path);
    Save();
}

void RecentPaths::Remove(std::size_t index)
{
    history_.RemoveFileFromHistory(index);
    Save();
}

void RecentPaths::Save()
{
    auto* config = wxConfigBase::Get();
    const wxConfigPathChanger section(config, group_);
    history_.Save(*config);
    config->Flush();
    for (auto* submenu : submenus_)
        submenu->Enable(history_.GetCount() != 0);
}

MainFrame::MainFrame(const Settings& settings, bool ownsRecovery)
    : wxFrame(nullptr, wxID_ANY, "edlite", wxDefaultPosition, wxSize(960, 680),
              wxDEFAULT_FRAME_STYLE | wxMINIMIZE_BOX | wxMAXIMIZE_BOX | wxRESIZE_BORDER),
      settings_(settings), completion_(settings_), spell_(settings_), ownsRecovery_(ownsRecovery)
{
    ConfigureWindowChrome(*this);
    const auto icon = LoadAppIcon();
    if (icon.IsOk())
        SetIcon(icon);
    spell_.ApplySettings();
    wordWrap_ = wxConfigBase::Get()->ReadBool("/Editor/WordWrap", false);
    minimapVisible_ = wxConfigBase::Get()->ReadBool("/Editor/Minimap", false);
    gitGutterVisible_ = wxConfigBase::Get()->ReadBool("/Editor/GitGutter", true);
    SetClientSize(FromDIP(wxSize(920, 635)));
    BuildMenus();
    BuildToolbar();
    CreateStatusBar(3);
    const int widths[] = {-2, -3, -2};
    SetStatusWidths(3, widths);

    splitter_ = new wxSplitterWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                    wxSP_LIVE_UPDATE | wxSP_3D);
    splitter_->SetMinimumPaneSize(FromDIP(105));
    tree_ = new wxTreeCtrl(splitter_, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                         wxTR_HAS_BUTTONS | wxTR_LINES_AT_ROOT | wxTR_SINGLE | wxBORDER_SUNKEN);
    const auto iconSize = FromDIP(wxSize(16, 16));
    auto* images = new wxImageList(iconSize.x, iconSize.y);
    images->Add(WithAlpha(wxArtProvider::GetBitmap(wxART_FOLDER, wxART_OTHER, iconSize)));
    images->Add(WithAlpha(wxArtProvider::GetBitmap(wxART_NORMAL_FILE, wxART_OTHER, iconSize)));
    images->Add(WithAlpha(wxArtProvider::GetBitmap(wxART_EXECUTABLE_FILE, wxART_OTHER, iconSize)));
    tree_->AssignImageList(images);
    tree_->Show(false);
    editorPane_ = new wxSplitterWindow(splitter_, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                       wxSP_LIVE_UPDATE | wxSP_3DSASH);
    editorPane_->SetMinimumPaneSize(FromDIP(48));
    editorPane_->SetSashGravity(1.0);
    const long tabStyle = wxAUI_NB_TOP | wxAUI_NB_SCROLL_BUTTONS
        | wxAUI_NB_CLOSE_ON_ALL_TABS | wxAUI_NB_MIDDLE_CLICK_CLOSE | wxAUI_NB_TAB_MOVE;
    tabs_ = new wxAuiNotebook(editorPane_, wxID_ANY, wxDefaultPosition, wxDefaultSize, tabStyle);
    minimap_ = new Minimap(editorPane_, settings_);
    minimap_->Hide();
    editorPane_->Initialize(tabs_);
    splitter_->Initialize(editorPane_);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(splitter_, 1, wxEXPAND);
    SetSizer(layout);

    ConnectFolderExplorer();
    tabs_->Bind(wxEVT_AUINOTEBOOK_PAGE_CHANGED, [this](wxAuiNotebookEvent& event) {
        if (!closing_ && !tabClosing_)
            ActivateTab();
        event.Skip();
    });
    tabs_->Bind(wxEVT_AUINOTEBOOK_PAGE_CLOSE, [this](wxAuiNotebookEvent& event) {
        // Use the same save prompt and cleanup as Ctrl+W. Wait until AUI's
        // close-button handler returns before deleting the page ourselves.
        event.Veto();
        const int page = event.GetSelection();
        if (closing_ || tabClosing_ || page < 0 || static_cast<std::size_t>(page) >= tabs_->GetPageCount())
            return;
        const wxWeakRef<Editor> editor(static_cast<Editor*>(tabs_->GetPage(page)));
        CallAfter([this, editor] {
            if (closing_)
                return;
            const int index = editor.get() ? tabs_->FindPage(editor.get()) : wxNOT_FOUND;
            if (index != wxNOT_FOUND)
                CloseTab(static_cast<std::size_t>(index));
        });
    });
    SetDropTarget(new FileDrop([this](const wxArrayString& paths) { OpenPaths(paths); }));

    BindCommands();
    Bind(wxEVT_IDLE, [this](wxIdleEvent& event) {
        if (!closing_) {
            const auto recoveryError = sessionStore_.TakeError();
            if (!recoveryError.empty())
                applicationStatus_ = recoveryError;
            auto status = applicationStatus_;
            if (status.empty())
                status = spell_.Status().empty() ? completion_.Status() : spell_.Status();
            if (status.empty())
                status = gitGutter_.Status();
            if (GetStatusBar()->GetStatusText(2) != status)
                SetStatusText(status, 2);
        }
        event.Skip();
    });
    Bind(wxEVT_CLOSE_WINDOW, &MainFrame::BeginShutdown, this);
    Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& event) {
        if (event.GetActive() && !closing_) {
            wxTheApp->SetTopWindow(this);
            CheckActiveFile();
            UpdateTrust();
            gitGutter_.Refresh();
        }
        event.Skip();
    });
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { if (sessionDirty_) SaveSession(false); }, sessionTimer_.GetId());
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        const bool serverFinished = !completion_.HasShuttingDownProcesses()
            || std::chrono::steady_clock::now() >= shutdownDeadline_;
        if (serverFinished && !sessionStore_.Busy()) {
            shutdownTimer_.Stop();
            Destroy();
        }
    }, shutdownTimer_.GetId());

    NewTab();
    if (ownsRecovery_)
        Centre();
    if (minimapVisible_) {
        CallAfter([this] {
            if (!closing_ && minimapVisible_)
                SetMinimapVisible(true);
        });
    }
}

MainFrame::~MainFrame()
{
    closing_ = true;
    recentFiles_.RemoveMenu(recentFilesMenu_);
    recentFolders_.RemoveMenu(recentFoldersMenu_);
    sessionTimer_.Stop();
    shutdownTimer_.Stop();
    gitGutter_.Stop();
    spell_.Activate(nullptr);
    completion_.Activate(nullptr);
    completion_.StopAll();
    DestroyChildren();
}

void MainFrame::BeginShutdown(wxCloseEvent& event)
{
    const bool canWait = event.CanVeto();
    if (canWait)
        event.Veto();
    if (closing_ || (canWait && !ConfirmWindowClose()))
        return;
    FinishShutdown(canWait);
}

bool MainFrame::ConfirmWindowClose()
{
    for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
        if (!ConfirmClose(*static_cast<FileEditor*>(tabs_->GetPage(i))))
            return false;
    }
    return true;
}

void MainFrame::ExitApplication()
{
    const auto windows = EditorWindows();
    for (const auto& window : windows) {
        if (window.get() && !window->closing_ && !window->ConfirmWindowClose())
            return;
    }
    for (const auto& window : windows) {
        if (window.get() && !window->closing_)
            window->FinishShutdown(true);
    }
}

void MainFrame::FinishShutdown(bool canWait)
{
    SaveSession(canWait);
    closing_ = true;
    sessionTimer_.Stop();
    CloseFindDialog();
    minimap_->SetSource(nullptr);
    gitGutter_.Stop();
    spell_.Activate(nullptr);
    completion_.StopAll();
    if (canWait && (completion_.HasShuttingDownProcesses() || sessionStore_.Busy())) {
        Disable();
        shutdownDeadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1800);
        shutdownTimer_.Start(40);
    } else {
        Destroy();
    }
}

void MainFrame::NewWindow()
{
    auto* frame = new MainFrame(settings_);
    frame->Show();
    frame->Raise();
}

void MainFrame::BuildMenus()
{
    auto* file = new wxMenu;
    file->Append(wxID_NEW, "&New\tCtrl+N");
    file->Append(newWindowId, "New &Window\tCtrl+Shift+N");
    file->Append(wxID_OPEN, "&Open Files...\tCtrl+O");
    file->Append(encodingId, "Open with &Encoding...");
    file->Append(quickOpenId, "&Quick Open...\tCtrl+P");
    file->Append(openFolderId, "Open &Folder...\tCtrl+Shift+O");
    file->Append(closeFolderId, "Close Fol&der");
    recentFilesMenu_ = recentFiles_.AddToMenu(*file, "Recent F&iles");
    recentFoldersMenu_ = recentFolders_.AddToMenu(*file, "Recent Fold&ers");
    file->AppendSeparator();
    file->Append(wxID_SAVE, "&Save\tCtrl+S");
    file->Append(saveAsId, "Save &As...\tCtrl+Shift+S");
    file->Append(saveAllId, "Save A&ll\tCtrl+Alt+S");
    file->Append(reloadId, "&Reload from Disk...");
    file->Append(closeTabId, "Close &Tab\tCtrl+W");
    file->AppendSeparator();
    file->Append(wxID_EXIT, "E&xit");

    auto* edit = new wxMenu;
    edit->Append(wxID_UNDO, "&Undo\tCtrl+Z");
    edit->Append(wxID_REDO, "&Redo\tCtrl+Y");
    edit->AppendSeparator();
    edit->Append(wxID_CUT, "Cu&t\tCtrl+X");
    edit->Append(wxID_COPY, "&Copy\tCtrl+C");
    edit->Append(wxID_PASTE, "&Paste\tCtrl+V");
    edit->Append(wxID_SELECTALL, "Select &All\tCtrl+A");
    edit->AppendSeparator();
    edit->Append(indentId, "&Indent\tCtrl+]");
    edit->Append(unindentId, "U&nindent\tCtrl+[");
    edit->Append(lineCommentId, "Toggle Line Comment\tCtrl+/");
    edit->Append(blockCommentId, "Toggle Block Comment\tCtrl+Shift+/");
    edit->Append(occurrenceId, "Select Next Occurrence\tCtrl+D");
    edit->Append(duplicateLineId, "Duplicate Line\tCtrl+Shift+D");
    edit->Append(moveLineUpId, "Move Lines Up\tAlt+Up");
    edit->Append(moveLineDownId, "Move Lines Down\tAlt+Down");
    edit->AppendSeparator();
    edit->Append(wxID_FIND, "&Find...\tCtrl+F");
    edit->Append(findNextId, "Find &Next\tF3");
    edit->Append(wxID_REPLACE, "&Replace...\tCtrl+H");
    edit->Append(goToLineId, "&Go to Line...\tCtrl+L");
    edit->Append(completeId, "Show Autoco&mplete\tCtrl+Space");
    edit->Append(inspectSymbolId, "Inspect S&ymbol\tShift+F1");
    auto* endings = new wxMenu;
    endings->Append(eolLfId, "LF (Unix)");
    endings->Append(eolCrlfId, "CRLF (Windows)");
    endings->Append(eolCrId, "CR (Classic Mac)");
    edit->AppendSubMenu(endings, "Line Endings");

    auto* view = new wxMenu;
    view->AppendCheckItem(wordWrapId, "&Word Wrap")->Check(wordWrap_);
    view->AppendCheckItem(minimapId, "&Minimap")->Check(minimapVisible_);
    view->Append(languageId, "Syntax &Language...");
    view->Append(refreshExplorerId, "Refresh Folder &Explorer\tF5");
    view->AppendCheckItem(gitGutterId, "Git Line &Indicators")->Check(gitGutterVisible_);
    view->Append(gitStatusId, "Refresh Git Indicators");
    auto* diff = new wxMenu;
    diff->Append(diffSavedId, "Compare with &Saved File");
    diff->Append(diffFileId, "Compare with &Another File...");
    diff->Append(diffGitId, "Compare with &Git Index");
    view->AppendSubMenu(diff, "Visual &Diff");
    view->AppendSeparator();
    view->Append(minimizeWindowId, "Minimize Window");
    view->Append(maximizeWindowId, "Maximize or Restore Window");
    view->AppendCheckItem(fullScreenId, "Full Screen\tF11");

    auto* tools = new wxMenu;
    tools->AppendCheckItem(spellCheckId, "Spell &Check")->Check(settings_.spellCheck);
    tools->AppendCheckItem(trustId, "&Trust This Folder for Code Intelligence");
    tools->AppendSeparator();
    tools->Append(definitionId, "Go to &Definition\tF12");
    tools->AppendSeparator();
    tools->Append(wxID_PREFERENCES, "&Settings...");

    auto* help = new wxMenu;
    help->Append(wxID_ABOUT, "&About edlite");

    auto* bar = new wxMenuBar;
    bar->Append(file, "&File");
    bar->Append(edit, "&Edit");
    bar->Append(view, "&View");
    bar->Append(tools, "&Tools");
    bar->Append(help, "&Help");
    SetMenuBar(bar);
}

void MainFrame::BuildToolbar()
{
    auto* toolbar = CreateToolBar(wxTB_HORIZONTAL | wxTB_FLAT | wxTB_NODIVIDER);
    const auto add = [toolbar](int id, const wxString& label, const wxArtID& art,
                               const wxString& shortcut) {
        auto bitmap = wxArtProvider::GetBitmapBundle(art, wxART_TOOLBAR);
#ifdef __WXMSW__
        bitmap = wxBitmapBundle::FromImpl(new TransparentToolbarBitmapBundle(std::move(bitmap)));
#endif
        toolbar->AddTool(id, label, bitmap, label + " (" + shortcut + ")");
    };
    const auto divide = [toolbar] {
        // Toolbar separators can appear as whitespace on some native themes.
        toolbar->AddControl(new wxStaticLine(toolbar, wxID_ANY, wxDefaultPosition,
            wxSize(wxDefaultCoord, toolbar->FromDIP(18)), wxLI_VERTICAL));
    };
    add(wxID_NEW, "New", wxART_NEW, "Ctrl+N");
    add(wxID_OPEN, "Open Files", wxART_FILE_OPEN, "Ctrl+O");
    add(openFolderId, "Open Folder", wxART_FOLDER_OPEN, "Ctrl+Shift+O");
    add(wxID_SAVE, "Save", wxART_FILE_SAVE, "Ctrl+S");
    add(saveAsId, "Save As", wxART_FILE_SAVE_AS, "Ctrl+Shift+S");
    divide();
    add(wxID_UNDO, "Undo", wxART_UNDO, "Ctrl+Z");
    add(wxID_REDO, "Redo", wxART_REDO, "Ctrl+Y");
    divide();
    add(wxID_CUT, "Cut", wxART_CUT, "Ctrl+X");
    add(wxID_COPY, "Copy", wxART_COPY, "Ctrl+C");
    add(wxID_PASTE, "Paste", wxART_PASTE, "Ctrl+V");
    divide();
    add(indentId, "Indent", wxART_GO_FORWARD, "Ctrl+]");
    add(unindentId, "Unindent", wxART_GO_BACK, "Ctrl+[");
    divide();
    add(wxID_FIND, "Find", wxART_FIND, "Ctrl+F");
    add(wxID_REPLACE, "Replace", wxART_FIND_AND_REPLACE, "Ctrl+H");
    toolbar->Realize();
    SetMinClientSize(wxSize(std::max(FromDIP(520), toolbar->GetBestSize().x), FromDIP(350)));
}

void MainFrame::BindCommands()
{
    const auto command = [this](int id, auto action) {
        Bind(wxEVT_MENU, [this, action](wxCommandEvent&) { if (!closing_) action(); }, id);
    };
    const auto edit = [this, &command](int id, auto action) {
        command(id, [this, action] {
            if (auto* editor = ActiveEditor())
                (editor->*action)();
        });
    };
    command(wxID_NEW, [this] { NewTab(); });
    command(newWindowId, [this] { NewWindow(); });
    command(wxID_OPEN, [this] { OpenFiles(); });
    command(encodingId, [this] { OpenWithEncoding(); });
    command(reloadId, [this] { ReloadActive(); });
    command(quickOpenId, [this] { QuickOpen(); });
    command(refreshExplorerId, [this] { UpdateFolderExplorer(); });
    command(gitStatusId, [this] { RefreshGitStatus(); });
    command(diffSavedId, [this] { CompareActiveFile(DiffBase::Saved); });
    command(diffFileId, [this] { CompareActiveFile(DiffBase::File); });
    command(diffGitId, [this] { CompareActiveFile(DiffBase::GitIndex); });
    for (const int id : {diffSavedId, diffFileId, diffGitId}) {
        Bind(wxEVT_UPDATE_UI, [this, id](wxUpdateUIEvent& event) {
            const auto* editor = ActiveEditor();
            event.Enable(editor && (id == diffFileId || !editor->path.empty()));
        }, id);
    }
    for (const int id : {treeNewFileId, treeNewFolderId, treeRenameId, treeDeleteId})
        command(id, [this, id] { TreeOperation(id); });
    command(trustId, [this] { ToggleTrust(); });
    command(languageId, [this] { SetLanguage(); });
    command(lineCommentId, [this] { if (auto* editor = ActiveEditor()) ToggleComment(*editor, false); });
    command(blockCommentId, [this] { if (auto* editor = ActiveEditor()) ToggleComment(*editor, true); });
    command(occurrenceId, [this] { if (auto* editor = ActiveEditor()) SelectNextOccurrence(*editor); });
    command(duplicateLineId, [this] { if (auto* editor = ActiveEditor()) editor->LineDuplicate(); });
    command(moveLineUpId, [this] { if (auto* editor = ActiveEditor()) editor->MoveSelectedLinesUp(); });
    command(moveLineDownId, [this] { if (auto* editor = ActiveEditor()) editor->MoveSelectedLinesDown(); });
    command(eolLfId, [this] { ChangeLineEndings(wxSTC_EOL_LF); });
    command(eolCrlfId, [this] { ChangeLineEndings(wxSTC_EOL_CRLF); });
    command(eolCrId, [this] { ChangeLineEndings(wxSTC_EOL_CR); });
    command(definitionId, [this] { GoToDefinition(); });
    command(minimizeWindowId, [this] { ApplyWindowAction(*this, WindowAction::Minimize); });
    command(maximizeWindowId, [this] { ApplyWindowAction(*this, WindowAction::Maximize); });
    command(fullScreenId, [this] { ApplyWindowAction(*this, WindowAction::FullScreen); });
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& event) { event.Check(IsFullScreen()); }, fullScreenId);
    command(openFolderId, [this] { OpenFolderDialog(); });
    command(closeFolderId, [this] { CloseFolder(); });
    Bind(wxEVT_MENU, [this](wxCommandEvent& event) {
        OpenRecentPath(static_cast<std::size_t>(event.GetId() - firstRecentFileId), false);
    }, firstRecentFileId, lastRecentFileId);
    Bind(wxEVT_MENU, [this](wxCommandEvent& event) {
        OpenRecentPath(static_cast<std::size_t>(event.GetId() - firstRecentFolderId), true);
    }, firstRecentFolderId, lastRecentFolderId);
    command(wxID_SAVE, [this] { if (auto* editor = ActiveEditor()) Save(*editor); });
    command(saveAsId, [this] { if (auto* editor = ActiveEditor()) Save(*editor, true); });
    command(saveAllId, [this] { SaveAll(); });
    command(closeTabId, [this] { CloseActiveTab(); });
    command(wxID_EXIT, [this] { ExitApplication(); });
    command(indentId, [this] { ChangeIndent(true); });
    command(unindentId, [this] { ChangeIndent(false); });
    command(wxID_FIND, [this] { ShowFindDialog(false); });
    command(findNextId, [this] { FindNext(); });
    command(wxID_REPLACE, [this] { ShowFindDialog(true); });
    command(goToLineId, [this] { GoToLine(); });
    command(completeId, [this] { completion_.Request(); });
    command(inspectSymbolId, [this] { completion_.InspectSymbol(); });
    command(wxID_PREFERENCES, [this] { Preferences(); });
    command(wxID_ABOUT, [this] { ShowAbout(); });
    Bind(wxEVT_MENU, [this](wxCommandEvent& event) { SetSpellCheck(event.IsChecked()); }, spellCheckId);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& event) { event.Check(settings_.spellCheck); },
         spellCheckId);
    Bind(wxEVT_MENU, [this](wxCommandEvent& event) { SetWordWrap(event.IsChecked()); }, wordWrapId);
    Bind(wxEVT_MENU, [this](wxCommandEvent& event) { SetMinimapVisible(event.IsChecked()); }, minimapId);
    Bind(wxEVT_MENU, [this](wxCommandEvent& event) {
        gitGutterVisible_ = event.IsChecked();
        wxConfigBase::Get()->Write("/Editor/GitGutter", gitGutterVisible_);
        wxConfigBase::Get()->Flush();
        UpdateGitGutter();
    }, gitGutterId);
    edit(wxID_UNDO, &Editor::Undo);
    edit(wxID_REDO, &Editor::Redo);
    edit(wxID_CUT, &Editor::Cut);
    edit(wxID_COPY, &Editor::Copy);
    edit(wxID_PASTE, &Editor::Paste);
    edit(wxID_SELECTALL, &Editor::SelectAll);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& event) { event.Enable(!folder_.empty()); },
         closeFolderId);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& event) { event.Enable(!folder_.empty()); },
         refreshExplorerId);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& event) {
        const auto scope = TrustScope();
        event.Enable(!scope.empty());
        event.Check(IsTrustedScope(scope));
    }, trustId);
}

void MainFrame::ShowAbout()
{
    wxAboutDialogInfo info;
    info.SetName("edlite");
    info.SetVersion(EDLITE_VERSION);
    info.SetIcon(LoadAppIcon());
    info.SetLicence("edlite is licensed under the GNU General Public License, version 3 only "
                    "(GPL-3.0-only). The full license text is included in LICENSE.\n\n"
                    "https://www.gnu.org/licenses/gpl-3.0.html");

    wxString description = "Sean Bryan (project lead)\nGPT-6.2 Sol Ultra (implementer)\n"
                           "Gemini Neon (reviewer)\n\n"
                           "GNU General Public License version 3 (GPL-3.0-only)\n"
                           "Application icon by the Tango Desktop Project\n\n";
    description += wxVERSION_STRING;
    description += "\n";
    description += wxStyledTextCtrl::GetLibraryVersionInfo().GetVersionString();
    description += "\nnlohmann/json " EDLITE_JSON_VERSION;
    const auto regexVersion = RegexLibraryVersion();
    if (!regexVersion.empty())
        description += "\nPCRE2 " + wxString::FromUTF8(regexVersion.c_str());
    description += "\nzlib " + wxString::FromUTF8(zlibVersion());
    info.SetDescription(description);
    wxAboutBox(info, this);
}

FileEditor* MainFrame::ActiveEditor() const
{
    return static_cast<FileEditor*>(tabs_->GetCurrentPage());
}

void MainFrame::ConnectEditor(Editor& editor)
{
    editor.SetWrapMode(wordWrap_ ? wxSTC_WRAP_WORD : wxSTC_WRAP_NONE);
    static_cast<FileEditor&>(editor).ApplyEditingSettings(settings_);
    // Handle the shortcuts before Scintilla or a platform input method consumes
    // the bracket keys. Menu commands still use the same indentation routine.
    editor.CmdKeyClear('[', wxSTC_SCMOD_CTRL);
    editor.CmdKeyClear(']', wxSTC_SCMOD_CTRL);
    editor.Bind(wxEVT_CHAR_HOOK, [this, &editor](wxKeyEvent& event) {
        if (closing_) {
            event.Skip();
            return;
        }
        const int key = event.GetKeyCode();
        const auto modifiers = event.GetModifiers();
        if (modifiers == wxMOD_CONTROL && (key == 'D' || key == 'd')) {
            SelectNextOccurrence(editor);
            return;
        }
        if ((modifiers == wxMOD_CONTROL || modifiers == (wxMOD_CONTROL | wxMOD_SHIFT))
            && (key == '/' || key == '?' || event.GetUnicodeKey() == '/')) {
            ToggleComment(editor, modifiers & wxMOD_SHIFT);
            return;
        }
        if ((key == WXK_RETURN || key == WXK_NUMPAD_ENTER) && event.GetModifiers() == wxMOD_NONE
            && settings_.autoIndent && editor.GetSelections() == 1
            && !editor.AutoCompActive() && !editor.GetReadOnly()) {
            const int line = editor.LineFromPosition(editor.GetSelectionStart());
            const int indentWidth = editor.GetLineIndentation(line);
            editor.BeginUndoAction();
            editor.NewLine();
            const int row = editor.LineFromPosition(editor.GetCurrentPos());
            if (indentWidth > editor.GetLineIndentation(row)) {
                editor.SetLineIndentation(row, indentWidth);
                editor.GotoPos(editor.GetLineIndentPosition(row));
            }
            editor.EndUndoAction();
            return;
        }
        const int indent = IndentShortcut(event);
        if (indent != 0 && &editor == ActiveEditor())
            ChangeIndent(indent > 0);
        else
            event.Skip();
    });
    const auto savePoint = [this, &editor](wxStyledTextEvent&) { if (!closing_) UpdateCaption(editor); };
    editor.Bind(wxEVT_STC_SAVEPOINTREACHED, savePoint);
    editor.Bind(wxEVT_STC_SAVEPOINTLEFT, savePoint);
    editor.Bind(wxEVT_STC_UPDATEUI, [this, &editor](wxStyledTextEvent& event) {
        if (closing_) {
            event.Skip();
            return;
        }
        if (event.GetUpdated() & (wxSTC_UPDATE_V_SCROLL | wxSTC_UPDATE_H_SCROLL))
            completion_.RefreshHover(editor);
        if (event.GetUpdated() & (wxSTC_UPDATE_SELECTION | wxSTC_UPDATE_CONTENT)) {
            completion_.CaretChanged(editor);
            UpdateBraceMatch(editor);
            if (&editor == ActiveEditor())
                UpdateCursorStatus(editor);
        }
        event.Skip();
    });
    editor.Bind(wxEVT_STC_CHARADDED, [this, &editor](wxStyledTextEvent& event) {
        if (!closing_)
            completion_.CharacterAdded(editor, event.GetKey());
        event.Skip();
    });
    editor.Bind(wxEVT_STC_MODIFIED, [this, &editor](wxStyledTextEvent& event) {
        if (!closing_ && (event.GetModificationType() & (wxSTC_MOD_INSERTTEXT | wxSTC_MOD_DELETETEXT))) {
            sessionDirty_ = true;
            applicationStatus_.clear();
            completion_.TextChanged(editor);
            spell_.TextChanged(editor);
            gitGutter_.Changed(editor);
        }
        event.Skip();
    });
    editor.Bind(wxEVT_MOTION, [this, &editor](wxMouseEvent& event) {
        if (!closing_)
            completion_.TrackHover(editor, event);
        event.Skip();
    });
    editor.Bind(wxEVT_LEAVE_WINDOW, [this, &editor](wxMouseEvent& event) {
        if (!closing_)
            completion_.LeaveHover(editor);
        event.Skip();
    });
    editor.Bind(wxEVT_STC_AUTOCOMP_SELECTION, [this, &editor](wxStyledTextEvent& event) {
        if (!closing_)
            completion_.Select(editor, event);
    });
    const auto resumeHover = [this, &editor](wxStyledTextEvent& event) {
        if (!closing_)
            completion_.RefreshHover(editor);
        event.Skip();
    };
    editor.Bind(wxEVT_STC_AUTOCOMP_CANCELLED, resumeHover);
    editor.Bind(wxEVT_STC_AUTOCOMP_COMPLETED, resumeHover);
    editor.Bind(wxEVT_STC_MARGINCLICK, [&editor](wxStyledTextEvent& event) {
        if (event.GetMargin() == 2)
            editor.ToggleFold(editor.LineFromPosition(event.GetPosition()));
        else
            event.Skip();
    });
    editor.Bind(wxEVT_CONTEXT_MENU, [this, &editor](wxContextMenuEvent& event) {
        if (!closing_)
            ShowSpellingMenu(editor, event);
    });
}

void MainFrame::ActivateTab()
{
    auto* editor = ActiveEditor();
    applicationStatus_.clear();
    sessionDirty_ = true;
    if (editorPane_->IsSplit())
        minimap_->SetSource(editor);
    UpdateTrust();
    UpdateGitGutter();
    completion_.Activate(editor);
    spell_.Activate(editor);
    if (editor && !editor->HasFocus())
        editor->SetFocus();
    UpdateStatus();
    CheckActiveFile();
}

void MainFrame::UpdateStatus()
{
    auto* editor = ActiveEditor();
    if (!editor) {
        if (GetTitle() != "edlite")
            SetTitle("edlite");
        if (GetStatusBar()->GetStatusText(1) != folder_)
            SetStatusText(folder_, 1);
        return;
    }
    UpdateCursorStatus(*editor);
    const auto displayPath = editor->path.empty() ? folder_ : editor->path;
    if (GetStatusBar()->GetStatusText(1) != displayPath)
        SetStatusText(displayPath, 1);
    const auto title = (editor->path.empty() ? wxString("Untitled") : wxFileName(editor->path).GetFullName())
        + (editor->GetModify() || editor->recovered ? " *" : "") + " - edlite";
    if (GetTitle() != title)
        SetTitle(title);
}

void MainFrame::UpdateCursorStatus(const Editor& editor)
{
    const int caret = editor.GetCurrentPos();
    const int line = editor.LineFromPosition(caret) + 1;
    const int column = editor.GetColumn(caret) + 1;
    const auto status = wxString::Format("Ln %d, Col %d   %s", line, column,
                                         LanguageName(editor.language));
    if (GetStatusBar()->GetStatusText(0) != status)
        SetStatusText(status, 0);
}

void MainFrame::ShowApplicationStatus(const wxString& message)
{
    applicationStatus_ = message;
    SetStatusText(message, 2);
}

void MainFrame::Preferences()
{
    Settings updated = settings_;
    if (EditSettings(this, updated))
        SaveAndApplySettings(updated);
    if (auto* editor = ActiveEditor())
        editor->SetFocus();
}

void MainFrame::SaveAndApplySettings(const Settings& updated)
{
    const bool saved = updated.Save();
    for (const auto& window : EditorWindows()) {
        if (auto* frame = window.get(); frame && !frame->closing_)
            frame->ApplySettings(updated);
    }
    if (!saved)
        ShowApplicationStatus("Settings could not be saved.");
}

void MainFrame::ApplySettings(const Settings& updated)
{
    const Settings previous = settings_;
    settings_ = updated;
    UpdateTrust();
    const auto& trusted = settings_.trustedFolders;
    // Revocation also retires servers for trusted folders cached in inactive tabs.
    const bool trustRevoked = std::any_of(previous.trustedFolders.begin(), previous.trustedFolders.end(),
        [&trusted](const auto& oldPath) {
            return std::none_of(trusted.begin(), trusted.end(), [&oldPath](const auto& path) {
                return SamePath(oldPath, path);
            });
        });
    if (trustRevoked || !(previous.pyrefly == settings_.pyrefly) || !(previous.clangd == settings_.clangd)
        || !(previous.rustAnalyzer == settings_.rustAnalyzer) || !(previous.gopls == settings_.gopls)
        || !(previous.typescriptServer == settings_.typescriptServer)
        || previous.clangdBackgroundIndex != settings_.clangdBackgroundIndex
        || previous.pythonInterpreter != settings_.pythonInterpreter
        || previous.vhdlRoots != settings_.vhdlRoots || previous.matlabRoots != settings_.matlabRoots)
        completion_.SettingsChanged();
    else
        completion_.RetryUnavailableServers();

    const bool appearanceChanged = previous.font != settings_.font || previous.colors != settings_.colors;
    if (appearanceChanged || previous.minimapOpacity != settings_.minimapOpacity
        || previous.minimapZoom != settings_.minimapZoom)
        minimap_->ApplyAppearance(settings_);
    const bool editingChanged = appearanceChanged || previous.indentWidth != settings_.indentWidth
        || previous.hardTabs != settings_.hardTabs;
    if (editingChanged) {
        for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
            auto* editor = static_cast<FileEditor*>(tabs_->GetPage(i));
            if (appearanceChanged)
                editor->ApplyAppearance(settings_);
            editor->ApplyEditingSettings(settings_);
        }
    }
    if (previous.spellCheck != settings_.spellCheck || previous.spellDictionary != settings_.spellDictionary)
        spell_.ApplySettings();
    if (ownsRecovery_ && previous.rememberSession != settings_.rememberSession) {
        if (settings_.rememberSession) {
            StartSession(false);
        } else {
            sessionTimer_.Stop();
            sessionStore_.QueueClear();
            for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i)
                static_cast<FileEditor*>(tabs_->GetPage(i))->recoveryText.reset();
        }
    }
}

void MainFrame::SetSpellCheck(bool enabled)
{
    Settings updated = settings_;
    updated.spellCheck = enabled;
    SaveAndApplySettings(updated);
    if (enabled && !spell_.Status().empty())
        wxMessageBox(spell_.Status(), "Spell Check", wxOK | wxICON_INFORMATION, this);
    if (auto* editor = ActiveEditor())
        editor->SetFocus();
}

void MainFrame::ChangeIndent(bool increase)
{
    if (auto* editor = ActiveEditor()) {
        editor->ChangeIndent(increase);
        editor->SetFocus();
    }
}

void MainFrame::SetWordWrap(bool enabled)
{
    wordWrap_ = enabled;
    auto& config = *wxConfigBase::Get();
    config.Write("/Editor/WordWrap", wordWrap_);
    config.Flush();
    const int mode = wordWrap_ ? wxSTC_WRAP_WORD : wxSTC_WRAP_NONE;
    for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i)
        static_cast<Editor*>(tabs_->GetPage(i))->SetWrapMode(mode);
}

void MainFrame::SetMinimapVisible(bool visible)
{
    if (visible && !editorPane_->IsSplit()) {
        // A negative sash position reserves this width for the right pane.
        editorPane_->SplitVertically(tabs_, minimap_, -editorPane_->FromDIP(145));
    } else if (!visible && editorPane_->IsSplit()) {
        editorPane_->Unsplit(minimap_);
    }
    editorPane_->UpdateSize();
    minimapVisible_ = editorPane_->IsSplit();
    minimap_->SetSource(minimapVisible_ ? ActiveEditor() : nullptr);

    auto& config = *wxConfigBase::Get();
    config.Write("/Editor/Minimap", minimapVisible_);
    config.Flush();
}

void MainFrame::SetLanguage()
{
    auto* editor = ActiveEditor();
    if (!editor)
        return;
    const auto languages = SupportedLanguages();
    wxArrayString choices;
    choices.Add("Detect automatically");
    int current = 0;
    for (auto language : languages) {
        choices.Add(LanguageName(language));
        if (editor->languageOverride && language == editor->language)
            current = static_cast<int>(choices.size()) - 1;
    }
    wxSingleChoiceDialog dialog(this, "Choose the syntax for this tab.", "Syntax Language", choices);
    dialog.SetSelection(current);
    if (dialog.ShowModal() != wxID_OK)
        return;
    completion_.Forget(*editor);
    const int selected = dialog.GetSelection();
    editor->languageOverride = selected > 0;
    editor->language = selected > 0 ? languages[static_cast<std::size_t>(selected - 1)]
        : DetectLanguage(editor->path, editor->GetLine(0));
    editor->ApplyAppearance(settings_);
    editor->ApplyEditingSettings(settings_);
    ActivateTab();
    spell_.TextChanged(*editor);
}

void MainFrame::ChangeLineEndings(int mode)
{
    if (auto* editor = ActiveEditor(); editor && !editor->GetReadOnly()) {
        editor->BeginUndoAction();
        editor->ConvertEOLs(mode);
        editor->SetEOLMode(mode);
        editor->EndUndoAction();
    }
}

void MainFrame::UpdateBraceMatch(Editor& editor)
{
    const int caret = editor.GetCurrentPos();
    const auto isBrace = [&editor](int position) {
        if (position < 0 || position >= editor.GetLength())
            return false;
        const int ch = editor.GetCharAt(position);
        return ch == '(' || ch == ')' || ch == '[' || ch == ']' || ch == '{' || ch == '}';
    };
    const int position = isBrace(caret - 1) ? caret - 1 : isBrace(caret) ? caret : -1;
    const int opposite = position >= 0 ? editor.BraceMatch(position) : -1;
    if (position >= 0 && opposite < 0)
        editor.BraceBadLight(position);
    else
        editor.BraceHighlight(position, opposite);
}

void MainFrame::ShowSpellingMenu(Editor& editor, wxContextMenuEvent& event)
{
    const auto point = event.GetPosition();
    const auto client = point == wxDefaultPosition ? wxDefaultPosition : editor.ScreenToClient(point);
    const int pos = client == wxDefaultPosition ? editor.GetCurrentPos()
        : editor.CharPositionFromPointClose(client.x, client.y);
    auto suggestion = spell_.SuggestionsAt(editor, pos);
    if (!suggestion || suggestion->words.empty() || editor.GetReadOnly()) {
        event.Skip();
        return;
    }
    wxMenu menu;
    auto* spelling = new wxMenu;
    for (const auto& word : suggestion->words) {
        wxString label = word;
        label.Replace("&", "&&");
        auto* item = spelling->Append(wxID_ANY, label);
        spelling->Bind(wxEVT_MENU, [&editor, range = *suggestion, word](wxCommandEvent&) {
            if (editor.GetTextRange(range.start, range.end) == range.original) {
                editor.SetTargetRange(range.start, range.end);
                editor.ReplaceTarget(word);
            }
        }, item->GetId());
    }
    menu.AppendSubMenu(spelling, "Spelling");
    menu.AppendSeparator();
    menu.Append(wxID_CUT, "Cut");
    menu.Append(wxID_COPY, "Copy");
    menu.Append(wxID_PASTE, "Paste");
    PopupMenu(&menu);
}

class EdliteApp : public wxApp {
    bool OnInit() override
    {
        SetAppName("edlite");
        Settings settings;
        settings.Load();
        auto* frame = new MainFrame(settings, true);
        SetTopWindow(frame);
        frame->Show();

        wxArrayString paths;
        for (int i = 1; i < argc; ++i)
            paths.Add(argv[i]);
        frame->StartSession(true);
        if (!paths.empty())
            frame->OpenPaths(paths);
        return true;
    }
};

}  // namespace edlite

wxIMPLEMENT_APP(edlite::EdliteApp);
