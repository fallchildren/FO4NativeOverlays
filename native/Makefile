# Cross-build of the NativeOverlays F4SE plugin on Linux with clang-cl + the
# xwin Windows SDK/CRT (see ../.toolchain), without xmake.
#
#   make libs     static libs: commonlib-shared + commonlibf4
#   make          plugin DLL
#
# Build dependencies live in the repository or the configured toolchain.

SHELL := /bin/bash

TOOLCHAIN ?= $(abspath ../.toolchain)
VERSION   ?= $(or $(shell test -e ../.git && git describe --tags --always --dirty 2>/dev/null | sed 's/^v//'),0.0.0)
XWIN      := $(TOOLCHAIN)/xwin
RUSTLLD   ?= $(shell rustc --print target-libdir)/../bin/rust-lld

CXX  := clang-cl
AR   := llvm-lib
LINK := $(RUSTLLD) -flavor link

EXT      := extern
CLF4     := $(EXT)/commonlibf4
SHARED   := $(CLF4)/lib/commonlib-shared
SPDLOG   := $(EXT)/spdlog
MINHOOK  := $(EXT)/minhook

BUILD := build
INCLUDES := $(BUILD) src $(CLF4)/include $(SHARED)/include $(SHARED)/src $(SPDLOG)/include $(MINHOOK)/include
SYSINC   := $(XWIN)/crt/include $(XWIN)/sdk/include/ucrt $(XWIN)/sdk/include/um \
            $(XWIN)/sdk/include/shared $(XWIN)/sdk/include/winrt
LIBPATHS := $(XWIN)/crt/lib/x86_64 $(XWIN)/sdk/lib/um/x86_64 $(XWIN)/sdk/lib/ucrt/x86_64

DEFINES  := SPDLOG_COMPILED_LIB SPDLOG_USE_STD_FORMAT SPDLOG_WCHAR_TO_UTF8_SUPPORT NOGDI NOMINMAX WIN32_LEAN_AND_MEAN

NOWARN := -Wno-delete-non-abstract-non-virtual-dtor -Wno-deprecated-volatile \
  -Wno-ignored-qualifiers -Wno-inconsistent-missing-override -Wno-invalid-offsetof \
  -Wno-microsoft-include -Wno-overloaded-virtual -Wno-pragma-system-header-outside-header \
  -Wno-reinterpret-base-class -Wno-switch -Wno-unused-local-typedef -Wno-unused-private-field \
  -Wno-nonportable-include-path -Wno-error=return-mismatch -Wno-return-mismatch -Wno-unknown-pragmas -Wno-msvc-not-found

CXXFLAGS := --target=x86_64-pc-windows-msvc /std:c++latest /MD /EHsc /permissive- /utf-8 /O2 /Zi \
  -fms-compatibility -fms-extensions /W0 $(NOWARN) \
  $(addprefix /I,$(INCLUDES)) $(addprefix /imsvc ,$(SYSINC)) $(addprefix /D,$(DEFINES))

