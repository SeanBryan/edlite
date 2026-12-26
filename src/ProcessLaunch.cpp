// SPDX-License-Identifier: GPL-3.0-only

#include "ProcessLaunch.h"

#include <filesystem>
#include <wx/filename.h>
#include <wx/tokenzr.h>
#include <wx/utils.h>

#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#endif

namespace edlite {
namespace {

namespace fs = std::filesystem;

fs::path NativePath(const wxString& path)
{
#ifdef __WXMSW__
    return fs::path(path.ToStdWstring());
#else
    const auto utf8 = path.utf8_str();
    return utf8.data() ? fs::u8path(utf8.data()) : fs::path();
#endif
}

wxString DisplayPath(const fs::path& path)
{
#ifdef __WXMSW__
    return wxString(path.native());
#else
    return wxString::FromUTF8(path.native().c_str());
#endif
}

#ifdef __WXMSW__
bool IsBatch(const wxString& path)
{
    const wxString extension = wxFileName(path).GetExt().Lower();
    return extension == "cmd" || extension == "bat";
}
#endif

fs::path FindExecutable(const fs::path& path)
{
    if (!path.is_absolute())
        return {};
#ifdef __WXMSW__
    const auto display = DisplayPath(path);
    if (path.has_extension()) {
        const auto extension = wxFileName(display).GetExt().Lower();
        if ((extension == "exe" || extension == "com" || IsBatch(display)) && wxFileExists(display))
            return path;
    } else {
        for (const auto* extension : {L".exe", L".com", L".cmd", L".bat"}) {
            auto candidate = path;
            candidate += extension;
            if (wxFileExists(DisplayPath(candidate)))
                return candidate;
        }
    }
#else
    if (wxFileName::IsFileExecutable(DisplayPath(path)))
        return path;
#endif
    return {};
}

fs::path ResolveProgram(const wxString& executable)
{
    const auto program = NativePath(executable);
    if (program.empty())
        return {};
    if (program.is_absolute())
        return FindExecutable(program);
    // A bare name has neither a directory separator nor a drive prefix.
    if (program.has_root_path() || program.has_parent_path())
        return {};

#ifdef __WXMSW__
    const wxString separator = ";";
#else
    const wxString separator = ":";
#endif
    wxString path;
    wxGetEnv("PATH", &path);
    wxStringTokenizer directories(path, separator, wxTOKEN_STRTOK);
    while (directories.HasMoreTokens()) {
        auto directory = directories.GetNextToken();
#ifdef __WXMSW__
        if (directory.size() >= 2 && directory.StartsWith("\"") && directory.EndsWith("\""))
            directory = directory.Mid(1, directory.size() - 2);
#endif
        const auto parent = NativePath(directory);
        if (!parent.is_absolute())
            continue;
        const auto found = FindExecutable(parent / program);
        if (!found.empty())
            return found;
    }
    return {};
}

#ifdef __WXMSW__
bool SafeBatchValue(const wxString& value)
{
    // Keep a deliberately small subset of cmd values. Never let a caller
    // introduce expansions, escaping, redirection or an extra command.
    if (value.find_first_of("\"%!*?^&|<>") != wxString::npos || value.EndsWith("\\"))
        return false;
    for (const auto ch : value) {
        if (ch.GetValue() < 32 || ch.GetValue() == 127)
            return false;
    }
    return true;
}

wxString BuildBatchCommand(const wxString& cmd, const wxString& script, const wxArrayString& arguments)
{
    if (!SafeBatchValue(cmd) || !SafeBatchValue(script))
        return {};
    // With /s, cmd removes only the outer quotes after /c. Keep each token
    // inside its own quotes so paths with spaces and parentheses work.
    wxString line = "\"" + cmd + "\" /d /q /v:off /s /c \"\"" + script + "\"";
    for (const auto& argument : arguments) {
        if (!SafeBatchValue(argument))
            return {};
        line << " \"" << argument << "\"";
    }
    line += '"';
    return line.ToStdWstring().size() < 8191 ? line : wxString();
}

wxString SystemCommandInterpreter()
{
    wchar_t system[MAX_PATH];
    const UINT length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return {};
    const auto cmd = wxFileName(wxString(system), "cmd.exe").GetFullPath();
    return wxFileExists(cmd) ? cmd : wxString();
}
#endif

}  // namespace

std::optional<ProcessLaunch> PrepareProcessLaunch(const wxString& program, const wxArrayString& arguments,
                                                  [[maybe_unused]] const wxString& workingDirectory,
                                                  wxString& error)
{
    error.clear();
    auto executable = program;
    executable.Trim().Trim(false);
    if (executable.find('\0') != wxString::npos) {
        error = "The executable name contains a null character.";
        return std::nullopt;
    }
    const auto resolved = ResolveProgram(executable);
    if (resolved.empty()) {
        error = "Executable not found. Enter an absolute executable path or a name on PATH.";
        return std::nullopt;
    }
    ProcessLaunch launch;
#ifdef __WXMSW__
    const auto path = DisplayPath(resolved);
    if (IsBatch(path)) {
        if (workingDirectory.StartsWith("\\\\") || workingDirectory.StartsWith("//")) {
            error = "Windows batch files need a working folder on a local drive or mapped drive.";
            return std::nullopt;
        }
        const auto cmd = SystemCommandInterpreter();
        if (cmd.empty()) {
            error = "The Windows system command interpreter was not found.";
            return std::nullopt;
        }
        launch.batchCommand = BuildBatchCommand(cmd, path, arguments);
        if (launch.batchCommand.empty()) {
            error = "Windows batch paths or arguments contain unsupported characters or are too long. "
                    "Use the underlying executable directly for those arguments.";
            return std::nullopt;
        }
        return launch;
    }
#endif
    launch.arguments.reserve(arguments.size() + 1);
    launch.arguments.push_back(DisplayPath(resolved).ToStdWstring());
    for (const auto& argument : arguments) {
        if (argument.find('\0') != wxString::npos) {
            error = "A command argument contains a null character.";
            return std::nullopt;
        }
        launch.arguments.push_back(argument.ToStdWstring());
    }
    return launch;
}

long ProcessLaunch::Start(int flags, wxProcess* child, const wxExecuteEnv& environment) const
{
#ifdef __WXMSW__
    if (!batchCommand.empty())
        return wxExecute(batchCommand, flags, child, &environment);
#endif
    std::vector<const wchar_t*> argv;
    argv.reserve(arguments.size() + 1);
    for (const auto& argument : arguments)
        argv.push_back(argument.c_str());
    argv.push_back(nullptr);
    return wxExecute(argv.data(), flags, child, &environment);
}

}  // namespace edlite
