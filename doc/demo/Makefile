# Optional demo production. Invoke from the repository root.
.DEFAULT_GOAL := help
.NOTPARALLEL:
platform := $(shell uname -s | tr A-Z a-z)-$(shell uname -m)
export BUNDLE_GEMFILE ?= $(abspath test/Gemfile)
export TOJI_CLI ?= $(abspath .local/var/$(platform)/cpp/build/native/toji)
samples := dolor minim culpa magna nulla lorem ipsum

.PHONY: help remake install $(samples)
help:
	@echo "Select a sample ($(samples)), remake, or install."

remake: $(samples)

install $(samples):
	bundle exec doc/demo/build.rb $@
