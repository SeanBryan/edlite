# edlite 1.4.2

<!-- SPDX-License-Identifier: GPL-3.0-only -->

![edlite app icon](packaging/icons/edlite-48.png)

edlite is a cross-platform graphical text editor written in C++ to have an extremely lightweight memory and CPU footprint for responsive code editing.

By comparison, VSCode has fast syntax autocomplete but has a large memory footprint, can become unresponsive, and has ever changing AI integrations that can be undesireable. Notepad++ is classic but does not have syntax autocomplete out of the box. This (ironically fully vibe-coded) new editor aims to be extremely lightweight with rapid syntax autocomplete and no AI integrations.

The menu bar, toolbar, project tree, tabs, dialogs, and status bar use stock wxWidgets controls. Scintilla supplies text editing and syntax lexers through `wxStyledTextCtrl`. The editor works offline. Python and Octave are optional language tools. Language servers start for supported files in folders you explicitly trust.

Vertical dividers group the toolbar's file commands, Undo and Redo, Cut, Copy and Paste, Indent and Unindent, and Find and Replace. The buttons use the same commands and shortcuts as the menu bar. **Help → About edlite** shows the project license, credits, and the edlite, wxWidgets, Scintilla, nlohmann/json, PCRE2, and zlib versions. On macOS, look in the application menu for **About edlite**.

edlite's code, build files, and documentation are licensed under the [GNU General Public License version 3](LICENSE) (`GPL-3.0-only`). The icon comes from the Tango Desktop Project's public-domain text-editor artwork. See the [artwork credit](packaging/icons/ICON-LICENSE.md) and [third-party notices](NOTICE.md).

## Install a packaged build

On GitHub, go to Releases on the right panel and download the artifact for your platform. Extract GitHub's download ZIP first.

