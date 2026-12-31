# Blood owns the PDF engine. Make builds the native host and packages both adapters.
.DEFAULT_GOAL := native
.DELETE_ON_ERROR:

platform := $(shell uname -s | tr A-Z a-z)-$(shell uname -m)
root := .local/var/$(platform)/cpp/build
work := $(root)/workspace
wasm := $(root)/wasm
vein_revision := 3294f2b5f1a441799e11498929d508994f7d6215
pinned := .local/src/vein-$(vein_revision)
TOJI_VEIN_SOURCE ?= $(pinned)
TOJI_IMPRINTER ?= ON
BLOOD ?= blood
blood_cmd = $(if $(filter /%,$(BLOOD)),$(BLOOD),$(if $(findstring /,$(BLOOD)),$(abspath $(BLOOD)),$(BLOOD)))
PKG_CONFIG ?= pkg-config
ifeq ($(origin CXX),default)
CXX := clang++
endif
mode ?= native
build := $(root)/$(mode)$(if $(filter OFF,$(TOJI_IMPRINTER)),-core)
ifeq ($(mode),native)
TOJI_CLI ?= $(abspath $(build)/toji)
else
override TOJI_CLI := $(abspath $(build)/toji)
endif
TOJI_WASM ?= $(abspath $(wasm)/processor.mjs)
export TOJI_WASM

.PHONY: native sanitize wasm fetch test-blood FORCE
native: $(build)/toji

sanitize:
	$(MAKE) mode=sanitize native

ifeq ($(TOJI_VEIN_SOURCE),$(pinned))
.PHONY: check-vein
$(work)/inputs: check-vein
check-vein:
	@if test ! -d $(pinned); then \
		git clone --no-checkout https://github.com/elifba/vein.git $(pinned) && \
		git -C $(pinned) checkout --detach $(vein_revision); \
	fi
	@test "$$(git -C $(pinned) rev-parse HEAD)" = "$(vein_revision)" && \
		test -z "$$(git -C $(pinned) status --porcelain)" || \
		{ echo "Expected a clean checkout of Vein $(vein_revision) in $(pinned)." >&2; exit 1; }
endif

$(work)/inputs: FORCE
	@lib/engine/workspace.sh "$(root)" "$(TOJI_VEIN_SOURCE)"

$(root)/package.lock: $(work)/inputs
	@test -f $@ || cp "$(work)/package.lock" $@

fetch: $(root)/dependencies
$(root)/dependencies: $(root)/package.lock $(if $(filter fetch,$(MAKECMDGOALS)),FORCE) | $(work)/inputs
	cd $(work) && $(blood_cmd) pkg fetch
	cmp "$(TOJI_VEIN_SOURCE)/package.lock" $(work)/package.lock
	@touch $@

test-blood: $(root)/dependencies
	cd $(work) && $(blood_cmd) check --frozen
	cd $(work) && $(blood_cmd) lint --frozen
	cd $(work) && $(blood_cmd) test --frozen --engine native

engine := $(blood_cmd) build engine.main --frozen --release --opt 3
$(build)/libengine.a: $(work)/inputs Makefile $(if $(wildcard $(build)/engine.h),,FORCE) | $(root)/dependencies
	@mkdir -p $(@D)
	cd $(work) && $(engine) --emit staticlib -o "$(abspath $@)" --emit-header "$(abspath $(@D))/engine.h"
	@test -s $@ && test -s $(@D)/engine.h && touch $@ $(@D)/engine.h

$(build)/engine.h: $(build)/libengine.a
	@test -s $@

wasm: $(wasm)/processor-provenance.json

blood_version = $(shell sed -n 's/^ *toolchain: *"\([0-9.]*\)".*/\1/p' "$(TOJI_VEIN_SOURCE)/workspace.blood")

$(wasm)/processor.wasm: $(work)/inputs Makefile | $(root)/dependencies
	@set -e; mkdir -p "$(@D)"; tmp="$(abspath $@).tmp"; \
		trap 'rm -f "$$tmp"' EXIT; \
		(cd "$(work)" && $(engine) --target wasm32-unknown-unknown --emit cdylib --wasm-stack-size 4194304 -o "$$tmp"); \
		mv "$$tmp" "$@"

$(wasm)/processor.mjs: lib/engine/processor.mjs
	@set -e; mkdir -p "$(@D)"; tmp="$@.tmp"; \
		trap 'rm -f "$$tmp"' EXIT; \
		cp "$<" "$$tmp"; \
		mv "$$tmp" "$@"

