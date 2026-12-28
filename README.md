# TreeLight

A disk space analyzer for Linux with the layout of WizTree: folder tree with
"% of parent" bars, file type list, cushion treemap, and a largest-files view
with search. Inspired by Filelight; it is a separate program and shares no code.

![TreeLight scanning /usr](docs/screenshot.png)

## Build and install (no root needed)

    cmake -S . -B build -DCMAKE_INSTALL_PREFIX="$HOME/.local"
    cmake --build build -j
    cmake --install build

Needs a C++17 compiler, CMake and the Qt 6 development files (qt6-qtbase-devel).

## Using it

- Pick a drive or folder, press Scan. F5 rescans.
- Treemap: click to find a file in the tree, double-click or scroll to zoom,
  Backspace to zoom out.
- File View (Ctrl+F): `steam shader` needs both words, `*.mp4|*.mkv` means
  either pattern.
- File types list: click to highlight in the treemap, double-click to list them.
- Del moves to Trash, Shift+Del deletes for good. Both ask first.
- Command line: `treelight /some/folder`, or `treelight --scan-only /some/folder`.

## Limits

- It reads folder by folder (in parallel). WizTree's direct NTFS table reading
  is not implemented.
- On btrfs, "Allocated" does not reflect compression, and shared (reflinked or
  snapshot) data is counted each time it appears.
- Folders only root can read are reported but not measured.

## Uninstall

    xargs rm -v < build/install_manifest.txt
