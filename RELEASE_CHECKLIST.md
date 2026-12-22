# Release checklist

The steps to cut a release, in order. Releases come from the public repository, which holds only what it takes to build and package the port: `tools/export_public.py` makes its tree from this repository's `main` as one commit on the `public` branch, pushed there as `main`. A release is a version tag `vX.Y.Z` there; its automatic build turns it into a draft release on GitHub with the zips (see [docs/BUILDING.md](docs/BUILDING.md#release-package)), which is checked and then published by hand.

## 1. Before tagging

- [ ] `main` builds and its tests pass on GitHub (Actions, Build).
- [ ] Locally, on the commit to be released: `ctest --test-dir build/windows`, `python3 -m unittest discover -s tests`, `python3 tools/golden.py check`, `python3 tools/parity_check.py check`, `python3 tools/level_smoke.py --transition end,retry,death`, `python3 tools/level_smoke.py --mp-solo`, `python3 tools/bad_input_check.py` and `python3 tools/restart_soak.py --every 1500` (200 in-place restarts: memory, handles and graphics memory must stay flat) `python3 tools/restart_soak.py --levels 12,9,9 --wide --real-time --restarts 40 --every 1500` (level changes with the wide pass, in real time: no changed disc reads, no crash) and `python3 tools/menu_mouse_check.py` (every described menu screen walked with the mouse: 0 checkpoints failed) (see [docs/TESTING.md](docs/TESTING.md) for their options).
- [ ] The README, [docs/SETTINGS.md](docs/SETTINGS.md) and `pc/release/PLAYING.txt` match what the game does (keys, settings, defaults).

## 2. Version bump

- [ ] In `pc/main/version.h`, set `PC_VERSION_MAJOR`, `PC_VERSION_MINOR`, `PC_VERSION_PATCH` and `PC_VERSION_STRING` to the new version, without `-dev` (for example `0.2.0`).
- [ ] Commit it alone: `Version 0.2.0`.

## 3. Export, push and tag

- [ ] Push `main` here (`git push origin main`), and keep a note of the commit exported: `git tag -a source-v0.2.0 -m "Exported as v0.2.0"` (not `v*`, so this repository makes no release of it).
- [ ] Export it, with `main` checked out: `python3 tools/export_public.py` makes one commit, `Version 0.2.0`, on the local branch `public`, on top of the last release's (`--fresh` for an orphan, `--list` to see the files first). It refuses if a dev-only path (tests, the golden, parity and soak tools, this checklist, the dev docs) or a local path (`/mnt/c`, `C:\Users`, `/home/`) would leak in. The public versions of the CI workflow and `docs/BUILDING.md` are `pc/public/build.yml` and `pc/public/BUILDING.md`: keep them in step when `.github/workflows/build.yml` changes.
- [ ] Build the export from a clean checkout, without the dev tools:

  ```sh
  git worktree add build/public-check public
  cd build/public-check
  git submodule update --init
  mkdir -p build && ln -s ../../tools build/tools   # this checkout's llvm-mingw, or set LLVM_MINGW
  cmake -S . -B build/windows -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/windows-x64.cmake
  ninja -C build/windows -j3
  python3 tools/package.py --out build/package
  cd ../.. && git worktree remove --force build/public-check
  ```

- [ ] Push it as the public repository's `main`, then tag that commit there and push the tag:

  ```sh
  git push PUBLIC_REMOTE public:main
  git tag -a v0.2.0 -m "Version 0.2.0" public
  git push PUBLIC_REMOTE v0.2.0
  ```

  The tag must be `v` and the same version as `PC_VERSION_STRING`.

## 4. The draft release

- [ ] The tag's run of Actions, Build in the public repository passes: it builds, packages, and makes a draft release named for the tag with two zips:
  - `moh-frontline-0.2.0-COMMIT-windows-x64.zip`, for players;
  - `moh-frontline-0.2.0-COMMIT-windows-x64-debug.zip`, `moh_frontline.debug` for crash backtraces.

## 5. Check the package

Download both zips from the draft.

- [ ] COMMIT in their names is the tagged public commit (`git rev-parse --short=10 v0.2.0`).
- [ ] The player zip is one folder, `moh-frontline-0.2.0-COMMIT-windows-x64`, holding: `moh_frontline.exe`; `SDL3.dll`, `webgpu_dawn.dll`, `dxcompiler.dll`, `dxil.dll`, `nod.dll`, `png16.dll`, `zlib1.dll`; `initial_pipeline_cache.db`; `PLAYING.txt` (its first line names `0.2.0 (COMMIT)`); `LICENSE.txt`; `THIRD_PARTY_NOTICES.md`; the `licenses` folder.
- [ ] Not in it: `moh_frontline.debug`, `settings.ini`, `bindings.ini`, any game data. About 21 MB (49 MB unzipped).
- [ ] `THIRD_PARTY_NOTICES.md` names everything shipped; a new or updated library has its license in `licenses`.

## 6. Smoke test the zip in a fresh folder

On Windows, with your own disc image:

- [ ] Run the scripted part from PowerShell. It unzips into a new folder, checks the files, and with a fresh user folder runs `--version`, `--verify-disc` and a short headless run of the first level; it opens no window:

  ```powershell
  powershell -ExecutionPolicy Bypass -File tools\release_smoke.ps1 -Zip PATH\TO\moh-frontline-0.2.0-COMMIT-windows-x64.zip -Disc "PATH\TO\disc image.iso" -Work C:\smoke
  ```

  It should end with `all passed`.
