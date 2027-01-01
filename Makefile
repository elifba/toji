# Blood owns the PDF engine. Make builds the native host and packages both adapters.
.DEFAULT_GOAL := native
.DELETE_ON_ERROR:

platform := $(shell uname -s | tr A-Z a-z)-$(shell uname -m)
root := .local/var/$(platform)/cpp/build
work := $(root)/workspace
wasm := $(root)/wasm
inspector := $(root)/preserve
export TOJI_PRESERVE := $(abspath $(inspector)/preserve)
export BUNDLE_GEMFILE := $(abspath test/Gemfile)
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
ifeq ($(TOJI_IMPRINTER),ON)
native: $(build)/toji $(build)/libimprinter.a $(build)/libengine.a $(headers)
else
native: $(build)/toji
endif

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
	@lib/workspace.sh "$(root)" "$(TOJI_VEIN_SOURCE)"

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

engine := $(blood_cmd) build session.main --frozen --release --opt 3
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

$(wasm)/processor.mjs: lib/wasm/processor.mjs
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

host := lib/native/json.cpp lib/native/session.cpp
cpp := -Ilib/native -Ilib/svg -I$(build)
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
cli_entry := cli/svg/entry.cpp lib/svg/abi.cpp
imprinter := lib/svg/imprinter.cpp lib/svg/css.cpp lib/svg/geometry.cpp lib/svg/instancing.cpp lib/svg/render.cpp
cpp += -DTOJI_HAS_IMPRINTER=1
headers := $(build)/include/imprinter.hh $(build)/include/processor.hh
else ifeq ($(TOJI_IMPRINTER),OFF)
else
$(error TOJI_IMPRINTER must be ON or OFF)
endif

sources := $(cli_entry) $(host) $(imprinter)
objects = $(addprefix $(build)/,$(1:.cpp=.o))
-include $(addprefix $(build)/,$(sources:.cpp=.d))

$(build)/include/processor.hh: lib/native/processor.hh
	@mkdir -p $(@D)
	cp $< $@

$(build)/include/imprinter.hh: lib/svg/imprinter.hh
	@mkdir -p $(@D)
	cp $< $@

$(build)/libimprinter.a: $(call objects,$(imprinter) $(host))
	rm -f $@ && $(AR) rcs $@ $^

$(build)/libcli.a: $(work)/inputs Makefile $(if $(wildcard $(build)/cli.h),,FORCE) | $(root)/dependencies
	@mkdir -p $(@D)
	cd $(work) && $(blood_cmd) build cli_svg.main --frozen --release --opt 3 --emit staticlib -o "$(abspath $@)" --emit-header "$(abspath $(@D))/cli.h"
	@test -s $@ && test -s $(@D)/cli.h && touch $@ $(@D)/cli.h

$(build)/cli.h: $(build)/libcli.a
	@test -s $@

$(build)/config: FORCE
	@set -e; mkdir -p "$(@D)"; tmp="$@.tmp"; \
		trap 'rm -f "$$tmp"' EXIT; \
		$(if $(svg),$(PKG_CONFIG) --cflags $(svg),echo) > "$$tmp"; \
		$(if $(svg),$(PKG_CONFIG) --libs $(svg),echo) >> "$$tmp"; \
		printf '%s\n' '$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) $(flags) $(link)' >> "$$tmp"; \
		if cmp -s "$$tmp" "$@"; then rm -f "$$tmp"; else mv "$$tmp" "$@"; fi

compile = $(cpp) $(CPPFLAGS) $(flags) $(CXXFLAGS) $$(sed -E -n '1{s/(^|[[:space:]])-I/\1-isystem /g;p;}' $(build)/config)
$(build)/lib/native/session.o: $(build)/engine.h
$(build)/cli/svg/entry.o: $(build)/cli.h

$(build)/%.o: %.cpp $(build)/config Makefile
	@mkdir -p $(@D)
	$(CXX) $(compile) -MMD -MP -c $< -o $@

ifeq ($(TOJI_IMPRINTER),OFF)
$(build)/toji: $(work)/inputs Makefile | $(root)/dependencies
	@mkdir -p $(@D)
	cd $(work) && $(blood_cmd) build cli_core.main --frozen --release --opt 3 -o "$(abspath $@)"
	@test -s $@
else
$(build)/toji: $(call objects,$(cli_entry) $(imprinter) lib/native/json.cpp) $(build)/libcli.a
	$(CXX) $(link) $(LDFLAGS) $(filter %.o,$(call objects,$(cli_entry) $(imprinter) lib/native/json.cpp)) $(build)/libcli.a $$(sed -n '2p' $(build)/config) $(libs) -o $@
