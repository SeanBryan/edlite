# Put edlite on GitHub from your browser

<!-- SPDX-License-Identifier: GPL-3.0-only -->

This guide uses the GitHub website for creating the repository, uploading files, and starting builds. The Actions workflow is already written. GitHub supplies the build machines.

## 1. Extract the source bundle

Extract **edlite-1.4.1-github.zip** into a new local folder. Open the folder until you can see `CMakeLists.txt` beside `README.md` and `src`. Those are the items that belong at the repository root.

```text
CMakeLists.txt
README.md
GITHUB-SETUP.md
LICENSE
NOTICE.md
src/
ci/
packaging/
.gitignore
.github/workflows/build.yml
```

Keep the `src`, `ci`, and `packaging` directory structure intact. The workflow file may be hidden in a desktop file browser. On macOS Finder, **Command+Shift+.** toggles hidden files. The separate `edlite-1.4.1-build.yml` download contains the same workflow text if you prefer to open it directly.

## 2. Create the repository

1. Sign in to GitHub and go to [github.com/new](https://github.com/new).
2. Select the owner and enter `edlite` as the repository name. Choose the visibility you want. A private repository is an option while you are setting it up.
3. Turn on **Add README** to create the initial branch and make the upload controls available. Use the bundled GPLv3 `LICENSE` when you upload the project files. Choose **Create repository**.

For an existing repository, open its **Code** tab and follow the same upload steps at the root. Use a new branch and a pull request if the default branch is protected or if you want to review the upload first. GitHub's upload operation updates paths you supply. Review obsolete files separately if replacing a previous version. [GitHub repository creation](https://docs.github.com/en/repositories/creating-and-managing-repositories/creating-a-new-repository) · [Upload files in the browser](https://docs.github.com/en/repositories/working-with-files/managing-files/adding-a-file-to-a-repository)

## 3. Upload the source and packaging files

1. At the repository root, select **Add file → Upload files**.
2. From the extracted folder, drag in `src`, `ci`, `packaging`, `CMakeLists.txt`, `README.md`, `GITHUB-SETUP.md`, `LICENSE`, and `NOTICE.md`. Include `.gitignore` if it is visible. Drag each folder as a folder to retain its paths. Leave `.github` for the next step.
3. Check the upload preview. It should contain paths such as `src/Main.cpp`, `ci/package-windows.sh`, and `packaging/edlite.desktop`, with `CMakeLists.txt` at the top level. Upload the extracted items themselves.
4. Enter a commit message such as `Import edlite 1.4.1`. Commit to the default branch for a new repository. If you chose a new branch, open the offered pull request and merge it when ready.

If the uploader skipped `.gitignore`, use **Add file → Create new file**, enter `.gitignore`, and paste the archive's file contents. It keeps local build outputs out of future commits. The source upload fits within GitHub's 100-file browser limit. [Browser upload limits](https://docs.github.com/en/repositories/working-with-files/managing-files/adding-a-file-to-a-repository) · [Creating files in the browser](https://docs.github.com/en/repositories/working-with-files/managing-files/creating-new-files)

## 4. Install the workflow in the repository

1. From the root of the **Code** tab, select **Add file → Create new file**.
2. In the file-name box, enter `.github/workflows/build.yml`. The two `/` characters create the nested folders in the web editor.
3. Open `.github/workflows/build.yml` from the extracted bundle or open the separate `edlite-1.4.1-build.yml` download. Copy its entire contents into GitHub's file editor, including the license comment at the top. Paste the YAML as plain text and keep its indentation.
4. Choose **Commit changes…** and give the commit a message such as `Build and package edlite on GitHub Actions`. Commit it to the default branch or merge the workflow pull request.
5. Return to **Code** and verify the workflow is at `.github/workflows/build.yml`. In **Actions**, select **Build edlite** and open the run for your workflow commit.

The workflow runs on pushes and pull requests and also supports manual runs. Each browser commit to the repository branch is a push. A push containing several commits builds the pushed tip, and a pull request run checks the proposed merge. To rerun on demand, open **Actions → Build edlite → Run workflow**, choose the branch, and confirm. The workflow must be on the default branch for the manual trigger to appear. The supplied workflow uses GitHub-hosted runners and needs no repository secrets. [Manually running a workflow](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/manually-run-a-workflow)

If Actions are disabled or a job reports that an action is blocked, check **Settings → Actions → General** or ask the organization owner. The workflow uses `actions/checkout`, `actions/upload-artifact`, and `msys2/setup-msys2`. A failed job's log identifies the failed configure, compilation, packaging, or startup step. [Repository Actions settings](https://docs.github.com/en/repositories/managing-your-repositorys-settings-and-features/enabling-features-for-your-repository/managing-github-actions-settings-for-a-repository)

## 5. Download a build

Open the successful run under **Actions → Build edlite**. Find **Artifacts** on the run summary. Sign in with an account that can read the repository, click the artifact you want, and extract GitHub's download ZIP. The workflow requests 14 days of artifact retention. [Downloading workflow artifacts](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/download-workflow-artifacts)

| Artifact | Payload | Run or install |
| --- | --- | --- |
| `edlite-windows-x64` | `edlite-windows-x64.zip` | Extract the inner ZIP. Open `edlite/edlite.exe` and keep the adjoining DLLs with it. The editor can run without MSYS2 on the destination PC. |
| `edlite-linux-ubuntu24.04-x64` | `edlite_1.4.1_amd64.deb` | On Ubuntu 24.04 x64 or Ubuntu 24.04 in WSL, open a terminal in the download directory and run `sudo apt install ./edlite_1.4.1_amd64.deb`. Launch edlite from the desktop menu or run `/usr/bin/edlite`. For other Linux distributions, use the README's source build instructions. |
| `edlite-macos-arm64` | `edlite-macos-arm64.zip` | Extract the inner ZIP on Apple Silicon macOS 15 or later, move `edlite.app` to Applications, and open it. The app is ad-hoc signed. See Apple's guidance if Gatekeeper prompts when opening your own verified build. |

The editor packages contain the app and its required runtime support, with Linux shared dependencies installed by APT. Set up optional language servers on the machine where the editor runs. The [README language setup](README.md#set-up-autocomplete) includes Windows Conda instructions. The macOS job produces an Apple Silicon app. An Intel Mac can build a native app from source using the macOS instructions in the README. [Apple guidance for opening apps](https://support.apple.com/en-us/102445)

Each package includes the [GPLv3 text](LICENSE), third-party notices, and a `edlite-source.zip` archive of the commit used to build it. See the [README](README.md#install-a-packaged-build) for where each platform installs those files.

## Optional permanent download page

After testing the artifacts, open the repository's **Releases** page and choose **Draft a new release**. Select a tag such as `v1.4.1` targeting the commit you tested. Attach the inner Windows and macOS ZIPs and the Linux `.deb` as release assets. Keep the included source archives and notices with the packages. Publish the release when ready. [Creating and publishing a GitHub release](https://docs.github.com/en/repositories/releasing-projects-on-github/managing-releases-in-a-repository)

## What each CI job does

- **Windows** compiles in MSYS2 UCRT64, collects linked runtime DLLs, checks that edlite starts without the build toolchain on `PATH`, then archives the portable folder.
- **Linux** compiles on Ubuntu 24.04, builds a `.deb` with CPack, installs it on the runner, and checks startup under Xvfb.
- **macOS** compiles on an Apple Silicon macOS 15 runner, embeds linked Homebrew libraries, verifies the resulting bundle and its ad-hoc signature, and archives the app.

[GitHub-hosted runner reference](https://docs.github.com/en/actions/reference/runners/github-hosted-runners) · [MSYS2 Actions setup](https://github.com/msys2/setup-msys2) · [CPack DEB generator](https://cmake.org/cmake/help/latest/cpack_gen/deb.html) · [CMake BundleUtilities](https://cmake.org/cmake/help/latest/module/BundleUtilities.html)
