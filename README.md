# CoMac — Cooperative macOS/Darwin Runtime for Windows

**Version:** `0.7.0` | **Architectures:** Windows x64 & x86 (32-bit) | **Language:** Pure C11 + MASM/GAS Assembly

| SwiftUI + Combine + Custom MSL→DXBC (`MacSwiftFX.app`) | Swift 5 + AVFoundation + D3D11 Metal (`MacStudioPro.app`) | Multi-Dylib C++ / Blocks / Metal / OpenGL (`MacProCut.app`) |
| :---: | :---: | :---: |
| ![SwiftUI NSHostingView + Combine + Keychain DPAPI + Custom Apple MSL->DXBC shader on CoMac 0.7.0](screenshots/macos-swiftfx.png) | ![Swift 5 ABI + AVFoundation PCM WAV + Direct3D 11 Metal MSL->HLSL on CoMac](screenshots/macos-studiopro.png) | ![Multi-dylib Objective-C++ + Blocks + TrueType + PNG + Metal + OpenGL on CoMac](screenshots/macos-procut.png) |
| *`NSHostingView` + `CombineSubject`, `NSURLSession` JSON, DPAPI Keychain, custom Apple MSL `holo_plasma` compiled live to D3D11 DXBC* | *Swift 5.10 ABI (`ARC`/weak/String), `AVPlayerView` (44.1kHz WAV + SMPTE HUD), `MTKView` (MSL→HLSL→Direct3D 11 FL 11.0)* | *`@rpath/ProEngine.framework` (C++ / GCD Blocks), TrueType, ImageIO PNG, `MTKView` Metal & `NSOpenGLView`* |

