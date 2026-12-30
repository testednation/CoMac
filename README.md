# CoMac — Cooperative macOS/Darwin Runtime for Windows

**Version:** `1.4.0` | **Architectures:** Windows x64 & x86 (32-bit) + Apple Silicon ARM64 (NEON/LSE/FMA) Guest Engine | **Language:** Pure C11 + MASM/GAS Assembly

| Unmodified Official **MacDown v0.7.3** Live Dual-Pane Markdown Editor & Hoedown+Handlebars HTML Preview | Unmodified Official **Hex Fiend v2.18.1** Inspecting `Info.plist` Live on CoMac |
| :---: | :---: |
| ![Unmodified official macOS MacDown v0.7.3 running live on Windows via CoMac, displaying dual-pane NSSplitView with MPEditorView Markdown source on the left and live Hoedown + Handlebars compiled HTML in WKWebView on the right](screenshots/macos-macdown-live.png) | ![Unmodified official macOS Hex Fiend v2.18.1 running live on Windows via CoMac, displaying aligned line-number gutter, alternating-row hex bytes, vertical divider, live decoded ASCII text, Aqua scrollbar, and status bar for Info.plist](screenshots/macos-hexfiend-live.png) |
| *Real, unmodified **MacDown.app v0.7.3** (`x86_64` + bundled `Sparkle.framework`): **421/421 (100.0%)** explicit symbols, `bplist00` `NSIBObjectData` `NSSplitView` NIB, `PAPreferences` `@dynamic` synthesis (`+resolveInstanceMethod:`), native C **Hoedown** Markdown compiler + **HBHandlebars** template engine (`+initialize`, toll-free `CFString`, Darwin `_DefaultRuneLocale`) rendering live dual-pane `MPEditorView` + `WKWebView` in **~410 ms*** | *Real, unmodified **Hex Fiend.app v2.18.1** (Universal x86_64/arm64 + bundled `HexFiend.framework` & `Sparkle.framework`): **895/895 (100.0%)** symbols, live `HFConcreteFileReference`/`pread` disk reads, `HFLineCountingView` gutter, `HFRepresenterHexTextView` hex columns, `HFRepresenterStringEncodingTextView` ASCII decode (`<?xml version="1.0"...`), `NSScroller`, and `HFStatusBarView` in **298 ms*** |

| Unmodified Official **Hex Fiend v2.18.1** Inspecting Its Own 1.43 MB Mach-O Binary | Final Cut Pro 11.2 Live Audit & Execution Pipeline (`FinalCutProProbe.app`) |
| :---: | :---: |
| ![Unmodified official macOS Hex Fiend v2.18.1 running live on Windows via CoMac, inspecting its own 1,435,744-byte Universal Mach-O binary showing CAFEBABE fat header](screenshots/macos-hexfiend-macho.png) | ![CoMac 1.4.0 interactive NSTabView Tab 2 displaying real Final Cut Pro 11.2 Trial audit metrics: 15,993/15,993 explicit symbols, 80 Mach-O images, 7,031 live ObjC classes, and 5,644 live ObjC/Swift calls](screenshots/macos-fcp-audit-v12.png) |
| *Same unmodified **Hex Fiend.app** opening its own 1,435,744-byte Universal Mach-O binary live — rendering the authentic `CAFEBABE 00000002 01000007` (`x86_64`) + `0100000C` (`arm64`) fat header in **327 ms** with `exit=0`* | *Interactive `--click` tab switch to live Apple Final Cut Pro 11.2 Trial verification telemetry: **15,993 / 15,993 (100.0%)** explicit symbols across **80 Mach-O images**, **7,031 live ObjC classes**, **5,644+ live calls** in 1.80 s with 0 crashes* |