| Platform | Install |
| --- | --- |
| Windows x64 | Extract `edlite-windows-x64.zip`, then open `edlite/edlite.exe`. Keep the DLLs next to the executable. The embedded manifest enables Per-Monitor V2 DPI awareness, so Windows compatibility-mode overrides should not be needed. |
| Ubuntu 24.04 x64, including WSLg | Run `sudo apt install ./edlite_1.4.2_amd64.deb` from the directory containing the package. Start edlite from the desktop launcher or run `/usr/bin/edlite`. |
| Apple Silicon macOS 15 or later | Extract `edlite-macos-arm64.zip`, move `edlite.app` to Applications, and open it. For prompts about opening your own verified, ad-hoc-signed build, see [Apple's instructions](https://support.apple.com/en-us/102445). |

Install optional language servers separately using [the language setup below](#set-up-autocomplete). To create your own GitHub repository and enable the builds entirely in a browser, see [the GitHub setup guide](GITHUB-SETUP.md).

The packages built in GitHub Actions include the GPLv3 text, attribution notices, and `edlite-source.zip` from the exact commit used to build the app. In Windows, look next to `edlite.exe`. On Linux, look in `/usr/share/doc/edlite`. On macOS, right-click `edlite.app`, choose **Show Package Contents**, and open `Contents/Resources`.

## Build and install on Linux

On Debian 13 or Ubuntu 24.04, install the C++ toolchain, CMake, wxGTK and GTK development packages, nlohmann/json, PCRE2, and zlib.

```bash
sudo apt update
sudo apt install build-essential cmake pkg-config libwxgtk3.2-dev libgtk-3-dev nlohmann-json3-dev libpcre2-dev zlib1g-dev
```

Extract the source archive and change into the directory containing `CMakeLists.txt`.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
cmake --install build --prefix "$HOME/.local"
./build/edlite
```

The install puts `edlite` in `~/.local/bin`. Run that executable directly or put the directory on your `PATH`. If you use WSL, start the Linux binary inside WSL with WSLg or another configured display server. Use Linux builds of Pyrefly and clangd with the Linux editor. With the GTK 3 development package installed at build time, the title bar provides explicit minimize, maximize or restore, full-screen, and close buttons. The **View** menu also offers the window commands. Press **F11** to enter or exit full screen.

To build a `.deb` for the Debian or Ubuntu system where you build, install `dpkg-dev` and run CPack after the build. APT installs the shared-library dependencies when you install the package. Use the binary compiled for your distribution version and architecture.

```bash
sudo apt install dpkg-dev
cpack --config build/CPackConfig.cmake -G DEB -B dist
sudo apt install "./dist/edlite_1.4.2_$(dpkg --print-architecture).deb"
```

## Build and install on Windows

These commands use **MSYS2 UCRT64** on 64-bit Windows. Install MSYS2 and open its UCRT64 terminal. Run `pacman -Syu` and follow its restart prompt if it updates MSYS2 itself. Reopen UCRT64 and run `pacman -Syu` again to finish the update. [MSYS2 setup](https://www.msys2.org/)

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc \
  mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-wxwidgets3.2-msw \
  mingw-w64-ucrt-x86_64-nlohmann-json mingw-w64-ucrt-x86_64-pcre2 \
  mingw-w64-ucrt-x86_64-zlib
```

In UCRT64, change into the extracted directory containing `CMakeLists.txt`. For instance, `C:\Users\me\Downloads` is `/c/Users/me/Downloads` in that shell.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/edlite.exe
cmake --install build --prefix "$MINGW_PREFIX"
```

With the default MSYS2 location, installation puts `edlite.exe` in `C:\msys64\ucrt64\bin`, alongside the wxWidgets and MinGW runtime DLLs. Double-click the installed executable or create a shortcut to it. To start a build from a different directory, launch it from UCRT64 or include the UCRT64 `bin` directory in the Windows `PATH`. A Windows-launched editor inherits Windows `PATH`. Set full server executable paths in Settings if needed. [wxWidgets UCRT64 package](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-wxwidgets3.2-msw)

To create the portable folder locally, run this in the same UCRT64 shell. Use a new output folder for each run. The script copies the required DLLs, project license, and available dependency notices alongside the executable.

```bash
bash ci/package-windows.sh build/edlite.exe dist/edlite
```

## Build and install on macOS

Use Terminal and run `xcode-select --install` if Apple's Command Line Tools are missing. Install Homebrew for your Mac's architecture, then install the build dependencies. The archive's GitHub workflow builds for Apple Silicon. For a native Intel source build, use Intel Homebrew and let it build any formula that lacks a prebuilt package.

```bash
brew install cmake ninja wxwidgets@3.2 nlohmann-json pcre2
```

Change into the extracted directory containing `CMakeLists.txt` and run the following commands. The explicit `wx-config-3.2` path selects the intended toolkit even if Homebrew also has another wxWidgets version installed.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DwxWidgets_CONFIG_EXECUTABLE="$(brew --prefix wxwidgets@3.2)/bin/wx-config-3.2" \
  -DCMAKE_PREFIX_PATH="$(brew --prefix);$(brew --prefix pcre2)"
cmake --build build --parallel
cmake --install build --prefix "$PWD/stage"
open stage/edlite.app
```

To bundle the required Homebrew libraries and create a shareable, ad-hoc-signed ZIP, run the same packager used by GitHub Actions. Extract the resulting ZIP and move **edlite.app** into Applications. The app's macOS version compatibility follows the build SDK and bundled libraries. [Homebrew wxWidgets 3.2](https://formulae.brew.sh/formula/wxwidgets@3.2)

```bash
bash ci/package-macos.sh stage/edlite.app "dist/edlite-macos-$(uname -m).zip"
```

### Include matching source in a local binary package

When building for distribution from a Git checkout, use the source from the revision you actually build. The GitHub workflow does this automatically. For a local build of a clean committed revision, create the archive from the same checkout.

```bash
mkdir -p dist
git archive --format=zip --prefix=edlite/ --output=dist/edlite-source.zip HEAD
```

On Linux or macOS, add `-DEDLITE_SOURCE_ARCHIVE="$PWD/dist/edlite-source.zip"` to the CMake configure command before making the package. On Windows, pass `dist/edlite-source.zip` as the third argument to `ci/package-windows.sh`. Keep the third-party notices with the package. [GNU GPLv3 text and source distribution terms](https://spdx.org/licenses/GPL-3.0-only.html)

## Work with files

Choose **File → New Window** (**Ctrl+Shift+N**) to open a blank editor window. Each window has its own tabs and folder explorer. Changes in the Settings dialog apply to all open windows. Closing one window leaves the others open. **File → Exit** asks about unsaved edits in every window before quitting.

Use **File → Open Files** to open one or more files or **File → Open Folder** for a project. Double-click a file in the left-hand folder explorer to open it. You can also drop files or folders on the window, or pass paths at startup. A symlink and its target reuse the same tab. The explorer shows dotfiles and keeps expanded folders when you press **F5** or choose **View → Refresh Folder Explorer**. The right-click menu also offers refresh and lets you create a file or folder, rename an item, or delete a file. **File → Close Folder** hides the explorer.

**File → Recent Files** and **File → Recent Folders** each keep your last nine items across sessions, with the latest first. Selecting a missing path removes it from the list.

Each tab title has its own **×** using the default wxWidgets AUI tab styling. Click it, middle-click the tab, or press **Ctrl+W** to close the active tab. Drag tabs along the tab bar to reorder them.

**File → Save All** (**Ctrl+Alt+S**) saves modified tabs. edlite asks for paths for untitled buffers and stops if you cancel a save or it fails.

```bash
edlite "/path/to/project" "/path/to/another-file.py"
```

edlite opens UTF-8 and BOM-marked UTF-16 automatically. Choose **File → Open with Encoding** for Windows-1252, ISO-8859-1, or UTF-16 without a BOM. Saves preserve the selected encoding, BOM, and existing line endings. If a new character cannot be represented, saving in the original encoding fails with an error. New lines follow the first line ending in the file. **Edit → Line Endings** converts the buffer to LF, CRLF, or CR.

**Ctrl+F** opens Find, **F3** repeats the current search, and **Ctrl+L** jumps to a line. Press **Enter** in Find to search in the selected direction, **Shift+Enter** to insert a line break, or **Esc** to close the dialog. Find and Replace support **Previous**, **Next**, **Match case**, **Whole word**, and literal multiline text. The PCRE2 mode searches one complete line at a time, preserving context for word boundaries and lookbehind. It supports constructs such as `\d`, `\w`, `|`, and `*?`. In a regex replacement, use `\1` or `$1` for the first capture. **Replace** changes the selected match and continues in the chosen direction. If no match is selected, the first press selects the next match. **Replace All** applies in a single undo step and has separate limits on the number of matches and replacement text. Invalid patterns and search limits appear in the status bar.

**Ctrl+P** opens Quick Open, a live filter over project paths. It lists up to 40,000 project entries, skipping linked descendants, common metadata directories, and `build`, `target`, `dist`, and `out`. It reads regular `.gitignore` files from the project and subdirectories, including directory patterns, `**`, and negations. An ignored parent directory stays excluded until a rule restores the parent. Search ignores are independent of Git's global configuration and tracked-file list.

Open a Git repository root as a folder. **View → Git Line Indicators** toggles the gutter in the active editor. Green marks added lines, blue marks modified lines, and red marks where lines were removed. Red appears beside the next surviving line or at the end of the file. The gutter compares the live buffer, including unsaved edits, with Git's index. Staging the current contents makes the markers clear after refresh. Untracked files appear as additions unless ignored by `.gitignore`.

The gutter refreshes after a short pause in typing and when the window regains focus. **View → Refresh Git Indicators** updates the gutter and the existing file tree indicators. The tree uses `?` for untracked files, `U` for conflicts, `A` for intent to add, and `~` for changed worktree metadata on regular, non-ignored files.

The gutter reads a standard local `.git` index and object store in the open folder and works without launching Git or language servers. It supports loose objects and local pack files. Linked worktrees, alternate object stores, split and sparse indexes, and conflicted files fall outside this comparison. The gutter supports Unicode text up to 2 MiB and 200,000 lines.

Use **Edit → Indent** (**Ctrl+]**) or **Edit → Unindent** (**Ctrl+[**) to shift the selected lines. With no selection, they apply to the current line. The selection keeps its direction after indenting or unindenting. Undo and Redo each apply the entire operation and restore the corresponding selection. **View → Word Wrap** wraps long lines on screen and remembers the setting across launches.

Use **Ctrl+/** for line comments or **Ctrl+Shift+/** for block delimiters in supported languages. **Ctrl+D** selects the current word first, then adds each next occurrence as a separate selection. **Ctrl+Shift+D** duplicates the current line. **Alt+Up** and **Alt+Down** move lines.

**Tools → Settings → Editor** controls the indentation width, tabs or spaces, and whether Enter copies the current line's indentation. Makefiles and Go use hard tabs. The fold margin works with lexers that provide fold levels. Bracket matching follows the caret.

**View → Minimap** opens a compact preview in a resizable split pane on the right. Click it to jump to a line. The preview follows the active tab and shows a bounded window around your position in large files. In **Tools → Settings → Editor**, **Minimap text opacity** controls how strongly preview text is blended into the pane background, from 15% to 100%. The adjacent **Minimap zoom** slider sets the preview text size from 15% to 100% of the editor font size. The default is 36%, about 4 pt with the default 11 pt editor font. Both sliders apply when you click **OK** and the values are saved across launches.

In **Tools → Settings**, **Editor** chooses the font and point size, **Autocomplete** configures language tooling, and **Trusted Folders** manages saved code intelligence permissions. **Syntax Colors** edits the shared token palette and six cycling CSV column colors. **Use Dark Colors** applies a dark editor palette. **Restore Default Colors** returns to the MathWorks-inspired light colors. Both presets retain distinct matched and unmatched brace highlights. The punctuation between CSV fields uses the text color. Quoted commas, escaped quotes, and multiline quoted fields stay in their column. [MathWorks syntax colors](https://www.mathworks.com/help/matlab/ref/matlab.colors-settings.html)

Syntax highlighting uses the filename and recognizes common interpreter shebangs for scripts without a recognized extension. **View → Syntax Language** overrides the choice for the current tab. Highlighting is available without language servers. Supported languages and formats include Python, C/C++, VHDL, MATLAB/Octave, CSV, Java, JavaScript/TypeScript, C#, Go, Rust, Swift, Kotlin, Dart, Ruby, Perl, R, Julia, Lua, shell, PowerShell, batch, SQL, HTML/XML, PHP, CSS, JSON, YAML, TOML, INI, Markdown, LaTeX, Make, CMake, Fortran, Verilog, assembly, Tcl, Visual Basic, Haskell, Pascal, and diffs. Some formats share a general-purpose lexer. The available token roles depend on the lexer.

## Visual diff

**View → Visual Diff** opens a read-only comparison with synchronized vertical scrolling. The right pane shows a snapshot of the active tab, including unsaved edits. Choose the baseline for the left pane.

| Command | Left pane |
| --- | --- |
| **Compare with Saved File** | The active file as it currently exists on disk. |
| **Compare with Another File** | A text file selected from disk. This also works from an untitled tab. |
| **Compare with Git Index** | The staged version in the local repository. An untracked, unignored file compares against an empty baseline. |

Changed lines are highlighted and blank rows align insertions and deletions. Use **Previous Change** and **Next Change** to jump between changed blocks. The comparison treats LF, CRLF, and CR alike and detects a missing final newline. Each side supports up to 2 MiB of decoded text and 200,000 lines. A comparison with many edits can show the changed region as one block. The Git option uses the same local index and object store as the gutter.

## File safety and recovery

edlite checks the disk revision before overwriting a source file and again immediately before committing a staged replacement. It reloads clean buffers when it detects an external change. If a buffer has unsaved edits, edlite keeps it open so you can choose whether to overwrite, reload, or save a separate copy. **File → Reload from Disk** rereads the active file and asks before discarding unsaved edits.

Saving through a symlink targets the resolved file and leaves the link in place. A file with multiple hard links requires **Save As** to a separate path. The editor stages replacements in the destination directory, which needs to be writable. New POSIX source files honor the process umask where the filesystem supports it. Normal saves also support recognized fixed-permission mounts, including WSL DrvFs, FAT/exFAT, and SMB, when the mount can carry out the required atomic operation. Creating a new file requires an atomic no-replace rename or a hard link. Private recovery files retain strict privacy checks. When you replace a shared file whose owner you cannot assign, the saved file takes your ownership while retaining its original group and ordinary access permissions. Linux saves preserve user attributes and the access ACL. The filesystem applies its policy for security attributes, with a save warning if those attributes differ. Windows uses the platform's replacement ACL and stream handling.

Turn on **Tools → Settings → Editor → Keep a local session and crash recovery copy** to remember tabs, selections, and unsaved text in the first window opened at launch. Additional windows prompt to save modified tabs when closed. The 15-second timer captures changed editor buffers and reuses unchanged text. A background worker coalesces saves and handles serialization and disk writes. Recovery files stay in a private per-user directory with a 32 MiB limit. Restoring a session is an explicit choice at startup. If a source file has changed on disk, its recovered text opens in a separate unsaved buffer.

## Folder trust and network scope

edlite has no application-level network client or listener. Its language-server requests use local process pipes. Opening a path on a network drive or mounted share uses the operating system's file access. An enabled language server runs as your account and may use the network, read tool and project configuration, or create files according to its own behavior.

Use **Tools → Settings → Trusted Folders** to add or remove directories and click **OK** to save the list. **Tools → Trust This Folder for Code Intelligence** adds or removes the current scope in the same list. When approving a folder, choose the project root you intend to open for code intelligence. If you open a file by itself, its parent directory is the scope. edlite remembers approved folders across launches and applies revocations to all open windows. A fresh edlite profile starts with an empty list.

Opening a folder populates the folder explorer. Quick Open scans the folder when invoked. The optional clangd background index can write cache files and starts disabled. edlite stores preferences, trusted folders, and recent paths in your user profile. Recovery copies require enabling the recovery option above.

Windows can resolve `.cmd` and `.bat` wrappers for language servers, including npm-installed tools. edlite uses the system command interpreter for these wrappers with AutoRun and delayed expansion disabled. It rejects shell metacharacters and quote or control characters in wrapper paths and arguments. For those arguments use the underlying executable directly. Windows batch wrappers require a working directory on a local or mapped drive.

## Spell check

**Tools → Spell Check** marks suspected misspellings in purple. It checks comments and ordinary plain-text `.txt` files. Right-click a marked word to choose a suggestion from the dictionary. The checker loads Hunspell at runtime and uses the installed US English dictionary by default.

On Debian, Ubuntu, or WSL, install Hunspell and the dictionary.

```bash
sudo apt install libhunspell-1.7-0 hunspell-en-us
```

On Windows, install the matching packages in MSYS2 UCRT64.

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-hunspell mingw-w64-ucrt-x86_64-hunspell-en
```

On Windows, for spell check use the edlite executable installed in the MSYS2 UCRT64 `bin` directory so it finds the optional Hunspell DLL beside it. The portable ZIP contains the editor's linked DLLs. To select another language on Linux or Windows, enter the absolute path to its `.dic` in **Tools → Settings → Editor**. Keep its corresponding `.aff` file in the same directory. The current Hunspell integration supports Linux and Windows. [Hunspell](https://hunspell.github.io/) · [MSYS2 Hunspell](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-hunspell)

## Set up autocomplete

Open **Tools → Settings → Autocomplete**. On macOS, look under **edlite → Settings** if the system moves the Settings command into the application menu. In each server's section, check **Enable** for that server and put its executable name or complete absolute path in **Executable name or full path**. Paste paths with spaces as-is. Enter one token per line in **Extra arguments, one per line**. GUI-launched apps can start with a different `PATH` than Terminal, UCRT64, or an activated Conda shell, so use full paths when in doubt.

Open the source root with **File → Open Folder**, then open a saved file. Approve the root via **Tools → Trust This Folder for Code Intelligence** or **Settings → Trusted Folders**. The approval is saved across launches. Use **Edit → Show Autocomplete** or the shortcut shown beside it to request suggestions. The status bar reports language-server startup and errors. After installing a server or changing paths, open Settings and click **OK** to reconnect.

**Suggestion delay (ms)** in the same tab controls how long the editor waits after the last keystroke before requesting automatic suggestions. The default is **20 ms** and the field accepts 1–5,000 ms. Existing saved values take precedence. Changing it keeps running language servers active. Manual completion with **Ctrl+Space** skips this delay. Server processing takes additional time.

For long lists, the editor ranks and filters the server response using the identifier you have typed before limiting what appears in the popup. For example, after `import matplotlib.pyplot as pl`, typing `pl.plo` narrows the results to names such as `plot` and `plot_date`. The results depend on what Pyrefly can resolve in your project's Python environment.

| Language | Completion source | What to configure |
| --- | --- | --- |
| Python | Pyrefly | The Python interpreter that contains your installed modules, plus any additional module search roots |
| C and C++ | clangd | A compiler toolchain and the flags used by the project |
| Rust | rust-analyzer | Enable the server and choose its executable |
| Go | gopls | Enable the server and choose its executable |
| JavaScript and TypeScript | TypeScript language server | Enable the server and choose `typescript-language-server`, with `--stdio` |
| VHDL | Background symbol index | Optional IEEE, simulator, or vendor library source directories |
| MATLAB and Octave | Background symbol index | Optional MATLAB toolbox or Octave library directories and completion lists |

In trusted folders, use **Tools → Go to Definition** (**F12**) with a language server that supports it. edlite jumps directly to a single definition and offers a chooser when the server returns several. It asks before opening a new file outside the trusted folder. Diagnostic underlines and their hover messages appear in the editor.

Rust `::` triggers completion. Changing tabs flushes pending document edits, and saves notify servers that request save events. Go to Definition synchronizes eligible open buffers in the server's scope so the server can account for unsaved changes.

### Python with Pyrefly

edlite runs `pyrefly lsp` automatically. Paste the path to Pyrefly itself into the **Pyrefly (Python)** executable field and keep its extra arguments empty for a normal setup. The **Python interpreter path (optional)** field selects which Python supplies the project's installed packages. Set it to the path printed by `python -c "import sys; print(sys.executable)"` in the project environment. A Pyrefly installed through pipx can still analyze packages in a separate virtual environment or Conda environment.

#### Debian, Ubuntu, and WSL

```bash
sudo apt update
sudo apt install python3-venv pipx
pipx install 'pyrefly>=1.3'
pipx ensurepath
```

Open a fresh terminal and run `command -v pyrefly` and `pyrefly --version`. Paste the displayed executable path into Settings. For an existing project virtual environment, activate it and run the interpreter discovery command above. For a new one, run `python3 -m venv .venv` at the project root, then install your project's packages using `.venv/bin/python -m pip`. A Linux or WSL edlite build expects Linux executables and Linux interpreter paths, including when the source files live under `/mnt/c`. [pipx installation](https://pipx.pypa.io/stable/how-to/install-pipx.html) · [Pyrefly installation](https://pyrefly.org/en/docs/installation/)

#### macOS

```bash
brew install python pipx
pipx install 'pyrefly>=1.3'
pipx ensurepath
```

Open a fresh Terminal window, run `command -v pyrefly` and `pyrefly --version`, and paste the full path into Settings. For a project virtual environment, run `python3 -m venv .venv` at the project root, install your dependencies using `.venv/bin/python -m pip`, then run `.venv/bin/python -c 'import sys; print(sys.executable)'` to get the interpreter path. Use complete executable paths for launches from Finder. If a server also needs helper binaries from your shell's `PATH`, quit edlite and run `/Applications/edlite.app/Contents/MacOS/edlite` from that Terminal window. Adjust the application path if it is installed elsewhere. [Homebrew pipx](https://formulae.brew.sh/formula/pipx) · [Pyrefly installation](https://pyrefly.org/en/docs/installation/)

#### Windows with python.org Python

In PowerShell, from your project directory, create a virtual environment and install Pyrefly into it. You can use an existing virtual environment by starting with its `python.exe` in the second command.

```powershell
py -3 -m venv .venv
& .\.venv\Scripts\python.exe -m pip install --upgrade "pyrefly>=1.3"
& .\.venv\Scripts\pyrefly.exe --version
(Resolve-Path .\.venv\Scripts\pyrefly.exe).Path
(Resolve-Path .\.venv\Scripts\python.exe).Path
```

Paste the two full paths into the Pyrefly executable and **Python interpreter path (optional)** fields, respectively. If your project uses a different environment, install or locate the server there and use that environment's interpreter. [Python for Windows](https://www.python.org/downloads/windows/) · [Pyrefly installation](https://pyrefly.org/en/docs/installation/)

#### Windows with Anaconda or Miniconda

Use the **Anaconda Prompt** from the Start menu. Run `conda env list` to find your existing project environment, then `conda activate your-environment` using its real name. Install Pyrefly in that environment and record the two executable paths.

```bat
conda install pip
python -m pip install --upgrade "pyrefly>=1.3"
echo %CONDA_PREFIX%
where.exe pyrefly
python -c "import sys; print(sys.executable)"
pyrefly --version
```

If you prefer a fresh environment using Conda packages, run this alternative. Install any additional project packages into the environment you intend to analyze.

```bat
conda create --name edlite-python --override-channels --channel conda-forge python=3.12 pyrefly
conda activate edlite-python
echo %CONDA_PREFIX%
where.exe pyrefly
python -c "import sys; print(sys.executable)"
pyrefly --version
```

In PowerShell, Conda activation requires its shell hook. If needed, run `conda init powershell` from Anaconda Prompt, close PowerShell, and reopen it. Then activate your chosen environment. The install, `where.exe`, and `python` commands above also work there. Use `$env:CONDA_PREFIX` in place of `echo %CONDA_PREFIX%` to see the environment directory.

In edlite, open **Tools → Settings → Autocomplete** and fill in both fields in **Pyrefly (Python)**.

1. Set **Executable name or full path** to the `pyrefly.exe` path under the active environment printed by `where.exe pyrefly`. If there are multiple results, use the one inside the directory printed for `CONDA_PREFIX`. The subdirectory varies with the installation method.
2. Set **Python interpreter path (optional)** to the path that `sys.executable` printed. A Windows Conda environment normally puts `python.exe` directly in its environment directory.
3. Click **OK**, open your project root and a Python file, and trust the folder. For a quick check, try `import pathlib` and request completion after `pathlib.`. Then test an import installed specifically in that Conda environment.

If the server or one of your packages depends on DLL search paths set by Conda activation, quit edlite and launch it from the activated Anaconda Prompt. In the command below, replace the path with your extracted portable copy. This runs the Windows editor and server in the same Windows environment.

```bat
start "" "C:\Apps\edlite\edlite.exe"
```

Install additional project packages into the interpreter's own environment. If the terminal can import a package and completion still reports a missing import, recheck both paths in Settings and check for conflicting interpreter settings in your project's Pyrefly config. [Managing Conda environments](https://docs.conda.io/projects/conda/en/stable/user-guide/tasks/manage-environments.html) · [Pyrefly on conda-forge](https://anaconda.org/conda-forge/pyrefly) · [Pyrefly import resolution](https://pyrefly.org/en/docs/import-resolution/)

#### Project-specific Python settings

edlite's interpreter field applies across projects. To configure each project individually, leave that field blank and set `python-interpreter-path` in the project's `pyrefly.toml`. For a `src` layout, add `search-path` if needed. A Windows example uses forward slashes, including for a Conda environment.

```toml
python-interpreter-path = "C:/Users/you/miniconda3/envs/edlite-python/python.exe"
search-path = ["src"]
```

Use a path like `/home/you/project/.venv/bin/python` on Linux or `/Users/you/project/.venv/bin/python` on macOS. If the project already has `[tool.pyrefly]` in `pyproject.toml`, edit that table instead. Keep machine-specific absolute paths local when sharing the project. [Pyrefly configuration](https://pyrefly.org/en/docs/configuration/)

edlite underlines the diagnostics Pyrefly sends for open Python files. Rest the center of the I-beam over a symbol to see its signature, type, or docstring alongside any diagnostic on that symbol. The editor checks that the pointer still covers the same symbol when a reply arrives and retries once if Pyrefly is still resolving it. You can also put the caret in a symbol and press **Shift+F1** or choose **Edit → Inspect Symbol**. This reports whether Pyrefly returned any information. [Pyrefly IDE features](https://pyrefly.org/en/docs/IDE-features/)

For library hover, point **Python interpreter path** at the environment where you installed the libraries. Activate that environment and run `python -c "import sys; print(sys.executable)"` to get the path. Pyrefly resolves imports through that interpreter and the project's configured search paths. It can display source or stub documentation it finds. Some libraries supply documentation only at runtime, such as versions of Matplotlib that copy the `pyplot.plot` docstring from `Axes.plot`. A project setting of `check-unannotated-defs = false` can also suppress hover inside unannotated functions. [Pyrefly import resolution](https://pyrefly.org/en/docs/import-resolution/) · [Pyrefly configuration](https://pyrefly.org/en/docs/configuration/)

### C and C++ with clangd

#### Debian, Ubuntu, and WSL

```bash
sudo apt update
sudo apt install clangd build-essential cmake ninja-build
command -v clangd
clangd --version
```

The compiler and C/C++ system headers come from `build-essential`. Use the executable printed by `command -v`, typically `/usr/bin/clangd`, in the **clangd (C/C++)** row. Generate build metadata in the same Linux or WSL environment that will run clangd. [clangd installation](https://clangd.llvm.org/installation)

#### Windows

For an MSYS2 project, run this in **MSYS2 UCRT64**.

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-clang \
  mingw-w64-ucrt-x86_64-clang-tools-extra mingw-w64-ucrt-x86_64-gcc \
  mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja
clangd --version
cygpath -w "$(command -v clangd)"
```

Set the **clangd (C/C++)** executable to that Windows path, usually `C:\msys64\ucrt64\bin\clangd.exe`. For an MSVC project you can also use the official Windows clangd binary and generate the database from the Visual Studio Developer Command Prompt with the project's actual compiler and flags. Keep paths in the database native to Windows. [MSYS2 clang-tools-extra](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-clang-tools-extra) · [Official clangd releases](https://clangd.llvm.org/installation)

#### macOS

Run `xcode-select --install` if you need Apple's Command Line Tools and SDK. Then use the Homebrew LLVM server.

```bash
brew install llvm cmake ninja
"$(brew --prefix llvm)/bin/clangd" --version
printf '%s\n' "$(brew --prefix llvm)/bin/clangd"
```

Paste the printed absolute path into the **clangd (C/C++)** executable field. An Apple toolchain with clangd may also provide an executable through `xcrun --find clangd`. The project can use the Apple compiler while edlite uses Homebrew clangd. If macOS SDK headers are missing, check `xcrun --sdk macosx --show-sdk-path` and regenerate the compile database with your project's correct SDK and compiler. [Homebrew LLVM](https://formulae.brew.sh/formula/llvm) · [clangd system headers](https://clangd.llvm.org/guides/system-headers)

#### Configure a C or C++ project

edlite's default clangd arguments limit the server to two worker threads. The **Allow clangd to write its background index** option enables a persistent project index. The editor also displays clangd's diagnostics and hover replies. [clangd index configuration](https://clangd.llvm.org/config#index)

For a quick C check, trust the folder, open a saved `.c` file with `#include <stdio.h>`, and type `snpr` inside a function. Select `snprintf` from the suggestions, and hover over it to see the information clangd provides. **Ctrl+Space** requests suggestions on demand. [clangd features](https://clangd.llvm.org/features)

For a CMake project, generate a compilation database. Use the original project's usual configuration flags in addition to this option.

```bash
cmake -S . -B build -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
```

Use a fresh build directory if the existing CMake build uses a different generator. clangd can find the database in the project root or its `build` directory. For a custom build directory, add a single Settings argument such as `--compile-commands-dir=C:/projects/example/out`. A small project can use `compile_flags.txt` at its root, with one compiler flag per line, such as `-std=c++17` for a C++-only project or `-std=c17` for a C-only project, and `-Iinclude` if needed. Use the database for mixed C and C++ or code with per-file flags. [clangd compile commands](https://clangd.llvm.org/design/compile-commands)

If clangd cannot locate the standard library for a trusted MinGW GCC toolchain, regenerate the database in UCRT64 with its `g++` driver and add `--query-driver=C:/msys64/ucrt64/bin/g++.exe` to the clangd argument list. Adjust the path to the actual compiler in the database. clangd can execute a matching driver to query its headers. For an initial check, include `<vector>`, then request suggestions after `std::vec`. Try a type or function from an included project header as a second check. [clangd driver configuration](https://clangd.llvm.org/guides/system-headers)

### Rust, Go, JavaScript, and TypeScript

These servers are optional and start disabled. Install only the ones you use, then enable the corresponding section in **Autocomplete**. The following install commands work from a host shell on Windows, Linux, and macOS with the appropriate toolchain installed. For WSL, install the Linux tools inside WSL. Use absolute paths for each server, especially if you open edlite from a desktop launcher.

For **Rust**, install Rust via Rustup, then run these commands from the project root to use the project's Rust toolchain.

```text
rustup component add rust-analyzer rust-src
rustup which rust-analyzer
rust-analyzer --version
```

Use the path printed by `rustup which rust-analyzer` in **rust-analyzer (Rust)**. Keep Cargo and Rust on the app's inherited `PATH` for project analysis. Open the folder containing `Cargo.toml` or the Cargo workspace manifest. [Rust installation](https://rustup.rs/) · [rust-analyzer installation](https://rust-analyzer.github.io/book/installation.html)

For **Go**, install the current Go toolchain, then run these commands.

```text
go install golang.org/x/tools/gopls@latest
go env GOBIN GOPATH
```

Use `gopls.exe` on Windows and `gopls` on Linux or macOS. Look in the printed `GOBIN` directory, or in `bin` under `GOPATH` when `GOBIN` is empty. Paste the full executable path into **gopls (Go)**. Put `go` on the editor's `PATH` so gopls can run it, and open the folder that contains `go.mod` or `go.work`. [Install Go](https://go.dev/doc/install) · [Install gopls](https://go.dev/gopls/)

For **JavaScript and TypeScript**, install the current Node.js LTS release, then run these commands in your usual shell. On Windows, use Command Prompt or `npm.cmd` in PowerShell if its execution policy blocks an npm PowerShell shim.

```text
npm install -g typescript-language-server typescript@6
typescript-language-server --version
```

Use `command -v typescript-language-server` on Linux and macOS or `where.exe typescript-language-server.cmd` on Windows to find the launcher. Paste the full path into **TypeScript language server**, then keep `--stdio` as its single extra argument. Use the recommended `typescript@6` package, which provides `tsserver` for this language-server wrapper. Open the project folder containing your `tsconfig.json`, `jsconfig.json`, or source files. If the wrapper or server needs `node` from a shell-managed install, quit edlite and start it from that same shell. [Node.js downloads](https://nodejs.org/en/download) · [TypeScript Language Server installation](https://github.com/typescript-language-server/typescript-language-server#installing)

### VHDL with vendor libraries

Open and trust the source folder. The same built-in index works on Windows, Linux, and macOS without a server executable. edlite scans VHDL files in the background and suggests identifiers with VHDL's case-insensitive matching. Common VHDL keywords and IEEE names are available too. To extend the suggestions, add an absolute directory containing IEEE, simulator, or vendor VHDL source under **VHDL library paths, one per line**. For example, with GHDL installed, run `ghdl --disp-config` to find its library installation and locate directories containing `.vhd` files. You can also add an absolute path to a `.txt` file with one identifier per line. [GHDL command reference](https://ghdl.github.io/ghdl/using/CommandReference.html)

### MATLAB and Octave with toolbox names

Open and trust the source folder to pick up names from its `.m` files. The editor also includes a set of common functions. On all three platforms add absolute directories in **MATLAB / Octave library paths, one per line**. In MATLAB, run `fullfile(matlabroot, 'toolbox')` to find the toolbox tree and choose the directories you use. In a terminal with Octave installed, run `octave-config -p FCNFILEDIR` to find the directory of bundled functions. If your Octave installation does not provide `octave-config` in the terminal, run `path` at the Octave prompt and copy the relevant function directories. [MATLAB toolbox paths](https://www.mathworks.com/help/matlab/matlab_env/what-is-the-matlab-search-path.html)

To add Octave runtime names, including functions from packages you have loaded, run this at the Octave prompt and add the resulting file's absolute path to the same Settings field.

```octave
fid = fopen('octave-completions.txt', 'wt');
for initial = ['A':'Z' 'a':'z' '_']
  names = completion_matches(initial);
  fprintf(fid, '%s\n', names{:});
endfor
fclose(fid);
```

Library scans use names from the file system and optional text lists, without launching MATLAB or Octave. Matching is case-sensitive. An installed toolbox path helps with function names, while type inference, struct members, and package-qualified semantics require a full language server. [Octave completion functions](https://docs.octave.org/interpreter/Commands-for-Completion.html)

## Source layout and behavior

| File | Responsibility |
| --- | --- |
| `src/Main.cpp`, `src/MainFrame.h` | Application window, widget composition, menus, and event routing |
| `src/DocumentsUi.cpp`, `src/FileEditor.cpp` | File tabs, saving and reloading, session restore, and editor behavior |
| `src/ProjectUi.cpp`, `src/SearchUi.cpp` | Folder explorer, Quick Open, and single-file find and replace |
| `src/DefinitionUi.cpp` | Definition navigation and location chooser |
| `src/DiffUi.cpp`, `src/DiffView.cpp` | Visual diff commands and synchronized read-only panes |
| `src/TextDiff.cpp` | Bounded line comparison shared by Visual Diff and the Git gutter |
| `src/Settings.cpp` | Persistent settings and the tabbed settings dialog |
| `src/FileStorage.cpp` | Text encodings, disk revisions, and staged saves |
| `src/SessionStore.cpp` | Opt-in private session and recovery state |
| `src/ProjectSearch.cpp` | Project file listing, ignore rules, and advisory Git indicators |
| `src/GitChanges.cpp`, `src/GitGutter.cpp` | Git index comparison and background line markers |
| `src/EditorTools.cpp` | Comments, multiple selections, and regular-expression search |
| `src/RegexSearch.cpp` | PCRE2 patterns and UTF-8 match ranges |
| `src/ProcessLaunch.cpp` | Server executable resolution and platform-specific launch |
| `src/WindowChrome.cpp` | Native GTK title-bar controls |
| `src/Highlighting.cpp` | Language detection, stock lexer configuration, and CSV column coloring |
| `src/LanguageIntelligence.h`, `src/LanguageIntelligence.cpp`, `src/intelligence/` | Module interface, registry, and individual language implementations |
| `src/Completion.cpp` | Typing debounce, completion edits, and symbol inspection |
| `src/LanguageServer.cpp` | Subprocess lifecycle and stdio JSON-RPC |
| `src/SpellCheck.cpp` | Hunspell loading, Unicode spelling checks, and suggestions |
| `src/Minimap.cpp` | Optional stock editor preview and line navigation |
| `src/WorkspaceSymbols.cpp` | Cancellable local symbol indexing and prefix matching |

Python, C/C++, Rust, Go, JavaScript/TypeScript, VHDL, and MATLAB/Octave each have a built-in language intelligence module in `src/intelligence/`. A module describes its language server and completion rules or its local symbol scanner and built-in names. To add a module, implement its descriptor, register it in `LanguageIntelligence.cpp`, and add its source to `CMakeLists.txt`. A language with new settings or lexer support also needs the corresponding settings or highlighting entries. Syntax highlighting lives in the core. The editor owns document synchronization, request scheduling, and presentation for every module.

Language-server requests use a 2 MiB editor-buffer limit. The local scanner skips symlinked descendants and common metadata directories, bounds the files and bytes it scans, and refreshes the project index on save. Large toolboxes can be represented by explicit name lists. Syntax highlighting still works when the relevant autocomplete tool is unavailable.

Completion, hover, and definition requests reuse unchanged document snapshots. Complete suggestion lists can be filtered locally as you type. Language servers get a bounded opportunity to exit cleanly before forced termination. Polling slows while a server is idle. Spell checking prioritizes visible text, then checks the rest of the file in bounded slices. CSV edits propagate through quoted records until the state converges, with additional styling processed in idle time or as it comes into view.
