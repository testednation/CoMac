# CoMac — Cooperative macOS/Darwin Runtime for Windows

**Version:** `1.1.0` | **Architectures:** Windows x64 & x86 (32-bit) + Apple Silicon ARM64 (NEON/LSE/FMA) Guest Engine | **Language:** Pure C11 + MASM/GAS Assembly

| Apple Silicon Menu-Bar & ARM64 Profiler (`MacMenuBarStudio.app`) | Native Apple Silicon ARM64 GUI (`MacArm64Studio.app`) | Extended Cocoa Desktop (`MacCocoaDesk.app`) |
| :---: | :---: | :---: |
| ![100% Apple Silicon arm64 Mach-O .app with NSStatusBar pills, NSApplicationMain auto-delegate, -O3 NEON/LSE/FMA telemetry, and custom ARM64 drawRect: chart on CoMac 1.1.0](screenshots/macos-menubar-v11.png) | ![100% Apple Silicon arm64 Mach-O GUI .app running live with interactive NSTabView/NSOutlineView and custom ARM64 NSView drawRect: on CoMac](screenshots/macos-arm64-gui.png) | ![NSOutlineView + NSTabView + WKWebView + NSTask + SQLite3 on CoMac](screenshots/macos-cocoadesk.png) |
| *100% Apple Silicon (`arm64`) `.app`: `NSStatusBar` titlebar pills (`ARM64`, `CoMac 1.1`), `NSApplicationMain` auto-delegate, `-O3` NEON/LSE/FMA + custom `-drawRect:` chart* | *100% Apple Silicon (`arm64`) GUI `.app` executing live: interactive tab & sidebar clicks + custom AArch64 `NSView::drawRect:` bar chart + SQLite3* | *`NSOutlineView` sidebar + `NSTabView` pill tabs + `WKWebView` + live `NSTask` (`/usr/bin/uname -a`) + SQLite3 + Metal* |

**CoMac** is a clean-room, **coLinux-style** cooperative Darwin/XNU runtime for Windows that loads and executes native macOS Mach-O CLI & GUI `.app` binaries — including **Intel (`x86_64` / `i386`)**, **Apple Silicon (`arm64` / `arm64e`)**, Fat/Universal, and multi-framework `.dylib` / `.app` bundles — directly on Windows with zero external runtime DLL dependencies.

---

## Architecture

```
+-------------------------------------------------------------------+
|                     Windows Host (x64 / x86)                      |
|  +------------------------+     +------------------------------+  |
|  |  comac.exe (Host CLI)  |     |  comac.sys (Ring-0 WDM)      |  |
|  |  - Dual-mode backend   |<--->|  - Admin-only SDDL ACL       |  |
|  |    (Ring-0 or --sim)   |IOCTL|  - Refcounted VM lifecycle   |  |
|  |  - --trace profiler    |     |  - In-page PIC Passage ASM   |  |
|  |  - VEH syscall trapper |     +--------------+---------------+  |
|  |  - cofs (UTF-16 Win32) |                    | Passage Page     |
|  |  - cowin (DXGI+GDI+PNG)|                    v                  |
|  |  - coinput (Event Ring)|     +-------------------------------+ |
|  +-----------+------------+     |   coXNU Cooperative Kernel    | |
|              |                  |  - Mach-O 64/32 & Fat 32/64   | |
|              +----------------->|  - ARM64 CPU (NEON/LSE/FMA)   | |
|               comac_hal_t       |  - Recursive @rpath / dylib   | |
|                                 |  - Export Trie + MULTI Fixups | |
|                                 |  - 2048-Class __objc_* Loader | |
|                                 |  - BSD/Mach Syscalls + VFS    | |
|                                 +---------------+---------------+ |
|                                                 |                 |
|                                 +---------------v---------------+ |
|                                 | Clean-Room Darwin Userland    | |
|                                 |  - dyld (1,850+ syms, 4096 tr)| |
|                                 |  - Swift 5/SwiftUI/Stdlib/VWT | |
|                                 |  - NSStatusBar + Cocoa/NSTask | |
|                                 |  - SQLite3 / CoreData / WebKit| |
|                                 |  - MF SourceReader + WinMM PCM| |
|                                 |  - Metal D3D11 CS5.0 + DXGI SC| |
|                                 +---------------+---------------+ |
|                                                 |                 |
|                                 +---------------v---------------+ |
|                                 | Native x86/x64/arm64 .app/CLI | |
|                                 +-------------------------------+ |
+-------------------------------------------------------------------+
```