| ProApps NLE Studio + Live `vDSP` Audio Scope (`FinalCutProProbe.app`) | Native Apple Silicon ARM64 GUI (`MacArm64Studio.app`) | Extended Cocoa Desktop (`MacCocoaDesk.app`) |
| :---: | :---: | :---: |
| ![CoMac 1.4.0 ProApps NLE Studio running a real macOS Objective-C Mach-O app with binary bplist00 Info.plist, Accelerate vDSP 16-band audio scope, Magnetic Timeline, and Color Inspector](screenshots/macos-fcp-proapps-v12.png) | ![100% Apple Silicon arm64 Mach-O GUI .app running live with interactive NSTabView/NSOutlineView and custom ARM64 NSView drawRect: on CoMac](screenshots/macos-arm64-gui.png) | ![NSOutlineView + NSTabView + WKWebView + NSTask + SQLite3 on CoMac](screenshots/macos-cocoadesk.png) |
| *Live macOS Mach-O `.app` exercising binary `bplist00` `Info.plist`, `Accelerate`/`vDSP_vsmul` + `vDSP_dotpr` 16-band spectrum HUD, `NSStatusBar` pill, `NSBezierPath` Magnetic Timeline & Color Inspector* | *100% Apple Silicon (`arm64`) GUI `.app` executing live: interactive tab & sidebar clicks + custom AArch64 `NSView::drawRect:` bar chart + SQLite3* | *`NSOutlineView` sidebar + `NSTabView` pill tabs + `WKWebView` + live `NSTask` (`/usr/bin/uname -a`) + SQLite3 + Metal* |

**CoMac** is a clean-room, **coLinux-style** cooperative Darwin/XNU runtime for Windows that loads and executes native macOS Mach-O CLI & GUI `.app` binaries — including **Intel (`x86_64` / `i386`)**, **Apple Silicon (`arm64` / `arm64e`)**, Fat/Universal, and real off-the-shelf macOS `.app` bundles (**MacDown v0.7.3** & **Hex Fiend v2.18.1** running live, **Final Cut Pro 11.2** 100.0% explicit audit) — directly on Windows with **strictly 4 stock Windows PE DLL imports** (`KERNEL32.dll`, `USER32.dll`, `GDI32.dll`, `msvcrt.dll`) and zero external runtime DLL dependencies.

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
|               comac_hal_t       |  - 160-Image / 64K Fixups     | |
|                                 |  - O(log N) Exports + HashSet | |
|                                 |  - 12K-Class O(1) ObjC 2.0    | |
|                                 |  - Non-Fragile Ivar Sliding   | |
|                                 |  - BSD/Mach Syscalls + VFS    | |
|                                 +---------------+---------------+ |
|                                                 |                 |
|                                 +---------------v---------------+ |
|                                 | Clean-Room Darwin Userland    | |
|                                 |  - dyld (8,300+ syms, 16K tr) | |
|                                 |  - Full SysV CGRect/FP4/x87   | |
|                                 |  - ProApps / vDSP / NIBArchive| |
|                                 |  - Swift 5 FullMetadata VWT   | |
|                                 |  - AppKit / CoreText / Aqua   | |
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

### Key Components & Framework Coverage (8,300+ Explicit Exported Symbols)
- **Live Unmodified Real-World macOS App Execution — MacDown v0.7.3 (`v1.4.0`)**:
  - **421 / 421 (100.0%) Explicit Symbol Resolution & Live Dual-Pane Rendering**: Runs the unmodified official `MacDown.app` (loading bundled `Sparkle.framework`, 79 guest ObjC classes), opening `help.md` into its `bplist00` `NSIBObjectData` `NSSplitView` NIB with left `MPEditorView : NSTextView` Markdown source and right `WebView : WKWebView` rendering 16.6 KB of live HTML compiled by MacDown's native x86_64 C **Hoedown** engine and **HBHandlebars** template evaluator (`Default.handlebars`) in **~410 ms** (`exit=0`).
  - **ObjC 2.0 Dynamic Runtime, Darwin `_DefaultRuneLocale`, SysV `vsnprintf_chk` & Toll-Free `CFString`**: Added automatic `+initialize` class initializer dispatch, `+resolveInstanceMethod:` dynamic synthesis (`PAPreferences` synthesizing 52 `@dynamic` methods), `class_copyPropertyList`/`property_getName`/`property_getAttributes`, ARC-safe `objc_setProperty*` (`cm_objc_storeStrong`), authentic Darwin `_DefaultRuneLocale` + `___maskrune`/`___tolower`/`___toupper` for inline macOS `<ctype.h>`, full SysV x86-64 `va_list` decoding in `___vsnprintf_chk`, toll-free bridged `CFStringCreateMutable`/`CFStringAppend*`, full `bplist00` `NSIBObjectData` NIB instantiation (`NSSplitView`/`NSScrollView`/`NSClassSwapper`/`WebView`), and `NSTextView`/`NSTextStorage` multi-line word-wrapped rendering.
