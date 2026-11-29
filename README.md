# ECC Memory Error Log Viewer

A small native Windows (Win32, C++17) GUI for browsing RAM ECC errors and other
WHEA hardware errors recorded in the Windows System event log.

## Features

- Reads `Microsoft-Windows-WHEA-Logger` events (memory errors are event IDs 46/47/48)
  from the live System log or from a saved `.evtx` file.
- Decodes the CPER record in each event's `RawData`: the memory error section and the
  x86/x64 machine-check (MCA) section.
- On AMD Zen systems, decodes the Unified Memory Controller (UMC) channel and chip
  select from `MCA_IPID` / `MCA_SYND`, so errors can be attributed to a channel/DIMM
  even when Windows reports Module/Card as 0.
- Summary of errors per location (click to filter), stacked per-day/per-week chart,
  sortable event list, and a details pane with all decoded registers and event data.
- Filters by memory-only vs. all WHEA errors and by time range.
- Refreshes automatically when a new hardware error is logged.
- CSV export, including a headless mode:

  ```
  EccLogViewer.exe --csv out.csv [--all] [--evtx file.evtx]
  ```

## Building

- **Visual Studio:** run `build.bat` (finds VS via `vswhere`).
- **MinGW-w64:** run `build-mingw.bat` with `g++` and `windres` on `PATH`.

No admin rights are needed to read the System log.

## Caveats

- The chip-select decoding follows the Linux `amd64_edac` convention
  (`CS = MCA_SYND[2:0]`; CS0/CS1 = DIMM 0, CS2/CS3 = DIMM 1). Which physical slot is
  "DIMM 0" is motherboard-specific.
- For AMD UMC errors the reported address is the UMC *normalized* DRAM address, not a
  system physical address.