### Key Components & Framework Coverage (1,850+ Explicit Exported Symbols)
- **Ring-0 Cooperative Driver (`driver/`)**: Pure C11 WDM driver (`comac.sys`) with Admin/SYSTEM-only `IoCreateDeviceSecure` ACL, refcounted VM lifetime, `IRP_MJ_CLEANUP` auto-teardown, executable Passage Page with position-independent MASM switchers (`passage_x64.asm`, `passage_x86.asm`) preserving `CR3`, `GDTR`, `IDTR`, `LSTAR`/`GS_BASE`/`SYSENTER` MSRs, `XMM6–XMM15`, and `MXCSR`.
- **Cooperative Guest Kernel & Apple Silicon ARM64 Engine (`kernel/coXNU`, `kernel/coxnu_arm64.c`)**:
  - **Apple Silicon (`arm64` / `arm64e`) Mach-O CLI & GUI Execution Engine**: Clean-room portable C11 AArch64 user-mode CPU interpreter (`X0–X30`/`SP`/`PC`/`NZCV` + `V0–V31` scalar FP & 128-bit NEON SIMD) covering **ARMv8.1 LSE atomics** (`LDADD`/`LDCLR`/`LDEOR`/`LDSET`/`LDSMAX`/`LDSMIN`/`LDUMAX`/`LDUMIN`/`SWP`/`CAS`), **scalar FMA** (`FMADD`/`FMSUB`/`FNMADD`/`FNMSUB`), **Clang `-O3` auto-vectorized NEON** (`MOVI`/`FMOV` all `cmode` widths, `DUP`, `INS`, `UMOV`/`SMOV`, integer/float 3-same `ADD`/`SUB`/`MUL`/`MLA`/`MLS`/`FADD`/`FSUB`/`FMUL`/`FMLA`, `ADDV`/`ADDP`, bitwise), `FCCMP`/`FCCMPE`, register-offset `LDR`/`STR`, `arm64e` PAC/BTI hints, dyld sentinel import bridge (`dyld_resolve_raw_symbol`, `_objc_msgSend$<sel>` stubs), **re-entrant ARM64 Objective-C 2.0 IMP callbacks (`coxnu_arm64_call_fn`) with Apple ARM64 HFA `CGRect`/`NSRect` (`d0..d3`) marshaling**, stack-passed variadic `printf`/`snprintf` ABI, Darwin `SVC #0x80` syscall bridge, and live instruction/throughput profiling (`--trace`).
  - **High-Capacity Universal Mach-O Loader & Auditor**: Supports Fat32/Fat64 Universal binaries, `LC_DYLD_CHAINED_FIXUPS` (including `DYLD_CHAINED_PTR_ARM64E*` and `DYLD_CHAINED_PTR_START_MULTI` overflow chains, up to 16,384 chained imports per image), `LC_DYLD_INFO(_ONLY)`, `LC_DYSYMTAB`, `LC_UNIXTHREAD`, `LC_BUILD_VERSION`, `LC_CODE_SIGNATURE`, recursive multi-dylib / `.framework` loading (`@rpath`/`@executable_path`/`@loader_path`, `LC_DYLD_EXPORTS_TRIE`, `dlopen`/`dlsym`/`dlerror`), bottom-up `__mod_init_func`, automatic `__objc_*` discovery (**2,048 ObjC classes / 16,384 methods / 8,192 selectors / 4,096 dyld trampolines** — verified loading **all 300/300 ObjC classes** & **1,571/1,571 (100.0%) explicit symbols** on real-world Universal `Rectangle.app` + `Sparkle.framework` in ~65 ms!), per-segment W^X `VirtualProtect`, XML & binary `bplist00` `.app` bundles, VEH raw `syscall`/`int 0x80` trapping, 144-byte Darwin `stat64`, CSPRNG `getentropy`, and `mmap`/`munmap`.