- **Live Unmodified Real-World macOS App Execution — Hex Fiend v2.18.1 (`v1.3.0`)**:
  - **895 / 895 (100.0%) Explicit Symbol Resolution & Live End-to-End GUI Rendering**: Runs the unmodified official Universal `Hex Fiend.app` (loading bundled `HexFiend.framework` + `Sparkle.framework`, 753 ObjC classes, 3,391 methods), opening real files from disk via `HFConcreteFileReference` + `pread` and rendering its full multi-pane document UI (`HFLineCountingView` gutter, `HFRepresenterHexTextView` alternating-row hex columns, `HFTextDividerRepresenterView`, `HFRepresenterStringEncodingTextView` ASCII decode via `NSOperationQueue`/`NSInvocationOperation` + `CTFontDrawGlyphs`, `NSScroller`, and `HFStatusBarView`) in **~300 ms** (`exit=0`).
  - **Full Apple ObjC 2.0 Non-Fragile Ivar Reconciliation & ABI**: Reconciles subclass ivar offsets across multi-level class hierarchies preserving 16-byte alignment (`long double`/SIMD), indexes guest metaclasses for `[super ...]` inside `+class` methods, forwards SysV `r9` + `xmm0..xmm3` + stack args + `xmm0`/`xmm1`/`rdx` returns via `comac_call_sysv_imp_extra`, implements hardware 80-bit x87 `ceill`/`floorl`/`fmodl` in GAS & MASM, adds full Apple-ABI `CGRect`/`NSRect`/`CGContext` (`DYLD_KIND_CGRECT_*` & `DYLD_KIND_PTR_FP4`) trampolines, real `NSNotification` + object-filtered `NSNotificationCenter`, `pread`/`pwrite`, fortified `___sprintf_chk`/`___snprintf_chk` (`%ll`/`%z` -> `%I64` + dynamic `*` width), `strlcpy`/`strlcat`/`___memcpy_chk`/`memset_pattern4/8/16`, `NSView setFrame:` -> `-setFrameSize:` dispatch, `NSParagraphStyle` line-height/alignment in `NSString drawInRect:withAttributes:`, and `NSWindow setContentBorderThickness:forEdge:` Aqua bottom bars.
- **Apple ProApps & Final Cut Pro 11.2 Readiness (`proapps_media_shim.c`, `proapps_swift_cxx_shim.c`, `nib_shim.c`)**:
  - **100.0% Explicit Audit Coverage on Unmodified Apple Final Cut Pro 11.2 Trial** (`0` wildcards, `0` missing symbols): scans all **80 Mach-O images** (`1` main executable + `79` bundled ProApps frameworks), resolving **15,993 / 15,993 (100.0%)** imported symbols (`8,519` CoMac explicit shims + `7,474` bundled framework exports across `118,452` unique exports, `8,474` ObjC classes, `383` categories, `129,595` selrefs, `132` system frameworks).
  - **Verified Live Execution Pipeline (1.80 s load, 0 crashes across 5,644+ live ObjC & Swift 5 calls)**: Loads **57+ unmodified Apple ProApps frameworks** (`Flexo` with 47,960 binds, `ProCore`, `LunaKit`, `Ozone`, `Motion`, `VAAppAnalytics`, `VideoSegmentation`, etc.) registering **7,031 live ObjC classes** & **98,904 live methods**, executing live through `+[Flexo finishInitWithFeatureFlags:]` -> `+[PCFeatureFlags overwriteFeatureFlags:]` -> `+[FFEffect initEffectRegistry]` -> `+[LunaKit install]` -> `LKApplicationMain()` -> binary `bplist00` `Contents/Info.plist` -> real `NIBArchive` `Base.lproj/MainMenu.nib` (4,498 objects, wiring `PEApplication.delegate -> PEAppController`) -> `-[PEAppController init]` -> `PEModuleLayoutManager` -> `VAAppAnalytics` real Swift 5 vtables + `FullMetadata` (`-8` Value Witness Table with native SysV x64 stubs) + `SwiftUI.AppStorage` indirect-result (`%rax`) -> Apple Magnetic Mask (`VideoSegmentation`, `ANSTTap2MaskAlgorithm`, `VAMLBackgroundMatting`), pausing cleanly only when awaiting the macOS Apple Neural Engine / CoreML daemon.
  - **6,408+ Explicit ProApps Symbols & 344 macOS Classes**: Binary-searched O(log N) tables covering **Accelerate / `vDSP_*`** (`vDSP_vadd`, `vDSP_vmul`, `vDSP_vsmul`, `vDSP_dotpr`, `vDSP_vclr`, `vDSP_vfill`, FFT setups), `IOSurface`, `CGL`, `AudioUnit`, `CoreMedia`/`VideoToolbox`, `AVFoundation`, `ColorSync`, `CoreML`/`Vision`, 938 `CFConstantString`-backed framework constants, real `_NSAppKitVersionNumber = 2575.0`, plus 3,179 explicit Swift 5 / SwiftUI / Combine / Concurrency / `libc++` symbols with native SysV x64 VWT stubs.
  - **Apple `NIBArchive` Binary Parser & Full `NSBundle`**: Clean-room `NIBArchive` v1.10 binary NIB instantiator (`File's Owner`, `NSCustomObject`, `NSMenu`/`NSMenuItem`, `NSNibOutletConnector`), `Base.lproj`/`en.lproj` lookup, binary `bplist00` & XML `Info.plist` parsing, and real bundled `.framework` resolution via `bundleForClass:`.
