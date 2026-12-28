# CoMac — Cooperative macOS/Darwin Runtime for Windows

**Version:** `0.2.1` | **Architectures:** Windows x64 & x86 (32-bit) | **Language:** Pure C11 + MASM/GAS Assembly

| Real macOS Cocoa Calculator (`Calculator.app`) | Chained-Fixups Cocoa App (`MacCounter.app`) | Fat Universal Fixture (`CoMacDemo.app`) |
| :---: | :---: | :---: |
| ![Unmodified macOS Cocoa Calculator running on CoMac](screenshots/macos-calculator.png) | ![Chained Fixups Cocoa Counter running on CoMac](screenshots/macos-counter.png) | ![CoMacDemo.app running on CoMac](screenshots/comac-demo.png) |
| *Unmodified third-party C Cocoa `Calculator.app` (`7 * 6 = 42`)* | *Modern `LC_DYLD_CHAINED_FIXUPS` Cocoa `MacCounter.app` (`+10`×2, `+1`×3)* | *Fat Universal x86_64 + i386 `CoMacDemo.app`* |

**CoMac** is a clean-room, **coLinux-style** cooperative Darwin/XNU runtime for Windows that loads and executes native macOS Mach-O binaries (`x86_64`, `i386`, and Fat/Universal) and Cocoa `.app` bundles directly on Windows with zero external runtime DLL dependencies.

---

## Architecture

```
+-------------------------------------------------------------------+
|                     Windows Host (x64 / x86)                      |
|  +------------------------+     +------------------------------+  |
|  |  comac.exe (Host CLI)  |     |  comac.sys (Ring-0 WDM)      |  |
|  |  - Dual-mode backend   |<--->|  - Admin-only SDDL ACL       |  |
|  |    (Ring-0 or --sim)   |IOCTL|  - Refcounted VM lifecycle   |  |
|  |  - VEH syscall trapper |     |  - In-page PIC Passage ASM   |  |
|  |  - cofs (UTF-16 Win32) |     +--------------+---------------+  |
|  |  - cowin (DPI HWND+PNG)|                    | Passage Page     |
|  |  - coinput (Event Ring)|                    v                  |
|  +-----------+------------+     +-------------------------------+ |
|              |                  |   coXNU Cooperative Kernel    | |
|              +----------------->|  - Mach-O 64/32 & Fat 32/64   | |
|               comac_hal_t       |  - LC_DYLD_INFO & Chained Fix | |
|                                 |  - BSD (0x2000000) Syscalls   | |
|                                 |  - Mach (0x1000000) Traps     | |
|                                 |  - Darwin VFS -> cofs         | |
|                                 +---------------+---------------+ |
|                                                 |                 |
|                                 +---------------v---------------+ |
|                                 | Clean-Room Darwin Userland    | |
|                                 |  - dyld + SysV<->Win64 Thunks | |
|                                 |  - libSystem (80+ exports)    | |
|                                 |  - libobjc (ClassPair + IMPs) | |
|                                 |  - CoreGraphics (8x8 Font)    | |
|                                 |  - AppKit (NSWindow/Button..) | |
|                                 +---------------+---------------+ |
|                                                 |                 |
|                                 +---------------v---------------+ |
|                                 | Native Mach-O CLI & .app Bins | |
|                                 +-------------------------------+ |
+-------------------------------------------------------------------+
```

### Key Components
- **Ring-0 Cooperative Driver (`driver/`)**: Pure C11 WDM driver (`comac.sys`) with Admin/SYSTEM-only `IoCreateDeviceSecure` ACL, refcounted VM lifetime, `IRP_MJ_CLEANUP` auto-teardown, executable Passage Page with position-independent MASM switchers (`passage_x64.asm`, `passage_x86.asm`) preserving `CR3`, `GDTR`, `IDTR`, `LSTAR`/`GS_BASE`/`SYSENTER` MSRs, `XMM6–XMM15`, and `MXCSR`.
- **Cooperative Guest Kernel (`kernel/coXNU`)**: Clean-room cooperative Darwin/XNU kernel supporting Fat32/Fat64 Universal binaries, standard Mach-O dynamic linking (`LC_DYLD_INFO(_ONLY)`, modern macOS 12+ `LC_DYLD_CHAINED_FIXUPS`, `LC_DYSYMTAB` indirect symbols, `LC_UNIXTHREAD`, `__mod_init_func`), per-segment W^X `VirtualProtect`, XML & binary `bplist00` `.app` bundles, non-returning `_exit` + `atexit`, VEH raw `syscall`/`int 0x80` trapping, 144-byte Darwin `stat64`, CSPRNG `getentropy`, and `mmap`/`munmap`.
- **Clean-Room Darwin Runtime (`runtime/`)**: `dyld` symbol binder (`dyld_stub_binder` + cached System V AMD64 ↔ Win64 trampolines with `XMM6–XMM15` preservation, stack `NSRect` bridging, and Win64 → SysV guest ObjC IMP callouts), 80+ `libSystem.B.dylib` exports, `libobjc.A.dylib` (interned selectors, `objc_allocateClassPair`/`class_addMethod`/`objc_registerClassPair`, superclass dispatch, `NSObject`, `NSString`, ARC), `CoreGraphics` (clean-room 8×8 bitmap font, alpha blending, rounded rects, circles), and Cocoa `AppKit` (`NSApplication`, `NSWindow`, `NSView`, `NSButton`, `NSTextField`, `NSMenu`, `NSMenuItem`, `NSProcessInfo`).
- **Seamless Windows Host Integration (`host/`)**:
  - **Dual-mode backend**: Connects to `\\.\CoMacMonitor` (`comac.sys`) when loaded (`CREATE_VM` + `MAP_PASSAGE`), or runs in user-mode `--sim` harness with zero Ring-0 risk.
  - **`cofs`**: UTF-16 Win32 host filesystem mapping `/tmp`, `/Users`, `/c/...`, `/dev/null`, `/dev/zero`, `/dev/urandom`, real `FILETIME` timestamps, POSIX `O_APPEND`, and Darwin `errno` mapping.
  - **`cowin` + `coinput`**: Per-Monitor-V2 DPI-aware UTF-16 Win32 `HWND`s per macOS window, dirty-rect presentation, resize/title support, full mouse/wheel/keyboard/Unicode events, scripted `--click X,Y` UI automation, and built-in zero-dependency lossless PNG `--screenshot`.