VERSION_H := $(BUILD)/version.h
SPDLOG_SRCS := $(wildcard $(SPDLOG)/src/*.cpp)
MINHOOK_SRCS := $(wildcard $(MINHOOK)/src/*.c) $(wildcard $(MINHOOK)/src/hde/*.c)
LIB_SRCS := $(shell find $(CLF4)/src $(SHARED)/src -name '*.cpp') $(SPDLOG_SRCS) $(MINHOOK_SRCS)
LIB_OBJS := $(patsubst %.cpp,$(BUILD)/obj/%.obj,$(patsubst %.c,$(BUILD)/obj/%.obj,$(LIB_SRCS)))

PLUGIN   := NativeOverlays
PLUGIN_SRCS := $(wildcard src/*.cpp)
# Cross-TU layout changes must rebuild every plugin object. In particular,
# inline constructors/destructors can otherwise be linked from stale objects.
PLUGIN_HEADERS := $(wildcard src/*.h)
# Keep material-only objects/output separate: switching flavors cannot reuse
# a full engine-light object or replace the developer candidate DLL.
PLUGIN_OBJDIR := $(BUILD)/obj
PLUGIN_OUTPUT := $(BUILD)/$(PLUGIN).dll
ifeq ($(MATERIAL_ONLY),1)
DEFINES += NATIVE_OVERLAYS_MATERIAL_ONLY
CXXFLAGS += /DNATIVE_OVERLAYS_MATERIAL_ONLY
PLUGIN_OBJDIR := $(BUILD)/material-only/obj
PLUGIN_OUTPUT := $(BUILD)/material-only/$(PLUGIN).dll
endif
PLUGIN_OBJS := $(patsubst %.cpp,$(PLUGIN_OBJDIR)/%.obj,$(PLUGIN_SRCS))
SYSLIBS  := advapi32.lib bcrypt.lib d3d11.lib d3dcompiler.lib dbghelp.lib dxgi.lib ole32.lib shell32.lib user32.lib version.lib ws2_32.lib

.PHONY: all libs dll clean FORCE
all: dll
dll: $(PLUGIN_OUTPUT)
libs: $(BUILD)/commonlibf4.lib

$(VERSION_H): FORCE
	@mkdir -p $(dir $@)
	@v="$(VERSION)"; base="$${v%%-*}"; major=0; minor=0; patch=0; \
	  if [[ "$$base" =~ ^([0-9]+)\.([0-9]+)\.([0-9]+)$$ ]]; then \
	    major=$$((10#$${BASH_REMATCH[1]})); minor=$$((10#$${BASH_REMATCH[2]})); patch=$$((10#$${BASH_REMATCH[3]})); \
	    if (( major > 255 || minor > 255 || patch > 4095 )); then \
	      echo 'error: version exceeds F4SE metadata packing bounds'; exit 1; \
	    fi; \
	  fi; \
	  printf '#define NO_VERSION_MAJOR %s\n#define NO_VERSION_MINOR %s\n#define NO_VERSION_PATCH %s\n#define NO_VERSION_STRING "%s"\n' \
	    "$$major" "$$minor" "$$patch" "$$v" > $@.tmp; \
	  if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi

FORCE:

# every library source gets its precompiled header force-included, like xmake does
$(BUILD)/obj/$(SHARED)/%.obj: $(SHARED)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) /FIREX/PCH.h /c $< /Fo$@

$(BUILD)/obj/$(MINHOOK)/src/%.obj: $(MINHOOK)/src/%.c
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) /TC /I$(MINHOOK)/include /c $< /Fo$@

$(BUILD)/obj/$(SPDLOG)/%.obj: $(SPDLOG)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) /c $< /Fo$@

$(BUILD)/obj/$(CLF4)/src/%.obj: $(CLF4)/src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) /FIF4SE/Impl/PCH.h /c $< /Fo$@

$(BUILD)/commonlibf4.lib: $(LIB_OBJS)
	$(AR) /out:$@ $^

# Draw hooks catch structured exceptions. /EHa is required so compositor state
# guards and renderer mutexes unwind on SEH, not only on C++ exceptions.
$(PLUGIN_OBJS): CXXFLAGS := $(subst /EHsc,/EHa,$(CXXFLAGS))

$(PLUGIN_OBJDIR)/src/EngineLighting.obj: src/RoomLighting.inl

$(PLUGIN_OBJDIR)/src/%.obj: src/%.cpp $(VERSION_H) $(PLUGIN_HEADERS) Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) /c $< /Fo$@

$(PLUGIN_OUTPUT): $(PLUGIN_OBJS) $(BUILD)/commonlibf4.lib
	$(LINK) /dll /out:$@ /debug /pdbaltpath:$(PLUGIN).pdb $(addprefix /libpath:,$(LIBPATHS)) $^ $(SYSLIBS)

clean:
	rm -rf $(BUILD)