- **Ring-0 Cooperative Driver (`driver/`)**: Pure C11 WDM driver (`comac.sys`) with Admin/SYSTEM-only `IoCreateDeviceSecure` ACL, refcounted VM lifetime, `IRP_MJ_CLEANUP` auto-teardown, executable Passage Page with position-independent MASM switchers (`passage_x64.asm`, `passage_x86.asm`) preserving `CR3`, `GDTR`, `IDTR`, `LSTAR`/`GS_BASE`/`SYSENTER` MSRs, `XMM6–XMM15`, and `MXCSR`.
- **Cooperative Guest Kernel & Apple Silicon ARM64 Engine (`kernel/coXNU`, `kernel/coxnu_arm64.c`)**:
  - **Apple Silicon (`arm64` / `arm64e`) Mach-O CLI & GUI Execution Engine**: Clean-room portable C11 AArch64 user-mode CPU interpreter (`X0–X30`/`SP`/`PC`/`NZCV` + `V0–V31` scalar FP & 128-bit NEON SIMD) covering **ARMv8.1 LSE atomics** (`LDADD`/`LDCLR`/`LDEOR`/`LDSET`/`LDSMAX`/`LDSMIN`/`LDUMAX`/`LDUMIN`/`SWP`/`CAS`), **scalar FMA** (`FMADD`/`FMSUB`/`FNMADD`/`FNMSUB`), **Clang `-O3` auto-vectorized NEON** (`MOVI`/`FMOV` all `cmode` widths, `DUP`, `INS`, `UMOV`/`SMOV`, integer/float 3-same `ADD`/`SUB`/`MUL`/`MLA`/`MLS`/`FADD`/`FSUB`/`FMUL`/`FMLA`, `ADDV`/`ADDP`, bitwise), `FCCMP`/`FCCMPE`, register-offset `LDR`/`STR`, `arm64e` PAC/BTI hints, dyld sentinel import bridge (`dyld_resolve_raw_symbol`, `_objc_msgSend$<sel>` stubs), **re-entrant ARM64 Objective-C 2.0 IMP callbacks (`coxnu_arm64_call_fn`) with Apple ARM64 HFA `CGRect`/`NSRect` (`d0..d3`) marshaling**, stack-passed variadic `printf`/`snprintf` ABI, Darwin `SVC #0x80` syscall bridge, and live instruction/throughput profiling (`--trace`).
  - **High-Capacity Universal Mach-O Loader & Auditor**: Supports Fat32/Fat64 Universal binaries, **160 simultaneous Mach-O images**, **65,536 chained fixups per image** (`LC_DYLD_CHAINED_FIXUPS` including `DYLD_CHAINED_PTR_ARM64E*` and `DYLD_CHAINED_PTR_START_MULTI`), **512 MB VM spans**, O(log N) binary-searched symbol exports + O(1) FNV-1a audit hash sets, canonicalized cyclic-safe recursive `dlopen` (`@rpath`/`@executable_path`/`@loader_path`, `LC_DYLD_EXPORTS_TRIE`), `LC_DYLD_INFO(_ONLY)`, `LC_DYSYMTAB`, `LC_UNIXTHREAD`, `LC_BUILD_VERSION`, `LC_CODE_SIGNATURE`, bottom-up `__mod_init_func`, automatic `__objc_*` discovery (**12,288 ObjC classes / 262,144 methods / 131,072 selectors / 16,384 dyld trampolines**), per-segment W^X `VirtualProtect`, XML & binary `bplist00` `.app` bundles, VEH guest fault RVA + nearest-symbol diagnostics, 144-byte Darwin `stat64`, CSPRNG `getentropy`, and `mmap`/`munmap`.
