# CoMac Cross-Platform MinGW-w64 Makefile (x64 & x86 Windows targets)
# Produces zero-extra-dependency Windows binaries (only stock KERNEL32/USER32/GDI32/msvcrt)

CC64 := x86_64-w64-mingw32-gcc
CC32 := i686-w64-mingw32-gcc

CFLAGS := -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter -Iinclude -D_CRT_SECURE_NO_WARNINGS
LDFLAGS := -static -static-libgcc -luser32 -lgdi32 -Wl,--nxcompat -Wl,--dynamicbase

CORE_SRCS := \
	kernel/coxnu_main.c \
	kernel/coxnu_macho.c \
	kernel/coxnu_arm64.c \
	kernel/coxnu_syscall.c \
	kernel/coxnu_vfs.c \
	runtime/dyld_shim.c \
	runtime/libsystem_shim.c \
	runtime/objc_shim.c \
	runtime/corefoundation_shim.c \
	runtime/foundation_shim.c \
	runtime/nib_shim.c \
	runtime/cxx_shim.c \
	runtime/swift_shim.c \
	runtime/swift_abi.c \
	runtime/swiftui_shim.c \
	runtime/network_security_shim.c \
	runtime/coregraphics_shim.c \
	runtime/quartzcore_shim.c \
	runtime/appkit_shim.c \
	runtime/appkit_drawing_shim.c \
	runtime/media_gpu_shim.c \
	runtime/d3d11_metal_shim.c \
	runtime/avfoundation_shim.c \
	runtime/webkit_coredata_shim.c \
	runtime/cocoa_extended_shim.c \
	runtime/proapps_media_shim.c \
	runtime/proapps_swift_cxx_shim.c \
	host/comac_backend.c \
	host/comac_cofs.c \
	host/comac_cowin.c \
	host/comac_main.c

.PHONY: all x64 x86 clean

all: x64 x86

x64: build/x64/comac.exe build/x64/mk_macho.exe

x86: build/x86/comac.exe build/x86/mk_macho.exe

build/x64/comac.exe: $(CORE_SRCS) runtime/sysv_thunk_x64.S
	@mkdir -p build/x64
	$(CC64) $(CFLAGS) -o $@ $(CORE_SRCS) runtime/sysv_thunk_x64.S $(LDFLAGS)

build/x64/mk_macho.exe: tools/mk_macho.c
	@mkdir -p build/x64
	$(CC64) $(CFLAGS) -o $@ tools/mk_macho.c -static -static-libgcc

build/x86/comac.exe: $(CORE_SRCS) runtime/sysv_thunk_x86.S
	@mkdir -p build/x86
	$(CC32) $(CFLAGS) -o $@ $(CORE_SRCS) runtime/sysv_thunk_x86.S $(LDFLAGS)

build/x86/mk_macho.exe: tools/mk_macho.c
	@mkdir -p build/x86
	$(CC32) $(CFLAGS) -o $@ tools/mk_macho.c -static -static-libgcc

clean:
	rm -rf build dist