- [ ] By hand: unzip the zip into a new folder (not the build folder), rename `%APPDATA%\Medal of Honor Frontline` out of the way for a moment (or keep it: then the disc is already chosen), and double-click `moh_frontline.exe` in Explorer. No console window; it asks for the disc image, checks it and plays. Play into the first level, open the settings (F1), switch to full screen and back (Alt+Enter), quit. `logs\moh_frontline.log` names the version and commit. Put your own user folder back.
- [ ] Note what Windows says about the unsigned `.exe` (SmartScreen, Smart App Control), for the release notes.
- [ ] For a release that changes start-up, the installer or the packaging: the fresh-Windows test below.

## 7. Publish

- [ ] Edit the draft's notes: what changed since the last release, what you need (from the README), anything known not to work yet, and that the `.exe` isn't signed yet. While the version is 0.x, tick "Set as a pre-release".
- [ ] Publish.
- [ ] Download the published zip once more and check it is the one tested (same size and name).

## 8. After the release

- [ ] Set `pc/main/version.h` to the next version with `-dev` (for example `0.2.1-dev`) and commit.

## Later: code signing

Not done yet. Smart App Control blocks unsigned programs, and players can't be asked to turn it off, so version 1 has to be signed. The route chosen is free code signing for open-source projects through the SignPath Foundation, once the repository is public, shortly before version 1:

1. Make the repository public (no game data is in it or in its history; check again before).
2. Apply to the SignPath Foundation for an open-source code signing certificate, and meet its conditions at that time (as of writing: an open-source license, the release built from the public source by the automatic build, and a code signing policy stated in the project).
3. Add signing to the automatic build: the tag's run sends `moh_frontline.exe` (and the DLLs the port builds itself, if any) to SignPath to sign before `tools/package.py` zips them. The prebuilt DLLs keep their makers' signatures.
4. Add to this checklist: in step 5, check the `.exe`'s signature (Properties, Digital Signatures); in step 6, that Windows no longer warns.
5. Run the fresh-Windows test below with Smart App Control on.

## Fresh-Windows test

What Milestone 8 of the plan asks for: a fresh Windows install, with Smart App Control on, can download the zip, start the game, find the disc and play. Run it before version 1, and for a release that changes start-up, the Visual C++ runtime prompt or the packaging.

Windows Sandbox would be the quickest way, but it needs Windows 10 or 11 Pro, Enterprise or Education; on Windows Home it isn't available (nor is Hyper-V). On Home, use a virtual machine:

1. Install a free virtual machine program (Oracle VirtualBox or VMware Workstation Pro, which is free for personal use).
2. Download the Windows 11 disc image from Microsoft's Windows 11 download page and install it in a new virtual machine: 4 processor cores, 8 GB of memory, 64 GB of disk. A fresh install turns Smart App Control on (in evaluation mode); leave it so. It doesn't need to be activated for this.
3. Don't install the Visual C++ Redistributable or anything else: the point is a PC that has nothing.
4. Share a folder from your PC with the virtual machine (VirtualBox: Devices, Shared Folders; tick read-only) holding the release zip, `tools\release_smoke.ps1` and your disc image. Copy the zip into the virtual machine's Downloads, as a player would have it (a zip downloaded through the browser is better still: Windows then marks it as from the internet, which is what Smart App Control judges).
5. Unzip it and double-click `moh_frontline.exe`. Note what Windows says: SmartScreen, Smart App Control. With the runtime missing, the game should say so and offer to install it: choose Install, accept Windows' prompt, and the game should start by itself after.
6. Choose the disc image from the shared folder. The virtual machine has no real graphics card, so the game may not start its graphics; if so, note the message, then run the scripted check with Windows' software renderer in PowerShell:

   ```powershell
   powershell -ExecutionPolicy Bypass -File \\VBOXSVR\share\release_smoke.ps1 -Zip $HOME\Downloads\moh-frontline-0.2.0-COMMIT-windows-x64.zip -Disc "\\VBOXSVR\share\disc image.iso" -Warp
   ```

   (the share's path depends on its name; `-Warp` draws in software, slowly, but it checks everything else).
7. Snapshot the virtual machine before step 5, so the next release can be tested on the same fresh Windows.

On a Windows edition that has it, Windows Sandbox does the same in one step. Turn it on in Windows Features ("Windows Sandbox"; it needs an administrator and a restart), then save this as `moh-smoke.wsb`, with the folder paths changed to a folder holding the zip, `release_smoke.ps1` and the disc image, and double-click it:

```xml
<Configuration>
  <MappedFolders>
    <MappedFolder>
      <HostFolder>C:\path\to\release-test</HostFolder>
      <SandboxFolder>C:\release-test</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
  </MappedFolders>
  <LogonCommand>
    <Command>powershell -ExecutionPolicy Bypass -NoExit -Command "&amp; C:\release-test\release_smoke.ps1 -Zip (Get-ChildItem C:\release-test\moh-frontline-*-windows-x64.zip | Where-Object Name -notlike '*-debug.zip' | Select-Object -First 1).FullName -Disc (Get-ChildItem C:\release-test -Include *.iso,*.rvz,*.gcm,*.wia,*.gcz,*.ciso -Recurse | Select-Object -First 1).FullName -Work C:\smoke"</Command>
  </LogonCommand>
</Configuration>
```

The sandbox opens a window, runs the smoke test in a PowerShell window inside it, and is wiped when closed. Its virtual graphics may need `-Warp` added to the command, as in a virtual machine.