- **Clean-Room Darwin Frameworks (`runtime/`)**:
  - **`dyld` & ABI Bridge**: `dyld_stub_binder`, dynamic `_OBJC_CLASS_$_*` / `_OBJC_METACLASS_$_*` / `_objc_msgSend$<sel>` resolution across built-in shims & guest `.framework`s, O(1) FNV-1a hashed x64 System V ↔ Win64 trampolines (**16,384 slots / 2 MB pool**, `XMM6–XMM15`-safe, stack `NSRect`, 24-byte `CMTime` struct-passing trampolines, 32-byte `CGRect`/`NSRect` + `PTR_FP4` Apple CoreGraphics trampolines, hardware 80-bit x87 `long double` math, 8-arg mixed `snprintf`/`___sprintf_chk`, floating-point args/returns, `drawRect:` callouts) plus raw C symbol resolution for ARM64 guest execution.
  - **`libSystem.B.dylib`**: POSIX/VFS syscalls (`pread`/`pwrite`, `open`/`read`/`write`/`lseek`/`stat64`), `FILE*` stdio, fortified `___sprintf_chk`/`___snprintf_chk`/`___memcpy_chk`/`___memmove_chk`/`___memset_chk`/`___strlcpy_chk`/`___strlcat_chk`, `strlcpy`/`strlcat`, `memset_pattern4/8/16`, `clock_gettime`/`localtime_r`/`strftime`, `opendir`/`readdir`, `setenv`, `bzero`/`___bzero`, `exp2`/`hypot`/`___sincos_stret`/`___fpclassifyd`, `mkdtemp`/`rewind`/`statfs$INODE64`/`malloc_size`, `os_log_*`, `dispatch_source_*`, SysV-safe `qsort`/`bsearch`, native Win32-backed **pthreads**, and real `dlopen`/`dlsym`/`dlerror`.
  - **`libobjc.A.dylib` (Objective-C 2.0 at ProApps Scale)**: O(1) FNV-1a hashed automatic Mach-O metadata loader (`__objc_classlist`, `__objc_catlist`, `__objc_selrefs`, `__objc_classrefs`, `__objc_superrefs`, `__objc_empty_cache`) with **full Apple ObjC 2.0 non-fragile ivar offset sliding**, macOS 15 relative small method lists (`0x80000000`/`0x40000000`), separated `+class` vs `-instance` scopes, metaclass indexing for class-method `[super ...]`, ARC-safe `copy`/`mutableCopy`, Apple-ABI-exact instance layout (`isa` at offset 0, guest ivars at offset 8), categories, `[super ...]` (`objc_msgSendSuper2`), Clang `@"literal"` `CFConstantString`, `@synchronized`, property helpers (`objc_getProperty`/`objc_setProperty_*`), `COMAC_OBJC_TRACE` ring buffer, and full **ARC** (`objc_copyWeak`/`objc_storeWeak`/`objc_retainBlock`/`objc_opt_isKindOfClass`).
  - **Interactive Extended Cocoa / AppKit / Foundation (`cocoa_extended_shim.c`)**: **`NSStatusBar`/`NSStatusItem`/`NSStatusBarButton`** with live macOS titlebar status-pill rendering, **`NSApplicationMain`** automatic non-Swift `AppDelegate` discovery & CLI document opening, subclass-aware `+[NSApplication sharedApplication]`, full AppKit `NSView` subtree rendering inside clickable **`NSTabView`/`NSTabViewItem`** tabs, interactive hierarchical **`NSOutlineView`** sidebar, real `NSTask` (Win32 `CreateProcessA` + `CreatePipe` stdout capture + Darwin `/bin/echo` & `/usr/bin/uname -a`), `NSFileHandle`, `NSIndexSet`/`NSMutableIndexSet` (including `getIndexes:maxCount:inIndexRange:` & block enumeration), `NSCharacterSet`, `NSOperation`/`NSBlockOperation`/`NSInvocationOperation`/`NSOperationQueue`, `NSLock`, `NSSplitView`, `NSVisualEffectView`, `NSPopover`, `NSError`/`NSSet`/`NSKeyedArchiver`/`NSXPCConnection`/`NSTouchBar`/`WebView`, `NSWorkspace`/`NSAppearance`/`CATransaction`, plus 200+ `NSAccessibility*`, `CGWindowList*`, Carbon/HIToolbox, `ServiceManagement`, and `Security` Transform/Authorization APIs.
  - **SQLite3, CoreData, WebKit & Foundation Extras (`webkit_coredata_shim.c`)**: Embedded clean-room **SQLite3 C API** (`sqlite3_open`/`close`/`exec`/`prepare_v2`/`step`/`finalize`/`bind_*`/`column_*`, `CREATE TABLE`, multi-row `INSERT`, `SELECT [WHERE]`, `DELETE`), **CoreData** (`NSPersistentContainer`, `NSManagedObjectContext`, `NSManagedObject`, `NSFetchRequest`, `NSPredicate`, `NSEntityDescription`), **`WebKit` (`WKWebView`)** clean-room HTML/CSS word-wrapped DOM renderer with entity decoding, blockquote/list/code styling, `evaluateJavaScript:completionHandler:`, and dynamic `WebView2Loader.dll` probe, plus **`NSUUID`** (RFC 4122 v4 + `initWithUUIDString:`), `NSLocale`, `NSDateFormatter`, `NSAttributedString`, and `NSRegularExpression`.
  - **Swift 5 ABI, SwiftUI, Observation, Combine & Swift Stdlib (`swift_shim.c`, `swiftui_shim.c`, `proapps_swift_cxx_shim.c`)**: 4,200+ explicit Swift 5, SwiftUI (`AppStorage`, `EnvironmentValues`, `ScrollView`, `EdgeInsets`, `LocalizedStringKey`, `NSHostingController`), `@Observable`, Combine, Dispatch, `UniformTypeIdentifiers`, Swift `FullMetadata` (`-8` Value Witness Tables with native SysV x64 stubs), `swift_getObjectType` bridged to live guest ObjC/Swift vtables, HeapObject atomic ARC, auto-zeroing weak reference side-table, boxes, errors, `swift_once`, Swift Concurrency, declarative **`NSHostingView`**, and reactive **`CombineSubject` / `AnyCancellable`**.
  - **Networking, Security/Keychain, JSON & Desktop Services (`network_security_shim.c`)**: `NSURLSession` / `NSURLRequest` / `NSHTTPURLResponse` (dynamic `winhttp.dll` HTTP/HTTPS + deterministic `data:`/`file:` URLs), clean-room recursive-descent **`NSJSONSerialization`** parser & serializer, **`Security.framework` Keychain** (`SecItemAdd`/`CopyMatching`/`Update`/`Delete` backed by dynamic `crypt32.dll` DPAPI + `SecRandomCopyBytes`), Accessibility (`AXUIElement*`, `AXObserver*`, `AXValue*`), `CGEvent*`, and complete `CGRect*` geometry (including 4-edge `CGRectDivide`).
  - **Objective-C Blocks, Block-GCD & C++ ABI (`cxx_shim.c`)**: Apple Blocks ABI (`_NSConcreteStackBlock`/`GlobalBlock`/`MallocBlock`, `_Block_copy`/`_Block_release`, `_Block_object_assign`/`dispose` with `__block` byref), block-based GCD (`dispatch_async`, `dispatch_sync`, `dispatch_once`, `dispatch_after`, `dispatch_apply`, `dispatch_group_*`, `NSOperationQueue`), and core Itanium C++ / `libc++` / `libc++abi` symbols (`operator new`/`delete`, `__cxa_guard_acquire`/`release`, `__cxa_atexit`, RTTI `type_info` vtables, `std::__1::mutex`, `steady_clock::now`).
  - **AVFoundation, Media Foundation Hardware Decoding & Async WinMM Audio (`avfoundation_shim.c`)**: Dynamic Windows Media Foundation (`mfplat.dll` + `mfreadwrite.dll`) **`IMFSourceReader`** RGB32 video frame decoding wired into `AVAssetReader`/`AVAssetReaderTrackOutput` (with synthetic fallback), detached async worker-thread **`winmm.dll` `waveOutWrite`** PCM audio playback (`WHDR_DONE` + `waveOutUnprepareHeader`, silent in `--headless`), `CMTime`/`CMSampleBuffer`/`CMFormatDescription`, `CVPixelBuffer`, clean-room RIFF/WAVE PCM decoder, `AudioQueue`/`AudioUnit`, `AVPlayerView` (SMPTE color bars + live WAV waveform + timecode HUD), `AVAudioPlayer`, and `AVAudioEngine` (zero extra PE imports).
  - **Direct3D 11 GPU Backend, Metal Compute CS5.0, Live DXGI SwapChain & CoreImage (`d3d11_metal_shim.c`, `media_gpu_shim.c`)**: Clean-room Apple Metal Shading Language (`MSL`) → HLSL SM 4.0/5.0 transpiler compiling both **vertex/fragment** shaders and **`kernel` compute shaders (`cs_5_0`)** live via dynamic `d3dcompiler_47.dll` into real `ID3D11VertexShader`/`ID3D11PixelShader`/`ID3D11ComputeShader` DXBC bytecode executed on `d3d11.dll` Hardware/WARP GPU (`MTLComputePipelineState`, `MTLComputeCommandEncoder`, `MTLTexture` upload/readback, `[[texture(0)]]` `ID3D11ShaderResourceView` + `ID3D11SamplerState`), plus live **`dxgi.dll` `IDXGISwapChain` presentation wired directly into `cowin`** with automatic GDI fallback (zero extra PE imports), **`CoreImage`** (`CIImage`, `CIFilter`: `CISepiaTone`/`CIColorInvert`/`CIGaussianBlur`/`CIEdges`/`CIColorControls`, `CIContext`), and `NSOpenGLView` / `gl*`.
  - **Typography (`CoreText`) & Image Decoding (`ImageIO`) (`media_gpu_shim.c`, `proapps_media_shim.c`)**: UTF-16 Unicode anti-aliased Win32 GDI **TrueType** font rendering (`TextOutW`, `CTFont`/`CTLine`, `CTFontGetGlyphsForCharacters`, `CTFontGetAdvancesForGlyphs`, `CTFontCopyCharacterSet`, `CTFontDrawGlyphs`, `CGContextShowGlyphsAtPositions`/`WithAdvances`) and clean-room pure-C RFC 1950/1951 **PNG (DEFLATE + all 5 filters) & BMP** decoder (`CGImageSource*`, `[NSImage initWithContentsOfFile:]`, `[NSImage initWithData:]`).
  - **Binary Plist & NIB Loader (`nib_shim.c`)**: Clean-room `bplist00` & XML plist decoder, **`NIBArchive`** binary NIB parser, `NSKeyedUnarchiver`, `NSNib`, and `[NSBundle loadNibNamed:owner:topLevelObjects:]`.
  - **`CoreFoundation`, `Foundation`, `CoreGraphics`, `QuartzCore`, `AppKit`**: `CF*` types/RunLoop/Preferences, `NSString`/`NSMutableString`/`NSURL`/`NSArray`/`NSDictionary`/`NSData`/`NSNotification`/`NSNotificationCenter`/`NSUserDefaults`/`NSFileManager`/`NSTimer`/`NSBundle`, `CGBitmapContext`/`CGImage`/`CGPath`, `CALayer`/`CATransform3D`, `NSApplication`/`NSWindow`/`NSWindowController`/`NSDocument`/`NSDocumentController`/`NSView` (`drawRect:`, `setFrame:` -> `setFrameSize:`, `setNeedsDisplay:`), `NSGraphicsContext`, `NSBezierPath`, `NSParagraphStyle`, `NSScroller`, `NSImageView`, `NSScrollView`, `NSTableView`/`NSTableColumn`, `NSOpenPanel`/`NSSavePanel` (dynamic `comdlg32.dll`), `NSBox`, `NSButton`, `NSTextField`, `NSProgressIndicator`, `NSSlider`, `NSPasteboard`, `NSAlert`.