endif

.PHONY: format format-check lint
format_sources := test/preserve/contents.cpp $(sources) lib/native/json.hh lib/native/processor.hh lib/native/session.hh
ifeq ($(TOJI_IMPRINTER),ON)
format_sources += lib/svg/imprinter.hh lib/svg/css.hh lib/svg/geometry.hh lib/svg/instancing.hh lib/svg/render.hh
endif

format:
	clang-format -i $(format_sources)

format-check:
	clang-format --dry-run --Werror $(format_sources)

tidy := $(addprefix lint-,$(sources))
.PHONY: $(tidy)
lint: $(tidy)
	clang-tidy test/preserve/contents.cpp -- -std=c++20 $(qpdf_flags)

$(tidy): lint-%: % $(build)/config $(build)/engine.h $(if $(filter ON,$(TOJI_IMPRINTER)),$(build)/cli.h)
	clang-tidy $< -- $(compile)

.PHONY: test test-native test-sanitize test-wasm test-cli test-imprinter test-contract test-inspector test-package test-web
test: test-blood test-inspector test-package

.PHONY: inspector
inspector: $(inspector)/preserve

qpdf_flags = $$($(PKG_CONFIG) --cflags libqpdf | sed -E 's/(^|[[:space:]])-I/\1-isystem /g')
$(inspector)/contents.o: test/preserve/contents.cpp Makefile
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) -std=c++20 -Wall -Wextra -Wpedantic -Werror -O2 $(CXXFLAGS) $(qpdf_flags) -c $< -o $@

$(inspector)/preserve: $(inspector)/contents.o test/preserve/main.blood test/preserve/package.blood
	$(AR) rcs $(@D)/libinspect.a $<
	cp test/preserve/main.blood $(@D)/
	@set -e; qpdf_libdir="$$($(PKG_CONFIG) --variable=libdir libqpdf)"; \
		if [ -n "$$qpdf_libdir" ]; then \
			sed "s|@QPDF_LIBDIR@|$$qpdf_libdir|g" test/preserve/package.blood > $(@D)/package.blood; \
		else \
			grep -v '@QPDF_LIBDIR@' test/preserve/package.blood > $(@D)/package.blood; \
		fi
	cd $(@D) && $(blood_cmd) build --frozen --release -o ./preserve