$(wasm)/processor-provenance.json: $(wasm)/processor.wasm $(wasm)/processor.mjs $(work)/inputs
	@set -e; mkdir -p "$(@D)"; tmp="$@.tmp"; \
		trap 'rm -f "$$tmp"' EXIT; \
		vein="$$(cat "$(work)/vein.sha256")"; \
		mjs="$$(shasum -a 256 "$(wasm)/processor.mjs" | awk '{print $$1}')"; \
		bin="$$(shasum -a 256 "$(wasm)/processor.wasm" | awk '{print $$1}')"; \
		printf '{"blood":"%s","veinSha256":"%s","files":{"processor.mjs":"%s","processor.wasm":"%s"}}\n' \
			'$(blood_version)' "$$vein" "$$mjs" "$$bin" > "$$tmp"; \
		mv "$$tmp" "$@"

host := lib/src/json.cpp lib/src/session.cpp
cli := $(filter-out cli/src/command/imprint.cpp,$(wildcard cli/src/*.cpp cli/src/command/*.cpp))
version_flags = -DTOJI_VERSION=\"$(strip $(shell cat VERSION))\" -DTOJI_BLOOD_VERSION=\"$(blood_version)\" -DTOJI_VEIN_SHA256=\"$(strip $(shell cat $(work)/vein.sha256))\"
cpp := -Icli/src -Ilib/src -I$(build)
flags := -std=c++20 -Wall -Wextra -Wpedantic -Werror -fstack-protector-strong
ifeq ($(mode),sanitize)
flags += -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
link := -fsanitize=address,undefined
else
flags += -O3 -DNDEBUG -D_FORTIFY_SOURCE=2
ifeq ($(shell uname -s),Linux)
link := -Wl,-z,relro,-z,now -Wl,-z,noexecstack
endif
endif
ifeq ($(shell uname -s),Linux)
libs := -ldl
endif
ifeq ($(mode),package)
link += -static-libstdc++ -static-libgcc
endif

ifeq ($(TOJI_IMPRINTER),ON)
svg := cairo librsvg-2.0 libxml-2.0 pangocairo fontconfig
cli += cli/src/command/imprint.cpp
imprinter := lib/src/imprinter.cpp lib/src/imprinter/css.cpp lib/src/imprinter/geometry.cpp lib/src/imprinter/svg.cpp
cpp += -DTOJI_HAS_IMPRINTER=1
hostlib := $(build)/libimprinter.a
headers := $(build)/include/imprinter.hh $(build)/include/processor.hh
else ifeq ($(TOJI_IMPRINTER),OFF)
hostlib = $(call objects,$(host))
else
$(error TOJI_IMPRINTER must be ON or OFF)
endif

sources := $(cli) $(host) $(imprinter)
objects = $(addprefix $(build)/,$(1:.cpp=.o))
-include $(addprefix $(build)/,$(sources:.cpp=.d))

$(build)/include/%.hh: lib/src/%.hh
	@mkdir -p $(@D)
	cp $< $@

$(build)/libimprinter.a: $(call objects,$(imprinter) $(host))
	rm -f $@ && $(AR) rcs $@ $^

$(build)/config: FORCE
	@set -e; mkdir -p "$(@D)"; tmp="$@.tmp"; \
		trap 'rm -f "$$tmp"' EXIT; \
		$(if $(svg),$(PKG_CONFIG) --cflags $(svg),echo) > "$$tmp"; \
		$(if $(svg),$(PKG_CONFIG) --libs $(svg),echo) >> "$$tmp"; \
		printf '%s\n' '$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) $(flags) $(link)' >> "$$tmp"; \
		if cmp -s "$$tmp" "$@"; then rm -f "$$tmp"; else mv "$$tmp" "$@"; fi

compile = $(cpp) $(private_flags) $(CPPFLAGS) $(flags) $(CXXFLAGS) $$(sed -E -n '1{s/(^|[[:space:]])-I/\1-isystem /g;p;}' $(build)/config)
$(build)/cli/src/command/version.o: VERSION $(work)/inputs
$(build)/cli/src/command/version.o: private_flags = $(version_flags)
$(build)/lib/src/session.o $(build)/lib/src/imprinter.o: $(build)/engine.h

$(build)/%.o: %.cpp $(build)/config Makefile
	@mkdir -p $(@D)
	$(CXX) $(compile) -MMD -MP -c $< -o $@

$(build)/toji: $(call objects,$(cli)) $(hostlib) $(build)/libengine.a $(headers)
	$(CXX) $(link) $(LDFLAGS) $(filter %.o %.a,$^) $$(sed -n '2p' $(build)/config) $(libs) -o $@

.PHONY: format format-check lint
format_sources := $(sources) cli/src/command.hh lib/src/json.hh lib/src/processor.hh lib/src/session.hh
ifeq ($(TOJI_IMPRINTER),ON)
format_sources += lib/src/imprinter.hh lib/src/imprinter/css.hh lib/src/imprinter/geometry.hh lib/src/imprinter/internal.hh
endif

format:
	clang-format -i $(format_sources)

format-check:
	clang-format --dry-run --Werror $(format_sources)

lint: $(build)/config $(build)/engine.h
	clang-tidy $(sources) -- $(compile) $(version_flags)

.PHONY: test test-native test-sanitize test-wasm test-cli test-imprinter test-contract test-inspector test-package test-web
test: test-native

native_tests := cli/test/*_test.rb lib/test/contract_*_test.rb lib/test/imprinter_test.rb lib/test/preserve_test.rb
run_tests = TOJI_CLI="$(TOJI_CLI)" bundle exec ruby $(addprefix -r./,$(wildcard $(1))) -e '' -- $(TESTOPTS)

test-native: native
ifeq ($(TOJI_IMPRINTER),OFF)
	@set -e; \
		help="$$("$(TOJI_CLI)" --help)"; \
		if printf '%s\n' "$$help" | grep -qw imprint; then echo "Core build unexpectedly lists imprint" >&2; exit 1; fi; \
		version="$$("$(TOJI_CLI)" --version)"; \
		if printf '%s\n' "$$version" | grep -Eiq 'cairo|librsvg|libxml2|pango|fontconfig'; then echo "Core build unexpectedly lists SVG libraries" >&2; exit 1; fi; \
		if "$(TOJI_CLI)" imprint web/test/fixtures/dolor.pdf >/dev/null 2>&1; then status=0; else status=$$?; fi; \
		test "$$status" -eq 2; \
		"$(TOJI_CLI)" describe web/test/fixtures/dolor.pdf > /dev/null; \
		"$(TOJI_CLI)" verify web/test/fixtures/dolor.pdf > /dev/null; \
		tmp="$$(mktemp -d)"; trap 'rm -rf "$$tmp"' EXIT; \
		printf '[0]\n' > "$$tmp/pages.json"; \
		"$(TOJI_CLI)" extract web/test/fixtures/dolor.pdf --pages "$$tmp/pages.json" --output "$$tmp/out.pdf" > /dev/null
	$(MAKE) test-package
else
	$(call run_tests,$(native_tests))
endif

test-sanitize:
	UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(MAKE) mode=sanitize test-native
	cd $(work) && $(blood_cmd) test --frozen --engine native --asan
	cd $(work) && $(blood_cmd) test --frozen --engine native --ubsan

test-cli: native
	$(call run_tests,cli/test/cli_test.rb cli/test/recipe_test.rb)

test-imprinter: native
	$(call run_tests,lib/test/imprinter_test.rb)

test-contract: native
	$(call run_tests,lib/test/contract_*_test.rb)

test-inspector:
	$(call run_tests,lib/test/preserve_test.rb)

test-package:
	$(call run_tests,cli/test/package_test.rb)

test-web:
	$(call run_tests,web/test/setup_test.rb)

test-wasm: wasm fixtures-parity
	$(call run_tests,lib/test/parity_test.rb)

.PHONY: fixtures-parity fixtures-recipe setup-web package-native package-wasm
fixtures-parity: native
	TOJI_CLI="$(TOJI_CLI)" bundle exec ruby -r ./tools/preserve -r ./lib/test/fixtures \
		-e 'Toji::ParityFixtures.new(Toji.workspace("tmp/test/lib"), ENV.fetch("TOJI_CLI")).build_parity'

fixtures-recipe: native
	bundle exec lib/test/fixtures/build.rb "$(TOJI_CLI)"

setup-web:
	mkdir -p .local/var/js
	cp web/package*.json .local/var/js/
	npm --prefix .local/var/js ci
	rm -rf web/node_modules
	ln -s ../.local/var/js/node_modules web/node_modules

package-native:
	$(MAKE) mode=package TOJI_IMPRINTER=ON TESTOPTS= test-native
	CXX="$(CXX)" bundle exec tools/package.rb native $(root)/package "$$(command -v $(blood_cmd))"

package-wasm: wasm
	bundle exec tools/package.rb wasm $(wasm) "$$(command -v $(blood_cmd))"
