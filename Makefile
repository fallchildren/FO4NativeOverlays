# NativeOverlays: build/bootstrap/package on Linux, using clang-cl and xwin.
# make ACCEPT_MS_LICENSE=1     build and test (SDK/CRT licence acceptance)
# make test                   portable tests; no Windows SDK/game required
# make package                exact-tag Data-wrapped runtime ZIP
.DEFAULT_GOAL := all
SHELL := /bin/bash

NAME := NativeOverlays
ROOT := $(CURDIR)
BUILD := build
STAMP := $(BUILD)/.stamp
PYTHON ?= python3
JOBS ?= $(shell nproc 2>/dev/null || echo 4)
VERSION ?= $(or $(shell test -e .git && git describe --tags --always --dirty 2>/dev/null | sed 's/^v//'),0.0.0)
TOOLCHAIN ?= $(ROOT)/.toolchain
ACCEPT_MS_LICENSE ?=
SOURCE_URL ?= https://github.com/fallchildren/FO4NativeOverlays/tree/$(VERSION)
ARCHIVE := $(BUILD)/$(NAME)-$(VERSION).zip
SEVENZ := $(firstword $(shell command -v 7z 7zz 7za 2>/dev/null))

XWIN_VERSION ?= 0.10.0
JEZEBEL_VERSION ?= 0.1.0
XWIN := $(TOOLCHAIN)/bin/xwin
XWIN_DONE := $(TOOLCHAIN)/xwin/.splat-done
JEZEBEL ?= $(TOOLCHAIN)/jezebel/jezebel
D3DCOMPILER := $(TOOLCHAIN)/d3dcompiler/d3dcompiler_47.dll
PSC_HEADERS ?= $(ROOT)/scripts/Source
PSC_FLAGS ?= $(BUILD)/native-api.flg
PSC := scripts/Source/NativeOverlays.psc
PEX := $(BUILD)/scripts/NativeOverlays.pex
TESTS := logic resources hardening sunlight directional environment material material_diagnostics material_lighting nightvision nv_evaluation_parser settings pipeline_retry shader_worker shader_cache nightvision_glow blood_probe trigger render_extent
SHADER_CHECK_ARGS ?= --compile-only
HOST_TESTS := $(addprefix $(BUILD)/test_,$(TESTS))
HOST_FLAGS := -std=c++20 -pthread -Wall -Wextra -O1
HEADERS := $(wildcard native/src/*.h)
LICENSE_NOTICE := $(BUILD)/runtime/Data/F4SE/Plugins/NativeOverlays/LICENSES.txt
LICENSE_TEXTS := LICENSE EXCEPTIONS \
  native/extern/commonlibf4/res/license/MIT \
  native/extern/spdlog/LICENSE \
  native/extern/spdlog/include/spdlog/fmt/bundled/fmt.license.rst \
  third_party/directxtk/LICENSE native/extern/minhook/LICENSE.txt \
  third_party/toadstorm-rainyglass/NOTICE \
  third_party/toadstorm-rainyglass/provenance.json \
  third_party/toadstorm-rainyglass/LICENSE

.PHONY: all bootstrap submodules toolchain native pex test check-native-api check-docs \
        check-licenses licenses license-file check-shaders check-shaders-d3d package clean
all: test native pex check-shaders
bootstrap: submodules toolchain $(JEZEBEL)

# Linked libraries are pinned gitlinks; source exports contain their exact trees.
submodules: $(STAMP)/submodules
$(STAMP)/submodules: .gitmodules
	@if [ -e .git ]; then git submodule update --init --recursive; fi
	@test -f native/extern/commonlibf4/include/F4SE/F4SE.h
	@test -f native/extern/commonlibf4/lib/commonlib-shared/src/REX/PCH.h
	@test -f native/extern/spdlog/include/spdlog/spdlog.h
	@test -f native/extern/minhook/include/MinHook.h
	@mkdir -p $(STAMP)
	@touch $@

toolchain: $(XWIN_DONE)
$(XWIN):
	cargo install xwin --version $(XWIN_VERSION) --locked --root $(TOOLCHAIN)

$(XWIN_DONE): $(XWIN)
	@test "$(ACCEPT_MS_LICENSE)" = 1 || { \
	  echo 'Windows SDK/CRT download requires Microsoft licence acceptance.'; \
	  echo 'Re-run with ACCEPT_MS_LICENSE=1, or provide TOOLCHAIN explicitly.'; exit 1; }
	$(XWIN) --accept-license --cache-dir $(TOOLCHAIN)/xwin-cache --arch x86_64 splat --output $(TOOLCHAIN)/xwin
	@touch $@

$(JEZEBEL):
	@set -euo pipefail; \
	  tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	  asset="jezebel-$(JEZEBEL_VERSION)-linux-amd64.tar.gz"; \
	  url="https://github.com/fallchildren/jezebel/releases/download/$(JEZEBEL_VERSION)/$$asset"; \
	  curl -fsSL "$$url" -o "$$tmp/$$asset"; \
	  curl -fsSL "$$url.sha256" -o "$$tmp/$$asset.sha256"; \
	  (cd "$$tmp" && sha256sum -c "$$asset.sha256"); \
	  mkdir -p "$(dir $(JEZEBEL))"; \
	  tar -xzf "$$tmp/$$asset" -C "$(dir $(JEZEBEL))"; chmod +x "$@"

# Microsoft SDK compiler for tests only; Wine's substitute may reject valid HLSL.
# Never packaged. Use the same explicit SDK licence acceptance as xwin.
$(D3DCOMPILER):
	@test "$(ACCEPT_MS_LICENSE)" = 1 || { echo 'Microsoft SDK licence acceptance required: ACCEPT_MS_LICENSE=1'; exit 1; }
	@set -euo pipefail; \
	  tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	  curl -fsSL https://download.microsoft.com/download/B/0/C/B0C80BA3-8AD6-4958-810B-6882485230B5/standalonesdk/Installers/61d57a7a82309cd161a854a6f4619e52.cab -o "$$tmp/compiler.cab"; \
	  echo 'f736e161547095bb8d98c636b85fdfeb4070fefeee3c3745db3ce88f6eb1d9de  compiler.cab' | (cd "$$tmp" && sha256sum -c -); \
	  cabextract -q -d "$$tmp" -F fil3585cb2ea5db13cc0838f8d06b5c9679 "$$tmp/compiler.cab"; \
	  mkdir -p "$(dir $(D3DCOMPILER))"; \
	  install -m 644 "$$tmp/fil3585cb2ea5db13cc0838f8d06b5c9679" "$(D3DCOMPILER)"

native: submodules toolchain
	$(MAKE) -C native -j$(JOBS) TOOLCHAIN="$(TOOLCHAIN)" VERSION="$(VERSION)"

pex: $(PEX)

# The declaration-only API uses just Hidden; no game-header bundle is needed.
$(BUILD)/native-api.flg: Makefile
	@mkdir -p "$(dir $@)"
	@printf '%s\n' 'Flag Hidden 0 { Script Property StructVar }' >"$@"

$(PEX): $(PSC) $(PSC_FLAGS) $(JEZEBEL)
	@mkdir -p $(dir $@)
	$(JEZEBEL) -q -I "$(PSC_HEADERS)" -f "$(PSC_FLAGS)" -o $(BUILD)/scripts $(PSC)
	@test -f $@

test: check-native-api check-docs check-licenses $(HOST_TESTS)
	@set -e; for test in $(HOST_TESTS); do "$$test"; done

$(BUILD)/test_logic: tests/test_logic.cpp native/src/Json.cpp native/src/Overlay.cpp $(HEADERS) tests/fixtures/motion-groups.json
	@mkdir -p $(BUILD)
	$(CXX) $(HOST_FLAGS) -o $@ tests/test_logic.cpp native/src/Json.cpp native/src/Overlay.cpp

$(BUILD)/test_trigger: tests/test_trigger.cpp native/src/Json.cpp native/src/Overlay.cpp $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(HOST_FLAGS) -o $@ tests/test_trigger.cpp native/src/Json.cpp native/src/Overlay.cpp

$(BUILD)/test_nightvision_glow: tests/test_nightvision_glow.cpp native/src/Json.cpp native/src/Overlay.cpp $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(HOST_FLAGS) -o $@ tests/test_nightvision_glow.cpp native/src/Json.cpp native/src/Overlay.cpp

$(BUILD)/test_shader_cache: tests/test_shader_cache.cpp native/src/ShaderCache.cpp $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(HOST_FLAGS) -o $@ tests/test_shader_cache.cpp native/src/ShaderCache.cpp

$(BUILD)/test_hardening: tests/test_hardening.cpp native/src/Json.cpp native/src/Overlay.cpp $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(HOST_FLAGS) -o $@ tests/test_hardening.cpp native/src/Json.cpp native/src/Overlay.cpp

$(BUILD)/test_blood_probe: tests/test_blood_probe.cpp $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(HOST_FLAGS) -o $@ tests/test_blood_probe.cpp

$(BUILD)/test_settings: tests/test_settings.cpp native/src/Settings.cpp native/src/Json.cpp $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(HOST_FLAGS) -o $@ tests/test_settings.cpp native/src/Settings.cpp native/src/Json.cpp

$(BUILD)/test_material_diagnostics: tests/test_material_diagnostics.cpp native/src/MaterialDiagnostics.cpp native/src/Json.cpp $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(HOST_FLAGS) -o $@ tests/test_material_diagnostics.cpp native/src/MaterialDiagnostics.cpp native/src/Json.cpp

$(BUILD)/test_%: tests/test_%.cpp $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(HOST_FLAGS) -o $@ $<

check-native-api:
	$(PYTHON) tests/check_native_api.py
	$(PYTHON) tests/test_api_contract.py

check-docs:
	$(PYTHON) tests/test_docs.py

check-licenses:
	$(PYTHON) tests/test_licenses.py
	$(PYTHON) tests/test_git_version.py
	$(PYTHON) tests/test_release.py
	$(PYTHON) tests/test_release_changelog.py
	$(PYTHON) tests/test_rain_maps.py

licenses: check-licenses license-file

# Standalone assembly target also exercised by the portable licence tests.
license-file:
	@set -euo pipefail; \
	  test -n "$(VERSION)" && test -n "$(SOURCE_URL)" || \
	    { echo 'Version and public source URL are required for the notice' >&2; exit 1; }; \
	  for file in third_party/NOTICES.txt $(LICENSE_TEXTS); do \
	    grep -q '[^[:space:]]' "$$file" || { echo "Missing/empty required notice: $$file" >&2; exit 1; }; \
	  done; \
	  for library in native/extern/commonlibf4 native/extern/commonlibf4/lib/commonlib-shared; do \
	    for file in LICENSE EXCEPTIONS; do \
	      diff -w -B --strip-trailing-cr "$$file" "$$library/$$file" >/dev/null || \
	        { echo "$$library/$$file differs; review licensing before packaging" >&2; exit 1; }; \
	    done; \
	  done; \
	  grep -q 'Version 3, 29 June 2007' LICENSE; \
	  grep -q 'GPL-3.0 Linking Exception (with Corresponding Source)' EXCEPTIONS; \
	  mkdir -p "$(dir $(LICENSE_NOTICE))"; \
	  notice=$$(mktemp "$(LICENSE_NOTICE).XXXXXX"); trap 'rm -f "$$notice"' EXIT; \
	  { printf 'NativeOverlays %s - licences, exceptions and notices\n\n' "$(VERSION)"; \
	    printf 'Matching public release sources:\n%s\n\n' "$(SOURCE_URL)"; \
	    cat third_party/NOTICES.txt; \
	    for file in $(LICENSE_TEXTS); do \
	      printf '\n==============================================================================\n%s\n==============================================================================\n\n' "$$file"; \
	      cat "$$file"; printf '\n'; \
	    done; \
	  } >"$$notice"; \
	  chmod 644 "$$notice"; mv -f "$$notice" "$(LICENSE_NOTICE)"; \
	  echo "Generated LICENSES.txt"

# Compile and reflect the real HLSL without a game or consumer artwork.
check-shaders: toolchain $(D3DCOMPILER)
	@mkdir -p $(BUILD)/shader-check
	@set -euo pipefail; \
	  flags=(--target=x86_64-pc-windows-msvc /std:c++latest /MT /EHa /O2 /W3 \
	    /DNOMINMAX /DWIN32_LEAN_AND_MEAN -Wno-msvc-not-found -Wno-pragma-pack -Wno-unknown-pragmas); \
	  for dir in crt/include sdk/include/ucrt sdk/include/um sdk/include/shared sdk/include/winrt; do \
	    flags+=(/imsvc "$(TOOLCHAIN)/xwin/$$dir"); \
	  done; \
	  objects=(); \
	  for src in tests/check_shader_d3d.cpp native/src/Json.cpp native/src/Overlay.cpp native/src/DDSTextureLoader11.cpp native/src/MaterialScene.cpp native/src/NightVisionGlowField.cpp native/src/SceneStudy.cpp; do \
	    obj="$(BUILD)/shader-check/$$(basename "$${src%.cpp}").obj"; \
	    clang-cl "$${flags[@]}" /c "$$src" "/Fo$$obj"; objects+=("$$obj"); \
	  done; \
	  link="$$(rustc --print target-libdir)/../bin/rust-lld"; \
	  "$$link" -flavor link /subsystem:console /out:$(BUILD)/shader-check/check_shader_d3d.exe \
	    "/libpath:$(TOOLCHAIN)/xwin/crt/lib/x86_64" \
	    "/libpath:$(TOOLCHAIN)/xwin/sdk/lib/um/x86_64" \
	    "/libpath:$(TOOLCHAIN)/xwin/sdk/lib/ucrt/x86_64" "$${objects[@]}" \
	    d3d11.lib d3dcompiler.lib dxgi.lib dxguid.lib user32.lib advapi32.lib shell32.lib; \
	  cp "$(D3DCOMPILER)" "$(BUILD)/shader-check/d3dcompiler_47.dll"; \
	  WINEDLLOVERRIDES=d3dcompiler_47=n WINEDEBUG="$${WINEDEBUG:--all}" wine $(BUILD)/shader-check/check_shader_d3d.exe $(SHADER_CHECK_ARGS)

# Production scene capture + real HLSL against synthetic directional radiance.
check-material-lighting: check-shaders
	@set -euo pipefail; \
	  flags=(--target=x86_64-pc-windows-msvc /std:c++latest /MT /EHsc /O2 /W3 /DNOMINMAX /DWIN32_LEAN_AND_MEAN -Wno-msvc-not-found -Wno-pragma-pack -Wno-unknown-pragmas); \
	  for dir in crt/include sdk/include/ucrt sdk/include/um sdk/include/shared sdk/include/winrt; do flags+=(/imsvc "$(TOOLCHAIN)/xwin/$$dir"); done; \
	  clang-cl "$${flags[@]}" /c tests/check_material_lighting_d3d.cpp /Fo$(BUILD)/shader-check/check_material_lighting_d3d.obj; \
	  link="$$(rustc --print target-libdir)/../bin/rust-lld"; \
	  "$$link" -flavor link /subsystem:console /out:$(BUILD)/shader-check/check_material_lighting_d3d.exe \
	    "/libpath:$(TOOLCHAIN)/xwin/crt/lib/x86_64" "/libpath:$(TOOLCHAIN)/xwin/sdk/lib/um/x86_64" "/libpath:$(TOOLCHAIN)/xwin/sdk/lib/ucrt/x86_64" \
	    $(BUILD)/shader-check/check_material_lighting_d3d.obj $(BUILD)/shader-check/MaterialScene.obj \
	    d3d11.lib d3dcompiler.lib dxgi.lib dxguid.lib user32.lib advapi32.lib; \
	  WINEDLLOVERRIDES=d3dcompiler_47=n WINEDEBUG="$${WINEDEBUG:--all}" wine $(BUILD)/shader-check/check_material_lighting_d3d.exe

check-shaders-d3d: check-shaders

.PHONY: check-nv-glow
check-nv-glow:
	$(MAKE) check-shaders SHADER_CHECK_ARGS=--nv-glow-study

package: test native pex licenses check-shaders
	$(PYTHON) tests/check_release.py --version "$(VERSION)" --source-url "$(SOURCE_URL)"
	@test -n "$(SEVENZ)" || { echo 'error: 7z not found'; exit 1; }
	@set -euo pipefail; \
	  stage=$$(mktemp -d "$(BUILD)/package-stage.XXXXXX"); \
	  archive=$$(mktemp "$(abspath $(BUILD))/.package.XXXXXX.zip"); \
	  trap 'rm -rf "$$stage"; rm -f "$$archive"' EXIT; \
	  rm -f "$$archive"; \
	  mkdir -p "$$stage/Data/F4SE/Plugins/NativeOverlays" \
	           "$$stage/Data/Scripts/Source" "$$stage/Data/NativeOverlays/glass-fx" \
	           "$$stage/Data/NativeOverlays/_framework/rain"; \
	  cp native/build/NativeOverlays.dll "$$stage/Data/F4SE/Plugins/"; \
	  cp native/src/shaders/layer.hlsl config/settings.json \
	     $(BUILD)/runtime/Data/F4SE/Plugins/NativeOverlays/LICENSES.txt \
	     "$$stage/Data/F4SE/Plugins/NativeOverlays/"; \
	  cp $(PEX) "$$stage/Data/Scripts/"; \
	  cp $(PSC) "$$stage/Data/Scripts/Source/"; \
	  cp Data/NativeOverlays/glass-fx/toadstorm-droplets.dds \
	     Data/NativeOverlays/glass-fx/toadstorm-rivulets.dds \
	     "$$stage/Data/NativeOverlays/glass-fx/"; \
	  cp Data/NativeOverlays/glass-fx/toadstorm-droplets.dds "$$stage/Data/NativeOverlays/_framework/rain/droplets.dds"; \
	  cp Data/NativeOverlays/glass-fx/toadstorm-rivulets.dds "$$stage/Data/NativeOverlays/_framework/rain/rivulets.dds"; \
	  (cd "$$stage" && "$(SEVENZ)" a -tzip -mx=9 -bd "$$archive" Data >/dev/null); \
	  $(PYTHON) tests/check_release.py --version "$(VERSION)" \
	    --source-url "$(SOURCE_URL)" --archive "$$archive"; \
	  mv -f "$$archive" "$(abspath $(ARCHIVE))"; \
	  echo "created $(ARCHIVE)"; sha256sum "$(ARCHIVE)"

# No automatic game installation/uninstallation: consumers own their content.
clean:
	rm -rf $(BUILD)
	$(MAKE) -C native clean
