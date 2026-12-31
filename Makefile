# Blood owns the PDF engine. Make builds the native host and packages both adapters.
.DEFAULT_GOAL := native
.DELETE_ON_ERROR:

platform := $(shell uname -s | tr A-Z a-z)-$(shell uname -m)
root := .local/var/$(platform)/cpp/build
work := $(root)/workspace
wasm := $(root)/wasm
vein_revision := a3af040ec84dbc40d8879c758cd20c53bd2964da
pinned := .local/src/vein-$(vein_revision)
TOJI_VEIN_SOURCE ?= $(pinned)
TOJI_IMPRINTER ?= ON
BLOOD ?= blood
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

fetch: $(work)/dependencies
$(work)/dependencies: $(work)/inputs $(if $(filter fetch,$(MAKECMDGOALS)),FORCE)
	cd $(work) && $(BLOOD) pkg fetch
	cmp "$(TOJI_VEIN_SOURCE)/package.lock" $(work)/package.lock
	@touch $@

test-blood: $(work)/dependencies
	cd $(work) && $(BLOOD) check --frozen
	cd $(work) && $(BLOOD) lint --frozen
	cd $(work) && $(BLOOD) test --frozen --engine native

engine := $(BLOOD) build engine.main --frozen --release --opt 3
$(build)/libengine.a: $(work)/inputs Makefile $(if $(wildcard $(build)/engine.h),,FORCE) | $(work)/dependencies
	@mkdir -p $(@D)
	cd $(work) && $(engine) --emit staticlib -o "$(abspath $@)" --emit-header "$(abspath $(@D))/engine.h"
	@test -s $@ && test -s $(@D)/engine.h && touch $@

$(build)/engine.h: $(build)/libengine.a
	@test -s $@

wasm: $(wasm)/processor-provenance.json

ifneq ($(words $(wildcard $(wasm)/processor.mjs $(wasm)/processor.wasm)),2)
$(wasm)/processor-provenance.json: FORCE
endif
$(wasm)/processor-provenance.json: $(work)/inputs Makefile lib/engine/processor.mjs | $(work)/dependencies
	@mkdir -p $(@D)
	cd $(work) && $(engine) --target wasm32-unknown-unknown --emit cdylib --wasm-stack-size 4194304 -o "$(abspath $(wasm))/processor.wasm"
	cp lib/engine/processor.mjs $(@D)/
	@cd $(@D) && printf '{"blood":"%s","veinSha256":"%s","files":{"processor.mjs":"%s","processor.wasm":"%s"}}\n' \
		'$(blood_version)' "$$(cat ../workspace/vein.sha256)" \
		"$$(shasum -a 256 processor.mjs | cut -c1-64)" "$$(shasum -a 256 processor.wasm | cut -c1-64)" > $(@F)

blood_version = $(shell sed -n 's/^ *toolchain: *"\([0-9.]*\)".*/\1/p' "$(TOJI_VEIN_SOURCE)/workspace.blood")
host := lib/src/json.cpp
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
imprinter := lib/src/imprinter.cpp lib/src/imprinter/svg.cpp
cpp += -DTOJI_HAS_IMPRINTER=1
hostlib := $(build)/libimprinter.a
headers := $(build)/include/imprinter.hh $(build)/include/processor.hh
else ifeq ($(TOJI_IMPRINTER),OFF)
hostlib := $(build)/lib/src/json.o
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
	$(AR) rcs $@ $^

$(build)/config: FORCE
	@mkdir -p $(@D)
	@$(if $(svg),$(PKG_CONFIG) --cflags $(svg),echo) > $@.tmp
	@$(if $(svg),$(PKG_CONFIG) --libs $(svg),echo) >> $@.tmp
	@echo '$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) $(flags) $(link)' >> $@.tmp
	@if cmp -s $@.tmp $@; then rm $@.tmp; else mv $@.tmp $@; fi

compile = $(cpp) $(private_flags) $(CPPFLAGS) $(flags) $(CXXFLAGS) $$(sed -n '1{s/-I/-isystem /g;p;}' $(build)/config)
$(build)/cli/src/command/version.o: VERSION $(work)/inputs
$(build)/cli/src/command/version.o: private_flags = $(version_flags)
$(build)/cli/src/session.o $(build)/lib/src/imprinter.o: $(build)/engine.h

$(build)/%.o: %.cpp $(build)/config Makefile
	@mkdir -p $(@D)
	$(CXX) $(compile) -MMD -MP -c $< -o $@

$(build)/toji: $(call objects,$(cli)) $(hostlib) $(build)/libengine.a $(headers)
	$(CXX) $(link) $(LDFLAGS) $(filter %.o %.a,$^) $$(sed -n '2p' $(build)/config) $(libs) -o $@

.PHONY: format format-check lint
format_sources := $(sources) cli/src/command.hh cli/src/session.hh lib/src/json.hh lib/src/processor.hh
ifeq ($(TOJI_IMPRINTER),ON)
format_sources += lib/src/imprinter.hh lib/src/imprinter/internal.hh
endif

format:
	clang-format -i $(format_sources)

format-check:
	clang-format --dry-run --Werror $(format_sources)

lint: $(build)/config $(build)/engine.h
	clang-tidy $(sources) -- $(compile) $(version_flags)

.PHONY: test test-native test-sanitize test-wasm test-cli test-imprinter test-contract test-inspector test-package test-web
test: test-native

# Isolate the QPDF comparison boundary from the Blood host.
.PHONY: test-legacy
test-legacy:
	@mkdir -p $(build)/legacy
	@$(PKG_CONFIG) --exact-version=12.4.3 libqpdf
	$(CXX) $(flags) $(CPPFLAGS) $(CXXFLAGS) -Ilib/src lib/src/contract.cpp lib/src/content.cpp \
		lib/src/processor.cpp lib/src/processor/*.cpp lib/src/recipe.cpp lib/src/wasm.cpp lib/test/wasm_test.cpp \
		$$($(PKG_CONFIG) --cflags --libs libqpdf zlib) $(LDFLAGS) -o $(build)/legacy/wasm_test
	$(build)/legacy/wasm_test

native_tests := cli/test/*_test.rb lib/test/contract_*_test.rb lib/test/imprinter_test.rb lib/test/preserve_test.rb
run_tests = TOJI_CLI="$(TOJI_CLI)" bundle exec ruby $(addprefix -r./,$(wildcard $(1))) -e '' -- $(TESTOPTS)

test-native: native
ifeq ($(TOJI_IMPRINTER),OFF)
	"$(TOJI_CLI)" --version
	"$(TOJI_CLI)" describe web/test/fixtures/dolor.pdf > /dev/null
	$(MAKE) test-package
else
	$(call run_tests,$(native_tests))
endif

test-sanitize:
	UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(MAKE) mode=sanitize test-native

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
	bundle exec tools/package.rb native $(root)/package "$$(command -v $(BLOOD))"

package-wasm: wasm
	bundle exec tools/package.rb wasm $(wasm) "$$(command -v $(BLOOD))"