- **Clean-Room Darwin Frameworks (`runtime/`)**:
  - **`dyld` & ABI Bridge**: `dyld_stub_binder`, dynamic `_OBJC_CLASS_$_*` / `_OBJC_METACLASS_$_*` / `_objc_msgSend$<sel>` resolution across built-in shims & guest `.framework`s, cached x64 System V ↔ Win64 trampolines (4,096 slots, `XMM6–XMM15`-safe, stack `NSRect`, 24-byte `CMTime` struct-passing trampolines, 8-arg mixed `snprintf`, floating-point args/returns, `drawRect:` callouts) plus raw C symbol resolution for ARM64 guest execution.
  - **`libSystem.B.dylib`**: POSIX/VFS syscalls, `FILE*` stdio, `clock_gettime`/`localtime_r`/`strftime`, `opendir`/`readdir`, `setenv`, `bzero`/`___bzero`, `exp2`/`hypot`/`___sincos_stret`/`___fpclassifyd`, `mkdtemp`/`rewind`/`statfs$INODE64`/`malloc_size`, `os_log_*`, `dispatch_source_*`, SysV-safe `qsort`/`bsearch`, native Win32-backed **pthreads**, and real `dlopen`/`dlsym`/`dlerror`.
  - **`libobjc.A.dylib` (Objective-C 2.0)**: High-capacity automatic Mach-O metadata loader (`__objc_classlist`, `__objc_catlist`, `__objc_selrefs`, `__objc_classrefs`, `__objc_superrefs`, `__objc_empty_cache`) with Apple-ABI-exact instance layout (`isa` at offset 0, guest ivars at offset 8) supporting real Clang `@implementation` classes on **both `x86_64` and `arm64`**, categories, `[super ...]` (`objc_msgSendSuper2`), Clang `@"literal"` `CFConstantString`, `@synchronized`, property helpers (`objc_getProperty`/`objc_setProperty_*`), and full **ARC** (`objc_copyWeak`/`objc_storeWeak`/`objc_retainBlock`/`objc_opt_isKindOfClass`).
  - **Interactive Extended Cocoa / AppKit / Foundation (`cocoa_extended_shim.c`)**: **`NSStatusBar`/`NSStatusItem`/`NSStatusBarButton`** with live macOS titlebar status-pill rendering, **`NSApplicationMain`** automatic non-Swift `AppDelegate` discovery & lifecycle dispatch, full AppKit `NSView` subtree rendering inside clickable **`NSTabView`/`NSTabViewItem`** tabs, interactive hierarchical **`NSOutlineView`** sidebar, real `NSTask` (Win32 `CreateProcessA` + `CreatePipe` stdout capture + Darwin `/bin/echo` & `/usr/bin/uname -a`), `NSFileHandle`, `NSIndexSet`/`NSMutableIndexSet`, `NSOperation`/`NSBlockOperation`, `NSLock`, `NSSplitView`, `NSVisualEffectView`, `NSPopover`, `NSError`/`NSSet`/`NSKeyedArchiver`/`NSXPCConnection`/`NSTouchBar`/`WebView`, `NSWorkspace`/`NSAppearance`/`CATransaction`, plus 200+ `NSAccessibility*`, `CGWindowList*`, Carbon/HIToolbox, `ServiceManagement`, and `Security` Transform/Authorization APIs.
  - **SQLite3, CoreData, WebKit & Foundation Extras (`webkit_coredata_shim.c`)**: Embedded clean-room **SQLite3 C API** (`sqlite3_open`/`close`/`exec`/`prepare_v2`/`step`/`finalize`/`bind_*`/`column_*`, `CREATE TABLE`, multi-row `INSERT`, `SELECT [WHERE]`, `DELETE`), **CoreData** (`NSPersistentContainer`, `NSManagedObjectContext`, `NSManagedObject`, `NSFetchRequest`, `NSPredicate`, `NSEntityDescription`), **`WebKit` (`WKWebView`)** clean-room HTML/CSS word-wrapped DOM renderer with entity decoding, blockquote/list/code styling, `evaluateJavaScript:completionHandler:`, and dynamic `WebView2Loader.dll` probe, plus **`NSUUID`** (RFC 4122 v4), `NSLocale`, `NSDateFormatter`, `NSAttributedString`, and `NSRegularExpression`.
  - **Swift 5 ABI, SwiftUI, Observation, Combine & Swift Stdlib (`swift_shim.c`, `swiftui_shim.c`)**: 1,040+ explicit Swift 5, SwiftUI (`EnvironmentValues`, `ScrollView`, `EdgeInsets`, `LocalizedStringKey`, `NSHostingController`), `@Observable`, Combine, Dispatch, `UniformTypeIdentifiers`, Swift Value Witness Tables (`BOWV`/`BbWV`/`Bi32_WV`/`Bi64_WV`/`BoWV`), Swift empty singletons, `Darwin`/`os_log`/`CoreGraphics`/`ObjectiveC` overlays, and Swift Foundation (`URL`, `Data`, `Date`, `UUID`, `Locale`, `String`/`Dictionary` bridges) symbols — HeapObject atomic ARC, auto-zeroing weak reference side-table, boxes, errors, `swift_once`, Type Metadata & VWTs, Swift Concurrency, declarative **`NSHostingView`**, and reactive **`CombineSubject` / `AnyCancellable`**.
  - **Networking, Security/Keychain, JSON & Desktop Services (`network_security_shim.c`)**: `NSURLSession` / `NSURLRequest` / `NSHTTPURLResponse` (dynamic `winhttp.dll` HTTP/HTTPS + deterministic `data:`/`file:` URLs), clean-room recursive-descent **`NSJSONSerialization`** parser & serializer, **`Security.framework` Keychain** (`SecItemAdd`/`CopyMatching`/`Update`/`Delete` backed by dynamic `crypt32.dll` DPAPI + `SecRandomCopyBytes`), Accessibility (`AXUIElement*`, `AXObserver*`, `AXValue*`), `CGEvent*`, and complete `CGRect*` geometry.
  - **Objective-C Blocks, Block-GCD & C++ ABI (`cxx_shim.c`)**: Apple Blocks ABI (`_NSConcreteStackBlock`/`GlobalBlock`/`MallocBlock`, `_Block_copy`/`_Block_release`, `_Block_object_assign`/`dispose` with `__block` byref), block-based GCD (`dispatch_async`, `dispatch_sync`, `dispatch_once`, `dispatch_after`, `dispatch_apply`, `dispatch_group_*`, `NSOperationQueue`), and core Itanium C++ / `libc++` / `libc++abi` symbols (`operator new`/`delete`, `__cxa_guard_acquire`/`release`, `__cxa_atexit`, RTTI `type_info` vtables, `std::__1::mutex`, `steady_clock::now`).
  - **AVFoundation, Media Foundation Hardware Decoding & Async WinMM Audio (`avfoundation_shim.c`)**: Dynamic Windows Media Foundation (`mfplat.dll` + `mfreadwrite.dll`) **`IMFSourceReader`** RGB32 video frame decoding wired into `AVAssetReader`/`AVAssetReaderTrackOutput` (with synthetic fallback), detached async worker-thread **`winmm.dll` `waveOutWrite`** PCM audio playback (`WHDR_DONE` + `waveOutUnprepareHeader`, silent in `--headless`), `CMTime`/`CMSampleBuffer`/`CMFormatDescription`, `CVPixelBuffer`, clean-room RIFF/WAVE PCM decoder, `AudioQueue`/`AudioUnit`, `AVPlayerView` (SMPTE color bars + live WAV waveform + timecode HUD), `AVAudioPlayer`, and `AVAudioEngine` (zero extra PE imports).
  - **Direct3D 11 GPU Backend, Metal Compute CS5.0, Live DXGI SwapChain & CoreImage (`d3d11_metal_shim.c`, `media_gpu_shim.c`)**: Clean-room Apple Metal Shading Language (`MSL`) → HLSL SM 4.0/5.0 transpiler compiling both **vertex/fragment** shaders and **`kernel` compute shaders (`cs_5_0`)** live via dynamic `d3dcompiler_47.dll` into real `ID3D11VertexShader`/`ID3D11PixelShader`/`ID3D11ComputeShader` DXBC bytecode executed on `d3d11.dll` Hardware/WARP GPU (`MTLComputePipelineState`, `MTLComputeCommandEncoder`, `MTLTexture` upload/readback, `[[texture(0)]]` `ID3D11ShaderResourceView` + `ID3D11SamplerState`), plus live **`dxgi.dll` `IDXGISwapChain` presentation wired directly into `cowin`** with automatic GDI fallback (zero extra PE imports), **`CoreImage`** (`CIImage`, `CIFilter`: `CISepiaTone`/`CIColorInvert`/`CIGaussianBlur`/`CIEdges`/`CIColorControls`, `CIContext`), and `NSOpenGLView` / `gl*`.
  - **Typography (`CoreText`) & Image Decoding (`ImageIO`) (`media_gpu_shim.c`)**: UTF-16 Unicode anti-aliased Win32 GDI **TrueType** font rendering (`TextOutW`, `CTFont`/`CTLine` APIs) and clean-room pure-C RFC 1950/1951 **PNG (DEFLATE + all 5 filters) & BMP** decoder (`CGImageSource*`, `[NSImage initWithContentsOfFile:]`, `[NSImage initWithData:]`).
  - **Binary Plist & NIB Loader (`nib_shim.c`)**: Clean-room `bplist00` decoder, `NSKeyedUnarchiver`, `NSNib`, and `[NSBundle loadNibNamed:owner:topLevelObjects:]`.
  - **`CoreFoundation`, `Foundation`, `CoreGraphics`, `QuartzCore`, `AppKit`**: `CF*` types/RunLoop/Preferences, `NSString`/`NSURL`/`NSArray`/`NSDictionary`/`NSData`/`NSUserDefaults`/`NSTimer`/`NSBundle`, `CGBitmapContext`/`CGImage`/`CGPath`, `CALayer`/`CATransform3D`, `NSApplication`/`NSWindow`/`NSView` (`drawRect:`, `setNeedsDisplay:`), `NSGraphicsContext`, `NSBezierPath`, `NSImageView`, `NSScrollView`, `NSTableView`/`NSTableColumn`, `NSOpenPanel`/`NSSavePanel` (dynamic `comdlg32.dll`), `NSBox`, `NSButton`, `NSTextField`, `NSProgressIndicator`, `NSSlider`, `NSPasteboard`, `NSAlert`.