native_tests := test/cli/*_test.rb test/contract/*_test.rb test/imprinter_test.rb
run_tests = TOJI_CLI="$(TOJI_CLI)" bundle exec ruby $(addprefix -r./,$(wildcard $(1))) -e '' -- $(TESTOPTS)

test-native: native
ifeq ($(TOJI_IMPRINTER),OFF)
	@set -e; \
		help="$$("$(TOJI_CLI)" --help)"; \
		if printf '%s\n' "$$help" | grep -qw imprint; then echo "Core build unexpectedly lists imprint" >&2; exit 1; fi; \
		version="$$("$(TOJI_CLI)" --version)"; \
		if printf '%s\n' "$$version" | grep -Eiq 'cairo|librsvg|libxml|pango|fontconfig'; then echo "Core build unexpectedly lists SVG libraries" >&2; exit 1; fi; \
		if "$(TOJI_CLI)" imprint web/demos/dolor.pdf >/dev/null 2>&1; then status=0; else status=$$?; fi; \
		test "$$status" -eq 2; \
		"$(TOJI_CLI)" describe web/demos/dolor.pdf > /dev/null; \
		"$(TOJI_CLI)" profiles web/demos/dolor.pdf > /dev/null; \
		"$(TOJI_CLI)" verify web/demos/dolor.pdf > /dev/null; \
		tmp="$$(mktemp -d)"; trap 'rm -rf "$$tmp"' EXIT; \
		printf '[0]\n' > "$$tmp/pages.json"; \
		"$(TOJI_CLI)" extract web/demos/dolor.pdf --pages "$$tmp/pages.json" --output "$$tmp/out.pdf" > /dev/null; \
		printf '{}\n' > "$$tmp/empty.json"; \
		"$(TOJI_CLI)" style web/demos/dolor.pdf --overrides "$$tmp/empty.json" --output "$$tmp/styled.pdf" > /dev/null; \
		"$(TOJI_CLI)" reset web/demos/dolor.pdf --output "$$tmp/reset.pdf" > /dev/null; \
		printf '{"book":"web/demos/dolor.pdf"}\n' > "$$tmp/inputs.json"; \
		printf '{"version":1,"sources":{"s":{"input":"book","overrides":{}}},"parts":[{"pages":[{"source":"s","page":0}]}]}\n' > "$$tmp/plan.json"; \
		"$(TOJI_CLI)" compose "$$tmp/plan.json" --inputs "$$tmp/inputs.json" --output "$$tmp/composed.pdf" > /dev/null; \
		printf '{"version":1,"inputs":{"book":{}},"sources":{"s":{"input":"book"}},"parts":[{"pages":[{"source":"s","page":0}]}]}\n' > "$$tmp/recipe.json"; \
		"$(TOJI_CLI)" resolve "$$tmp/recipe.json" --inputs "$$tmp/inputs.json" --force > /dev/null; \
		"$(TOJI_CLI)" apply "$$tmp/recipe.json" --inputs "$$tmp/inputs.json" --force --output "$$tmp/applied.pdf" > /dev/null; \
		"$(TOJI_CLI)" align "$$tmp/recipe.json" --inputs "$$tmp/inputs.json" --force --output "$$tmp/aligned.json" > /dev/null; \
		if "$(TOJI_CLI)" --version >&- 2>"$$tmp/stdout.err"; then status=0; else status=$$?; fi; \
		test "$$status" -eq 2 && grep -q 'Cannot write stdout' "$$tmp/stdout.err"; \
		node --input-type=module -e 'import assert from "node:assert/strict"; import { spawn } from "node:child_process"; const cli = process.argv[1]; for (const sig of ["SIGINT", "SIGTERM"]) { const child = spawn(cli, ["verify", "-"], { stdio: ["pipe", "pipe", "pipe"] }); let err = ""; child.stderr.on("data", (d) => { err += d; }); child.stdin.on("error", () => {}); const header = Buffer.from("%PDF-1.7\n"); const chunk = Buffer.alloc(64 * 1024, 0x25); chunk[chunk.length - 1] = 0x0a; child.stdin.write(header); let written = 0; while (written < 2 * 1024 * 1024) { if (!child.stdin.write(chunk)) { await new Promise((r) => child.stdin.once("drain", r)); break; } written += chunk.length; } child.kill(sig); const [code] = await new Promise((r) => child.once("close", (c) => r([c]))); assert.equal(code, 130, `${sig}: ${code} ${err}`); assert.match(err, /Operation cancelled/); }' "$(TOJI_CLI)"
else
test-native: test-inspector test-package
	$(call run_tests,$(native_tests))
endif

test-sanitize:
	UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(MAKE) mode=sanitize test-native
	cd $(work) && $(blood_cmd) test --frozen --engine native --asan
	cd $(work) && UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(blood_cmd) test --frozen --engine native --ubsan

test-cli: native inspector
	$(call run_tests,test/cli/commands_test.rb test/cli/recipe_test.rb)

test-imprinter: native inspector
	$(call run_tests,test/imprinter_test.rb)

test-contract: native inspector
	$(call run_tests,test/contract/*_test.rb)

test-inspector: native inspector
	cd $(inspector) && $(blood_cmd) check --frozen
	cd $(inspector) && $(blood_cmd) lint --frozen
	cd $(inspector) && $(blood_cmd) test --frozen --engine native
	TOJI_CLI="$(TOJI_CLI)" node --test test/preserve/preserve.test.mjs

test-package:
	node --test test/package.test.mjs

test-web:
	node --test web/test/unit/setup.test.ts

ifeq ($(TOJI_WASM),$(abspath $(wasm)/processor.mjs))
test-wasm: wasm
endif
test-wasm: fixtures-parity inspector
	$(call run_tests,test/parity/parity_test.rb)

.PHONY: fixtures-parity fixtures-recipe setup-web package-native package-wasm
fixtures-parity: native
	TOJI_CLI="$(TOJI_CLI)" bundle exec ruby -r ./test/support -r ./test/contract/fixtures \
		-e 'Toji::ParityFixtures.new(Toji.workspace("tmp/test/lib"), ENV.fetch("TOJI_CLI")).build_parity'

fixtures-recipe: native
	test/fixtures/build.mjs "$(TOJI_CLI)"

setup-web:
	mkdir -p .local/var/js
	cp web/package*.json .local/var/js/
	npm --prefix .local/var/js ci
	rm -rf web/node_modules
	ln -s ../.local/var/js/node_modules web/node_modules

package-native:
	$(MAKE) mode=package TOJI_IMPRINTER=ON TESTOPTS= test-native
	lib/package.mjs native $(root)/package "$$(command -v $(blood_cmd))" $(CXX)

package-wasm: wasm
	lib/package.mjs wasm $(wasm) "$$(command -v $(blood_cmd))"
