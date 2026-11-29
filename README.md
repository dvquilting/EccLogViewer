# ECC Memory Error Log Viewer

A desktop app for Windows and Linux for browsing RAM ECC errors (and other
machine-check / hardware errors) that the operating system has logged. It is
built with C++17 and Qt 6 Widgets.

## Download

From the [latest release](https://github.com/dvquilting/EccLogViewer/releases/latest):

- **Windows:** `EccLogViewer-Setup-<version>.exe`, a regular installer (64-bit Windows 10 or later).
- **Linux:** `EccLogViewer-<version>-x86_64.AppImage`, which runs on most x86-64
  distributions from 2022 onward (glibc 2.35+). Make it executable and run it:

  ```
  chmod +x EccLogViewer-*-x86_64.AppImage
  ./EccLogViewer-*-x86_64.AppImage
  ```

  If it complains about FUSE, install `libfuse2` (Ubuntu 24.04+: `libfuse2t64`), or run
  it with `--appimage-extract-and-run`.

## What it reads

**Windows:** `Microsoft-Windows-WHEA-Logger` events from the System event log
(memory errors are event IDs 46/47/48), or a saved `.evtx` file. It decodes the
CPER record in each event's `RawData`: the memory error section and the x86/x64
machine-check (MCA) section. On AMD Zen it decodes the Unified Memory Controller
(UMC) channel and chip select from `MCA_IPID` / `MCA_SYND`, so errors can be
attributed to a channel/DIMM even when Windows reports Module/Card as 0.

**Linux**, in order of preference:

1. **rasdaemon** (`/var/lib/rasdaemon/ras-mc_ctl.db`): memory-controller errors
   (`mc_event`) with DIMM labels, plus raw machine checks (`mce_record`, shown
   under "All hardware errors"). This is the best source because it keeps a
   permanent history. Install it with `sudo apt install rasdaemon` (or `dnf` /
   `pacman`), then run `sudo systemctl enable --now rasdaemon`.
2. **The kernel log**: `EDAC MCn: k CE|UE ... on <DIMM> (...)` lines from the
   systemd journal across all boots. Reading other users' kernel messages may need
   the `systemd-journal` or `adm` group, or root.
3. **EDAC counters** in `/sys/devices/system/edac/mc`: corrected and uncorrected
   counts per DIMM since boot, shown in the summary panel.

You can also open a saved rasdaemon `.db` file, or a kernel log saved as text
(`journalctl -k -o short-unix`, `dmesg -T`, or `/var/log/kern.log`).

If `/sys/devices/system/edac` doesn't exist, the kernel isn't reporting ECC
errors. Either the memory doesn't support ECC, ECC is disabled, or no EDAC
driver (e.g. `amd64_edac`, `ie31200_edac`, `skx_edac`) is loaded.

## Features

- Summary of errors per location (click a row to filter) and a stacked chart of
  errors per day or week (hover a bar for its count).
- Sortable event list and a details pane with all decoded registers and raw fields.
- Filters for memory-only vs. all hardware errors and for time range.
- Refreshes automatically when a new error is logged (Windows event subscription;
  on Linux it watches the rasdaemon database and polls every 2 minutes).
- CSV export, including a headless mode:

  ```
  EccLogViewer --csv out.csv [--all] [--file <saved log>]
  ```

## Building

**Windows:** install Qt 6 with the MinGW kit (default location
`C:\Qt\6.11.0\mingw_64`; set `QTDIR` otherwise), then:

- `build-windows.bat` builds the app and puts it, with the Qt DLLs, in `build\deploy`.
- `build-installer.bat` also builds the Inno Setup installer in `installer\Output`.

**Linux:** install Qt 6 and CMake:

- Debian/Ubuntu: `sudo apt install cmake ninja-build g++ qt6-base-dev libqt6sql6-sqlite`
- Fedora: `sudo dnf install cmake ninja-build gcc-c++ qt6-qtbase-devel`
- Arch: `sudo pacman -S cmake ninja qt6-base`

Then run:

```
./build-linux.sh
sudo cmake --install build-linux      # optional: installs the binary, desktop entry and icon
```

When changing the version number, update both `CMakeLists.txt` and
`installer/EccLogViewer.iss`.

**Releases:** publishing a GitHub release runs `.github/workflows/appimage.yml`,
which builds the Linux AppImage with Qt 6.8, smoke-tests it against
`tests/` sample data (including starting the GUI under Xvfb), and attaches it to
the release. The Windows installer is built locally with `build-installer.bat`
and uploaded by hand.

## Caveats

- The AMD chip-select decoding follows the Linux `amd64_edac` convention
  (`CS = MCA_SYND[2:0]`; CS0/CS1 = DIMM 0, CS2/CS3 = DIMM 1). Which physical slot is
  "DIMM 0" is motherboard-specific.
- For AMD UMC errors on Windows, the reported address is the UMC *normalized* DRAM
  address, not a system physical address.