- **Seamless Windows Host Integration (`host/`)**:
  - **Dual-mode backend & `--trace` Profiler**: Connects to `\\.\CoMacMonitor` (`comac.sys`) when loaded (`CREATE_VM` + `MAP_PASSAGE`), or runs in user-mode `--sim` harness with zero Ring-0 risk; `--trace` reports high-resolution load/exec timings, dynamic bindings, ObjC 2.0 runtime totals, ARM64 instruction throughput (MIPS), and host GPU/media subsystem readiness.
  - **`cofs`**: UTF-16 Win32 host filesystem mapping `/tmp`, `/Users`, `/c/...`, `/dev/null`, `/dev/zero`, `/dev/urandom`, real `FILETIME` timestamps, POSIX `O_APPEND`, and Darwin `errno` mapping.
  - **`cowin` + `coinput`**: Per-Monitor-V2 DPI-aware UTF-16 Win32 `HWND`s per macOS window with optional dynamic DXGI `IDXGISwapChain` presentation + dirty-rect GDI fallback, resize/title support, full mouse/wheel/keyboard/Unicode events, scripted `--click X,Y` & `--type TEXT` UI automation, and built-in zero-dependency lossless PNG `--screenshot`.

---

## Installation

### Option 1: Windows Installer (Recommended)
Download and run **`CoMac-1.1.0-Setup.exe`** from the [GitHub Releases](https://github.com/testednation/CoMac/releases) page. It installs the native x64 or x86 binary, adds `comac` to `PATH` (and cleans it up on uninstall), and includes the sample Mach-O CLI & `CoMacDemo.app` fixtures.

### Option 2: Portable ZIP
Extract **`CoMac-1.1.0-win-x64-portable.zip`** or **`CoMac-1.1.0-win-x86-portable.zip`** anywhere and run `comac.exe` (both include `mk_macho.exe`).

### Option 3: Build from Source

**Windows (MSVC / VS Build Tools + Inno Setup):**
```powershell
# Build x64 & x86 binaries + assemble Ring-0 passage switchers
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Arch both

# Run automated x64 & x86 Mach-O CLI, Chained Fixups, ObjC 2.0, ARM64 (LSE/FMA/NEON) & GUI, NSStatusBar, Swift 5/SwiftUI, SQLite3/CoreData/WebKit, CoreImage, D3D11 CS5.0 + DXGI SwapChain, Interactive Cocoa & GUI tests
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

# Run all 17 built-in subsystem self-tests (including NSStatusBar, ARM64 LSE/FMA, 2048-class ObjC scaling & DXGI SwapChain)
comac --sim selftest

# Inspect Mach-O / Fat headers (x86_64, i386, arm64/arm64e), LC_BUILD_VERSION, LC_CODE_SIGNATURE, segments, LC_RPATH, dylibs & fixups
comac inspect .\fixtures\CoMacDemo.app

# Recursively audit any real macOS binary or .app bundle (including Apple Silicon arm64 & Universal) for frameworks, ObjC classes & missing symbols
comac --sim audit .\MyMacApp.app

# Run native x86_64, i386, Apple Silicon arm64, Chained Fixups, or Universal Mach-O CLI & GUI .app bundles with live --trace profiling
comac --sim --trace run .\MyAppleSiliconApp.app
comac --sim --trace run .\Rectangle.app

# Launch a macOS GUI .app bundle (opens a native Win32 window; press ESC or close to exit)
comac --sim run .\fixtures\CoMacDemo.app

# Render headless, replay UI clicks & keyboard input, and capture a lossless PNG screenshot
comac --sim --headless --trace --click 468,60 --click 100,117 --screenshot app.png run .\MyCocoaApp.app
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