**CoMac** is a clean-room, **coLinux-style** cooperative Darwin/XNU runtime for Windows that loads and executes native macOS Mach-O binaries (`x86_64`, `i386`, Fat/Universal, and multi-framework `.dylib` / `.app` bundles) directly on Windows with zero external runtime DLL dependencies.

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
|               comac_hal_t       |  - Recursive @rpath / dylib   | |
|                                 |  - Export Trie + Chained Fix  | |
|                                 |  - __objc_* Auto-Discovery    | |
|                                 |  - BSD/Mach Syscalls + VFS    | |
|                                 +---------------+---------------+ |
|                                                 |                 |
|                                 +---------------v---------------+ |
|                                 | Clean-Room Darwin Userland    | |
|                                 |  - dyld (850+ syms, dlopen)   | |
|                                 |  - Swift 5 / SwiftUI / Combine| |
|                                 |  - NSURLSession/JSON/Keychain | |
|                                 |  - AVFoundation/AVAssetReader | |
|                                 |  - CoreText (UTF-16) / PNG    | |
|                                 |  - Metal (Custom MSL->DXBC)   | |
|                                 +---------------+---------------+ |
|                                                 |                 |
|                                 +---------------v---------------+ |
|                                 | Native Mach-O CLI & .app Bins | |
|                                 +-------------------------------+ |
+-------------------------------------------------------------------+
```

### Key Components & Framework Coverage (850+ Exported Symbols)
- **Ring-0 Cooperative Driver (`driver/`)**: Pure C11 WDM driver (`comac.sys`) with Admin/SYSTEM-only `IoCreateDeviceSecure` ACL, refcounted VM lifetime, `IRP_MJ_CLEANUP` auto-teardown, executable Passage Page with position-independent MASM switchers (`passage_x64.asm`, `passage_x86.asm`) preserving `CR3`, `GDTR`, `IDTR`, `LSTAR`/`GS_BASE`/`SYSENTER` MSRs, `XMM6–XMM15`, and `MXCSR`.
- **Cooperative Guest Kernel (`kernel/coXNU`)**: Clean-room cooperative Darwin/XNU kernel supporting Fat32/Fat64 Universal binaries, recursive **multi-dylib / `.framework` loading** (`LC_LOAD_DYLIB`, `LC_REEXPORT_DYLIB`, `LC_RPATH`, `@rpath`/`@executable_path`/`@loader_path`, `LC_DYLD_EXPORTS_TRIE`, `dlopen`/`dlsym`/`dlerror`), `LC_DYLD_INFO(_ONLY)`, `LC_DYLD_CHAINED_FIXUPS`, `LC_DYSYMTAB`, `LC_UNIXTHREAD`, bottom-up `__mod_init_func`, automatic `__objc_*` section discovery, per-segment W^X `VirtualProtect`, XML & binary `bplist00` `.app` bundles, `comac audit` recursive binary/symbol coverage analyzer, VEH raw `syscall`/`int 0x80` trapping, 144-byte Darwin `stat64`, CSPRNG `getentropy`, and `mmap`/`munmap`.
- **Clean-Room Darwin Frameworks (`runtime/`)**:
  - **`dyld` & ABI Bridge**: `dyld_stub_binder`, dynamic `_OBJC_CLASS_$_*` / `_OBJC_METACLASS_$_*` resolution across built-in shims & guest `.framework`s, cached x64 System V ↔ Win64 trampolines (`XMM6–XMM15`-safe, stack `NSRect`, 24-byte `CMTime` struct-passing trampolines, 8-arg mixed `snprintf`, floating-point args/returns, and `drawRect:` callouts).
  - **`libSystem.B.dylib`**: POSIX/VFS syscalls, `FILE*` stdio, `clock_gettime`/`localtime_r`/`strftime`, `opendir`/`readdir`, `setenv`, SysV-safe `qsort`/`bsearch`, full `libm` math, native Win32-backed **pthreads**, and real `dlopen`/`dlsym`/`dlerror`.
  - **`libobjc.A.dylib` (Objective-C 2.0)**: Automatic Mach-O metadata loader (`__objc_classlist`, `__objc_catlist`, `__objc_selrefs`, `__objc_classrefs`, `__objc_superrefs`, `__objc_empty_cache`) with Apple-ABI-exact instance layout (`isa` at offset 0, guest ivars at offset 8) supporting real Clang `@implementation` classes across executables & bundled frameworks, categories, `[super ...]` (`objc_msgSendSuper2`), Clang `@"literal"` `CFConstantString`, `@synchronized`, and full **ARC**.
  - **Swift 5 ABI, SwiftUI & Combine (`swift_shim.c`, `swiftui_shim.c`)**: 290+ explicit Swift 5, SwiftUI, Combine, and Swift Foundation symbols — HeapObject atomic ARC, auto-zeroing weak reference side-table, boxes, errors, `swift_once`, Type Metadata & VWTs, Swift Concurrency, inline small-string/`NSString` bridging, Swift `AppKit.NSApplicationMain`, declarative **`NSHostingView` / `NSHostingController`** (`VStack`, `HStack`, `Card`, `Text`, `Badge`, `ProgressView`, `Divider`, clickable `Button`), and reactive **`CombineSubject` / `AnyCancellable`**.
  - **Networking, Security/Keychain, JSON & Desktop Services (`network_security_shim.c`)**: `NSURLSession` / `NSURLRequest` / `NSHTTPURLResponse` (dynamic `winhttp.dll` HTTP/HTTPS + deterministic `data:`/`file:` URLs), clean-room recursive-descent **`NSJSONSerialization`** parser & serializer, **`Security.framework` Keychain** (`SecItemAdd`/`CopyMatching`/`Update`/`Delete` backed by dynamic `crypt32.dll` DPAPI + `SecRandomCopyBytes`), Accessibility (`AXUIElement*`, `AXObserver*`, `AXValue*`), `CGEvent*`, and complete `CGRect*` geometry.
  - **Objective-C Blocks, Block-GCD & C++ ABI (`cxx_shim.c`)**: Apple Blocks ABI (`_NSConcreteStackBlock`/`GlobalBlock`/`MallocBlock`, `_Block_copy`/`_Block_release`, `_Block_object_assign`/`dispose` with `__block` byref), block-based GCD (`dispatch_async`, `dispatch_sync`, `dispatch_once`, `dispatch_after`, `dispatch_apply`, `dispatch_group_*`, `NSOperationQueue`), and core Itanium C++ / `libc++` / `libc++abi` symbols (`operator new`/`delete`, `__cxa_guard_acquire`/`release`, `__cxa_atexit`, RTTI `type_info` vtables, `std::__1::mutex`, `steady_clock::now`).
  - **AVFoundation, CoreMedia, CoreVideo & CoreAudio (`avfoundation_shim.c`)**: `CMTime` / `CMSampleBuffer` / `CMFormatDescription`, `CVPixelBuffer` ARGB32/BGRA32 pixel surfaces, clean-room pure-C RIFF/WAVE PCM (8/16-bit) decoder, dynamic `winmm.dll` audio output & `mfplat.dll`/`mfreadwrite.dll` Media Foundation probes (zero extra PE imports), `AudioQueue`/`AudioUnit`, `AVAssetReader` / `AVAssetReaderTrackOutput`, `AVAsset`/`AVURLAsset`/`AVPlayerItem`/`AVPlayer`/`AVPlayerLayer`/`AVPlayerView` (SMPTE color bars + live WAV waveform + timecode HUD), `AVAudioPlayer`, and `AVAudioEngine`.
  - **Direct3D 11 GPU Backend & Live Custom MSL→HLSL→DXBC Compiler (`d3d11_metal_shim.c`, `media_gpu_shim.c`)**: Clean-room Apple Metal Shading Language (`MSL`) → HLSL SM 4.0/5.0 transpiler (`[[position]]`→`SV_Position`, `[[color(0)]]`→`SV_Target`, `in`→`msl_in`, `half`→`float`, `mix`→`lerp`, `fract`→`frac`) that compiles guest MSL shaders per-PSO via dynamic `d3dcompiler_47.dll` into real `ID3D11VertexShader`/`ID3D11PixelShader` DXBC bytecode executed on `d3d11.dll` Hardware/WARP GPU with staging readback (zero extra PE imports, transparent software fallback), plus `NSOpenGLView` & `gl*`.
  - **Typography (`CoreText`) & Image Decoding (`ImageIO`) (`media_gpu_shim.c`)**: UTF-16 Unicode anti-aliased Win32 GDI **TrueType** font rendering (`TextOutW`, `CTFont`/`CTLine` APIs) and clean-room pure-C RFC 1950/1951 **PNG (DEFLATE + all 5 filters) & BMP** decoder (`CGImageSource*`, `[NSImage initWithContentsOfFile:]`, `[NSImage initWithData:]`).
  - **Binary Plist & NIB Loader (`nib_shim.c`)**: Clean-room `bplist00` decoder, `NSKeyedUnarchiver`, `NSNib`, and `[NSBundle loadNibNamed:owner:topLevelObjects:]`.
  - **`CoreFoundation`, `Foundation`, `CoreGraphics`, `QuartzCore`, `AppKit`**: `CF*` types/RunLoop/Preferences, `NSString`/`NSURL`/`NSArray`/`NSDictionary`/`NSData`/`NSUserDefaults`/`NSTimer`/`NSBundle`, `CGBitmapContext`/`CGImage`/`CGPath`, `CALayer`/`CATransform3D`, `NSApplication`/`NSWindow`/`NSView` (`drawRect:`, `setNeedsDisplay:`), `NSGraphicsContext`, `NSBezierPath`, `NSImageView`, `NSScrollView`, `NSTableView`/`NSTableColumn`, `NSOpenPanel`/`NSSavePanel` (dynamic `comdlg32.dll`), `NSBox`, `NSButton`, `NSTextField`, `NSProgressIndicator`, `NSSlider`, `NSPasteboard`, `NSAlert`.
- **Seamless Windows Host Integration (`host/`)**:
  - **Dual-mode backend**: Connects to `\\.\CoMacMonitor` (`comac.sys`) when loaded (`CREATE_VM` + `MAP_PASSAGE`), or runs in user-mode `--sim` harness with zero Ring-0 risk.
  - **`cofs`**: UTF-16 Win32 host filesystem mapping `/tmp`, `/Users`, `/c/...`, `/dev/null`, `/dev/zero`, `/dev/urandom`, real `FILETIME` timestamps, POSIX `O_APPEND`, and Darwin `errno` mapping.
  - **`cowin` + `coinput`**: Per-Monitor-V2 DPI-aware UTF-16 Win32 `HWND`s per macOS window, dirty-rect presentation, resize/title support, full mouse/wheel/keyboard/Unicode events, scripted `--click X,Y` & `--type TEXT` UI automation, and built-in zero-dependency lossless PNG `--screenshot`.

---

## Installation

### Option 1: Windows Installer (Recommended)
Download and run **`CoMac-0.7.0-Setup.exe`** from the [GitHub Releases](https://github.com/testednation/CoMac/releases) page. It installs the native x64 or x86 binary, adds `comac` to `PATH` (and cleans it up on uninstall), and includes the sample Mach-O CLI & `CoMacDemo.app` fixtures.

### Option 2: Portable ZIP
Extract **`CoMac-0.7.0-win-x64-portable.zip`** or **`CoMac-0.7.0-win-x86-portable.zip`** anywhere and run `comac.exe` (both include `mk_macho.exe`).

### Option 3: Build from Source

**Windows (MSVC / VS Build Tools + Inno Setup):**
```powershell
# Build x64 & x86 binaries + assemble Ring-0 passage switchers
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Arch both

# Run automated x64 & x86 Mach-O CLI, Chained Fixups, ObjC 2.0, Swift 5, SwiftUI, NSURLSession, Keychain, Custom MSL->DXBC & audit tests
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

# Run all 13 built-in subsystem self-tests (coXNU, Mach, cofs, ObjC 2.0, CG/TrueType, AppKit, CF, Foundation/GCD, pthreads/libm, NIB, C++/PNG/Metal, Swift 5/AVFoundation, NSURLSession/JSON/Keychain/Custom MSL->DXBC/AVAssetReader)
comac --sim selftest

# Inspect Mach-O / Fat headers, segments, LC_RPATH, dylibs, and fixups (like otool -l/-L)
comac inspect .\fixtures\CoMacDemo.app

# Recursively audit any real macOS binary or .app bundle for frameworks, ObjC classes & missing symbols
comac --sim audit .\MyMacApp.app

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