---

## Installation

### Option 1: Windows Installer (Recommended)
Download and run **`CoMac-0.2.1-Setup.exe`** from the [GitHub Releases](https://github.com/testednation/CoMac/releases) page. It installs the native x64 or x86 binary, adds `comac` to `PATH` (and cleans it up on uninstall), and includes the sample Mach-O CLI & `CoMacDemo.app` fixtures.

### Option 2: Portable ZIP
Extract **`CoMac-0.2.1-win-x64-portable.zip`** or **`CoMac-0.2.1-win-x86-portable.zip`** anywhere and run `comac.exe` (both include `mk_macho.exe`).

### Option 3: Build from Source

**Windows (MSVC / VS Build Tools + Inno Setup):**
```powershell
# Build x64 & x86 binaries + assemble Ring-0 passage switchers
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Arch both

# Run automated x64 & x86 Mach-O CLI, Chained Fixups, Cocoa AppKit, GUI, Screenshot & negative tests
powershell -ExecutionPolicy Bypass -File .\tests\run_tests.ps1

# Package Inno Setup installer + portable ZIPs + SHA256SUMS.txt
powershell -ExecutionPolicy Bypass -File .\package-release.ps1
```

**Linux / MSYS2 Cross-Compile (MinGW-w64):**
```bash
make all   # builds zero-extra-dep build/x64/comac.exe, build/x86/comac.exe & mk_macho.exe
```

---

## Usage

```powershell
# Check version, host architecture, cooperative ABI, and driver status
comac --version
comac info

# Run built-in coXNU, Mach IPC, CSPRNG, mmap, UTF-16 cofs, ObjC, cowin, and Cocoa AppKit self-tests
comac --sim selftest

# Inspect Mach-O / Fat headers, segments, dylibs, and dynamic fixups (like otool -l/-L)
comac inspect .\fixtures\CoMacDemo.app

# Run native x86_64, i386, Chained Fixups, or Universal Mach-O CLI executables
comac --sim run .\fixtures\hello_cli_universal
comac --sim run .\fixtures\hello_chained_x64

# Launch a macOS GUI .app bundle (opens a native Win32 window; press ESC or close to exit)
comac --sim run .\fixtures\CoMacDemo.app

# Render headless, replay UI clicks, and capture a lossless PNG screenshot
comac --sim --headless --click 45,380 --screenshot app.png run .\MyCocoaApp.app
```

---

## Ring-0 Driver (`comac.sys`) Setup
> **Note:** Loading a test-signed Ring-0 cooperative driver requires **Test Signing Mode** (`bcdedit /set testsigning on`) and disabling Secure Boot / HVCI. A test VM is strongly recommended during Ring-0 driver development.

```powershell
# 1. Install Windows Driver Kit (WDK)
winget install Microsoft.WindowsWDK.10.0.26100

# 2. Build comac.sys for x64 & x86
powershell -ExecutionPolicy Bypass -File .\driver\build-driver.ps1 -Arch both

# 3. Test-sign and start CoMacMonitor service (Administrator PowerShell)
powershell -ExecutionPolicy Bypass -File .\scripts\install-driver.ps1 -Arch x64
```

---

## Repository Layout
```
CoMac/
  include/           Shared C11 ABI headers (passage page, HAL, Mach-O, syscalls, devices)
  driver/            Windows Ring-0 WDM driver (comac.sys) + x64/x86 PIC MASM passage switchers
  kernel/            coXNU cooperative Darwin/XNU kernel (Mach-O/Chained Fixups, syscalls, VFS)
  runtime/           Clean-room Darwin userland (dyld, SysV thunks, libSystem, ObjC, CG, AppKit)
  host/              comac.exe CLI, dual-mode backend, VEH trapper, UTF-16 cofs, cowin/coinput
  tools/             mk_macho.c (generates LC_DYLD_INFO, Chained Fixups, Fat & .app fixtures)
  installer/         Inno Setup unified installer script (CoMac.iss)
  scripts/           Test-signing & Ring-0 driver installation scripts
  tests/             Automated x64 & x86 end-to-end test suite
  screenshots/       Verified rendered GUI screenshots
  .github/workflows/ Automated Windows MSVC build, PE audit, test & GitHub Release CI
```
