# Packaging Driftline

The version number comes from `project(Driftline VERSION ...)` in `CMakeLists.txt`; change it there only.

## Windows

    .\build.ps1 -Package

builds, tests, fills `dist\` as usual, then makes:

- `dist\Driftline-<version>-windows-x64.zip`: a folder that runs on 64-bit Windows 10/11 with nothing
  installed. It holds `driftline.exe`, what `windeployqt` adds, the Visual C++ runtime as loose DLLs
  (`msvcp140.dll`, `msvcp140_1.dll`, `msvcp140_2.dll`, `vcruntime140.dll`, `vcruntime140_1.dll`) and `README.txt`.
  `packaging\windows\package.ps1` stops with an error if anything in the folder needs a DLL that is not in
  the folder and not part of Windows.
- `dist\Driftline-<version>-windows-x64-setup.exe`: an installer (Start menu entry, optional desktop icon,
  `.drift` files open in Driftline, uninstaller; installs for the current user, no administrator password).
  Made only when [Inno Setup](https://jrsoftware.org/isinfo.php) 6.3 or later is installed; otherwise
  the step is skipped with a message. The script is `packaging\windows\driftline.iss`.

`driftline.exe` gets its icon and version details from `packaging\windows\driftline.rc.in`.

## Linux

    ./build.sh --package

builds, tests, then makes `dist/driftline_<version>_<arch>.deb` with CPack. It installs `/usr/bin/driftline`,
a menu entry, icons, and the `.drift` file type, and depends on the Qt 6 packages of the release it was
built on (so build it on the oldest release you want to support). Install with `sudo apt install ./dist/driftline_*.deb`.

Without a package: `cmake --install <build folder> --prefix ~/.local` puts the same files in place.

### AppImage (untested)

    sh packaging/linux/appimage.sh

makes `dist/Driftline-<version>-<arch>.AppImage`. It needs `linuxdeploy` and `linuxdeploy-plugin-qt`, which it
uses if they are already there and never downloads. Without them it fills `<build folder>/AppDir` and stops with a
message saying what is missing. Build on the oldest release you want to support.

### Flatpak (untested)

    flatpak-builder --user --install --force-clean /tmp/driftline-flatpak packaging/linux/org.driftline.Driftline.json

needs `flatpak-builder` and the KDE 6.8 runtime and SDK (`org.kde.Platform` and `org.kde.Sdk`) already installed.
The app is allowed to read and write your home folder, so that opening, saving and exporting many pictures at
once work. Before publishing, change the id `org.driftline.Driftline` to one based on an address you own (in the
manifest, its file name and the packaging test) and add an AppStream description file.

## Icons

`packaging/icons` holds the icon as files, because installers and the `.exe` need files. They are drawn by
`appIconImage()` in `src/appicon.cpp`. After changing the drawing, make them again:

    driftline --write-icons packaging/icons

A test fails while the files and the drawing disagree.

## What was checked (2026-12-23)

Checked:

- Windows 11, MSVC, Qt 6.8.3: `build.ps1` and `build.ps1 -Package`. The `.exe` shows the icon and version 0.2.0.
  The zip was unpacked and started with only Windows on the PATH: the window opened, and Qt and the C++ runtime
  were loaded from the unpacked folder. Every DLL it needs from outside the folder is a Windows system DLL.
- Ubuntu 24.04 (WSL), GCC 13, Qt 6.4.2: `./build.sh` and `./build.sh --package`; `dpkg -c` lists the files above;
  `apt-get -s install` (a dry run) accepts the package with no missing dependencies; `cmake --install` into a
  scratch prefix; `update-mime-database` accepts the file type; what `build.sh` prints for a compile error
  and for a failing test.

Not checked:

- **The installer script has never been compiled or run**: Inno Setup is not on the build PC.
- The zip on a PC that really has no Visual Studio or Qt (only the DLL check and the clean-PATH run above).
- Really installing the `.deb`, the menu entry and double-clicking a `.drift` file on a Linux desktop
  (WSL has no desktop). `desktop-file-validate` and `lintian` were not available.
- Other Linux releases, and 32-bit or ARM builds.
- **The AppImage has never been made**: `linuxdeploy` was not available. Only the `AppDir` step and the
  "tool is missing" message were run.
- **The Flatpak has never been built**: `flatpak-builder` was not available.

Before giving packages to the public: put a real contact address in `CPACK_PACKAGE_CONTACT`
(`CMakeLists.txt`), and add the full text of the LGPL version 3 next to `packaging/windows/README.txt`
(Qt's licence asks for it; the file only links to it today).
