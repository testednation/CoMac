# CoMac — Cooperative macOS/Darwin Runtime for Windows

**Version:** `0.4.0` | **Architectures:** Windows x64 & x86 (32-bit) | **Language:** Pure C11 + MASM/GAS Assembly

| Real ObjC 2.0 `@implementation` + NIB (`MacStudio.app`) | Objective-C ARC Panel (`MacPanel.app`) | Unmodified Cocoa Calculator (`Calculator.app`) |
| :---: | :---: | :---: |
| ![Real Objective-C 2.0 @implementation + MainMenu.nib + drawRect: + NSTableView on CoMac 0.4.0](screenshots/macos-studio.png) | ![Objective-C ARC Control Panel running on CoMac](screenshots/macos-panel.png) | ![Unmodified macOS Cocoa Calculator running on CoMac](screenshots/macos-calculator.png) |
| *Clang ObjC 2.0 `@implementation`, `bplist00` `MainMenu.nib`, custom `drawRect:` (`NSBezierPath`), `NSImage`, live `NSTableView`* | *Clang ObjC ARC (`NSBox`, `NSSlider`, `NSProgressIndicator`, checkbox, typing)* | *Unmodified third-party C Cocoa `Calculator.app` (`7 * 6 = 42`)* |

**CoMac** is a clean-room, **coLinux-style** cooperative Darwin/XNU runtime for Windows that loads and executes native macOS Mach-O binaries (`x86_64`, `i386`, and Fat/Universal) and Objective-C 2.0 / Cocoa `.app` bundles directly on Windows with zero external runtime DLL dependencies.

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
|                                 |  - __objc_* Auto-Discovery    | |
|                                 |  - BSD (0x2000000) Syscalls   | |
|                                 |  - Mach (0x1000000) Traps     | |
|                                 |  - Darwin VFS -> cofs         | |
|                                 +---------------+---------------+ |
|                                                 |                 |
|                                 +---------------v---------------+ |
|                                 | Clean-Room Darwin Userland    | |
|                                 |  - dyld (250+ syms, FP/ObjC)  | |
|                                 |  - libSystem (pthreads/libm)  | |
|                                 |  - libobjc 2.0 (Meta + ARC)   | |
|                                 |  - bplist00 / NSNib / Archiver| |
|                                 |  - CoreFoundation, GCD, QC    | |
|                                 |  - CoreGraphics & AppKit      | |
|                                 +---------------+---------------+ |
|                                                 |                 |
|                                 +---------------v---------------+ |
|                                 | Native Mach-O CLI & .app Bins | |
|                                 +-------------------------------+ |
+-------------------------------------------------------------------+
```

### Key Components & Framework Coverage (250+ Exported Symbols)
- **Ring-0 Cooperative Driver (`driver/`)**: Pure C11 WDM driver (`comac.sys`) with Admin/SYSTEM-only `IoCreateDeviceSecure` ACL, refcounted VM lifetime, `IRP_MJ_CLEANUP` auto-teardown, executable Passage Page with position-independent MASM switchers (`passage_x64.asm`, `passage_x86.asm`) preserving `CR3`, `GDTR`, `IDTR`, `LSTAR`/`GS_BASE`/`SYSENTER` MSRs, `XMM6–XMM15`, and `MXCSR`.
- **Cooperative Guest Kernel (`kernel/coXNU`)**: Clean-room cooperative Darwin/XNU kernel supporting Fat32/Fat64 Universal binaries, standard Mach-O dynamic linking (`LC_DYLD_INFO(_ONLY)`, modern macOS 12+ `LC_DYLD_CHAINED_FIXUPS`, `LC_DYSYMTAB` indirect symbols, `LC_UNIXTHREAD`, `__mod_init_func`), automatic `__objc_*` section discovery, per-segment W^X `VirtualProtect`, XML & binary `bplist00` `.app` bundles, non-returning `_exit` + `atexit`, VEH raw `syscall`/`int 0x80` trapping, 144-byte Darwin `stat64`, CSPRNG `getentropy`, and `mmap`/`munmap`.
- **Clean-Room Darwin Frameworks (`runtime/`)**:
  - **`dyld` & ABI Bridge**: `dyld_stub_binder`, dynamic `_OBJC_CLASS_$_*` / `_OBJC_METACLASS_$_*` resolution, cached x64 System V ↔ Win64 trampolines (`XMM6–XMM15`-safe, stack `NSRect` + `XMM0..3` floating-point args & return bridging, and Win64 → SysV guest callouts including 3-arg IMPs and 32-byte `NSRect` `drawRect:` callouts).
  - **`libSystem.B.dylib`**: POSIX/VFS syscalls, `FILE*` stdio, `clock_gettime`/`localtime_r`/`strftime`, `opendir`/`readdir`, `setenv`, SysV-safe `qsort`/`bsearch`, full `libm` math, and native Win32-backed **pthreads** (`pthread_create`/`join`/`mutex`/`rwlock`/`cond`/`once`/TLS).
  - **`libobjc.A.dylib` (Objective-C 2.0)**: Automatic Mach-O metadata loader (`__objc_classlist`, `__objc_catlist`, `__objc_selrefs`, `__objc_classrefs`, `__objc_superrefs`, `__objc_empty_cache`) with Apple-ABI-exact instance layout (`isa` at offset 0, guest ivars at offset 8, hidden 32-byte pre-header for CoMac payloads/ARC) supporting real Clang `@implementation` classes, subclasses, ivars, categories, `[super ...]` (`objc_msgSendSuper2`), Clang `@"literal"` `CFConstantString`, and full **ARC** (`objc_storeStrong`, `objc_retainAutoreleasedReturnValue`, `objc_opt_new/class/self/respondsToSelector`, weak references).
  - **Binary Plist & NIB Loader (`nib_shim.c`)**: Clean-room `bplist00` decoder, `NSKeyedUnarchiver`, `NSNib`, and `[NSBundle loadNibNamed:owner:topLevelObjects:]` materializing real `NSWindowTemplate`, custom `NSView` subclasses, `NSTextField`, `NSButton` (`NSAction` target/action wiring), and `NSBox` hierarchies straight from `.nib` archives.
  - **`CoreFoundation.framework`**: Reference-counted `CFType`, `CFBoolean`, `CFString`, `CFNumber`, `CFData`, `CFArray`/`CFMutableArray`, `CFDictionary`/`CFMutableDictionary`, `CFURL`, `CFBundle`, `CFPreferences`, and `CFRunLoop`/`CFRunLoopTimer`.
  - **`Foundation.framework` & `libdispatch` (GCD)**: `NSString`/`NSMutableString` (`stringWithFormat:` with `%@`), `NSNumber`, `NSArray`/`NSMutableArray`, `NSDictionary`/`NSMutableDictionary`, `NSData`, `NSDate`, `NSUserDefaults`, `NSNotificationCenter`, `NSTimer`, `NSBundle`, `NSFileManager`, `NSLog`, plus GCD queues (`dispatch_get_main_queue`, `dispatch_get_global_queue`, `dispatch_sync_f`, `dispatch_async_f`, `dispatch_once_f`, `dispatch_after_f`, and `dispatch_semaphore`).
  - **`CoreGraphics` & `QuartzCore`**: Clean-room 8×8 bitmap font, alpha blending, rounded rects, lines, circles, `CGBitmapContext`, `CGColorSpace`, `CGImage`, `CGPath`, `CGRect` geometry, `CGDisplay`, plus `CACurrentMediaTime`, `CATransform3D`, and `CALayer`.
  - **`AppKit.framework`**: `NSApplication`, `NSApplicationMain`, `NSWindow`, `NSView` (including custom guest `- (void)drawRect:(NSRect)` and live `setNeedsDisplay:`), `NSGraphicsContext`, `NSBezierPath`, `NSImage` (offscreen `lockFocus`/`unlockFocus`) & `NSImageView`, `NSScrollView`, `NSTableView` & `NSTableColumn` (live Objective-C `dataSource`/`delegate` + selection), `NSOpenPanel` & `NSSavePanel` (dynamically loaded `comdlg32.dll` for zero extra PE imports), `NSBox`, `NSButton`, `NSTextField`, `NSProgressIndicator`, `NSSlider`, `NSColor`, `NSFont`, `NSScreen`, `NSAlert`, Win32 Clipboard-backed `NSPasteboard`, `NSMenu`, `NSMenuItem`, and `NSProcessInfo`.
- **Seamless Windows Host Integration (`host/`)**:
  - **Dual-mode backend**: Connects to `\\.\CoMacMonitor` (`comac.sys`) when loaded (`CREATE_VM` + `MAP_PASSAGE`), or runs in user-mode `--sim` harness with zero Ring-0 risk.
  - **`cofs`**: UTF-16 Win32 host filesystem mapping `/tmp`, `/Users`, `/c/...`, `/dev/null`, `/dev/zero`, `/dev/urandom`, real `FILETIME` timestamps, POSIX `O_APPEND`, and Darwin `errno` mapping.
  - **`cowin` + `coinput`**: Per-Monitor-V2 DPI-aware UTF-16 Win32 `HWND`s per macOS window, dirty-rect presentation, resize/title support, full mouse/wheel/keyboard/Unicode events, scripted `--click X,Y` & `--type TEXT` UI automation, and built-in zero-dependency lossless PNG `--screenshot`.

---

## Installation

### Option 1: Windows Installer (Recommended)
Download and run **`CoMac-0.4.0-Setup.exe`** from the [GitHub Releases](https://github.com/testednation/CoMac/releases) page. It installs the native x64 or x86 binary, adds `comac` to `PATH` (and cleans it up on uninstall), and includes the sample Mach-O CLI & `CoMacDemo.app` fixtures.

### Option 2: Portable ZIP
Extract **`CoMac-0.4.0-win-x64-portable.zip`** or **`CoMac-0.4.0-win-x86-portable.zip`** anywhere and run `comac.exe` (both include `mk_macho.exe`).

### Option 3: Build from Source

**Windows (MSVC / VS Build Tools + Inno Setup):**
```powershell
# Build x64 & x86 binaries + assemble Ring-0 passage switchers
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Arch both

# Run automated x64 & x86 Mach-O CLI, Chained Fixups, ObjC 2.0, NIB/bplist00, Cocoa AppKit & negative tests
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

# Run all 10 built-in subsystem self-tests (coXNU, Mach, cofs, ObjC 2.0, CG, AppKit, CF, Foundation/GCD, pthreads/libm, NIB/bplist00/NSImage)
comac --sim selftest

# Inspect Mach-O / Fat headers, segments, dylibs, and dynamic fixups (like otool -l/-L)
comac inspect .\fixtures\CoMacDemo.app

# Run native x86_64, i386, Chained Fixups, or Universal Mach-O CLI executables
comac --sim run .\fixtures\hello_cli_universal
comac --sim run .\fixtures\hello_chained_x64

# Launch a macOS GUI .app bundle (opens a native Win32 window; press ESC or close to exit)
comac --sim run .\fixtures\CoMacDemo.app

# Render headless, replay UI clicks & keyboard input, and capture a lossless PNG screenshot
comac --sim --headless --click 340,118 --click 100,276 --type "Hello!" --screenshot app.png run .\MyCocoaApp.app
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