- **Seamless Windows Host Integration (`host/`)**:
  - **Dual-mode backend & `--trace` Profiler**: Connects to `\\.\CoMacMonitor` (`comac.sys`) when loaded (`CREATE_VM` + `MAP_PASSAGE`), or runs in user-mode `--sim` harness with zero Ring-0 risk; `--trace` reports high-resolution load/exec timings, dynamic bindings, ObjC 2.0 runtime totals, ARM64 instruction throughput (MIPS), and host GPU/media subsystem readiness.
  - **`cofs`**: UTF-16 Win32 host filesystem mapping `/tmp`, `/Users`, `/c/...`, `/dev/null`, `/dev/zero`, `/dev/urandom`, real `FILETIME` timestamps, POSIX `O_APPEND`, and Darwin `errno` mapping.
  - **`cowin` + `coinput`**: Per-Monitor-V2 DPI-aware UTF-16 Win32 `HWND`s per macOS window with optional dynamic DXGI `IDXGISwapChain` presentation + dirty-rect GDI fallback, resize/title support, full mouse/wheel/keyboard/Unicode events, scripted `--click X,Y` & `--type TEXT` UI automation, and built-in zero-dependency lossless PNG `--screenshot`.

---

## Installation

### Option 1: Windows Installer (Recommended)
Download and run **`CoMac-1.4.0-Setup.exe`** from the [GitHub Releases](https://github.com/testednation/CoMac/releases) page. It installs the native x64 or x86 binary, adds `comac` to `PATH` (and cleans it up on uninstall), and includes the sample Mach-O CLI & `CoMacDemo.app` fixtures.

### Option 2: Portable ZIP
Extract **`CoMac-1.4.0-win-x64-portable.zip`** or **`CoMac-1.4.0-win-x86-portable.zip`** anywhere and run `comac.exe` (both include `mk_macho.exe`).

### Option 3: Build from Source

**Windows (MSVC / VS Build Tools + Inno Setup):**
```powershell
# Build x64 & x86 binaries + assemble Ring-0 passage switchers
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Arch both

# Run automated x64 & x86 Mach-O CLI, Chained Fixups, ObjC 2.0, ARM64 (LSE/FMA/NEON) & GUI, ProApps/vDSP/Swift5 VWT, NSStatusBar, SQLite3/CoreData/WebKit, CoreImage, D3D11 CS5.0 + DXGI SwapChain, Interactive Cocoa & GUI tests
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

# Run all 18 built-in subsystem self-tests (including ProApps/vDSP, Swift 5 FullMetadata VWT, NSStatusBar, ARM64 LSE/FMA, 12K-class ObjC scaling & DXGI SwapChain)
comac --sim selftest

# Inspect Mach-O / Fat headers (x86_64, i386, arm64/arm64e), LC_BUILD_VERSION, LC_CODE_SIGNATURE, segments, LC_RPATH, dylibs & fixups
comac inspect .\fixtures\CoMacDemo.app

# Recursively audit any real macOS binary or multi-framework ProApps .app bundle (e.g. Final Cut Pro 11.2, Rectangle.app)
comac --sim audit ".\Final Cut Pro Trial.app"

# Run native x86_64, i386, Apple Silicon arm64, Chained Fixups, or Universal Mach-O CLI & GUI .app bundles with live --trace profiling
comac --sim --trace run .\MyAppleSiliconApp.app
comac --sim --trace run ".\Final Cut Pro Trial.app"

# Launch a macOS GUI .app bundle (opens a native Win32 window; press ESC or close to exit)
comac --sim run .\fixtures\CoMacDemo.app

# Render headless, replay UI clicks & keyboard input, and capture a lossless PNG screenshot
comac --sim --headless --trace --click 290,108 --screenshot app.png run .\MyCocoaApp.app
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
