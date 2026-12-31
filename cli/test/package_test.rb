# frozen_string_literal: true

require "minitest/autorun"

require_relative "../../tools/package"

module Toji
  class PackageTest < Minitest::Test
    def test_wasm_requires_matching_build_provenance
      Dir.mktmpdir("wasm-", Toji.workspace("tmp/test/package").to_s) do |directory|
        build = Pathname(directory).join("build")
        build.mkpath
        build.join("processor.mjs").write("WASM loader")
        build.join("processor.wasm").binwrite("\0asm")
        destination = Pathname(directory).join("wasm")

        error = assert_raises(RuntimeError) do
          Package.install(destination) { |package| Package.wasm_files(build, package, "2.0.0") }
        end

        assert_match(/provenance is missing/, error.message)

        build.join("processor-provenance.json").write(
          JSON.generate(
            blood: "1.0.0",
            files: {
              "processor.mjs" => Digest::SHA256.hexdigest("WASM loader"),
              "processor.wasm" => Digest::SHA256.hexdigest("\0asm")
            }
          )
        )
        error = assert_raises(RuntimeError) do
          Package.install(destination) { |package| Package.wasm_files(build, package, "2.0.0") }
        end

        assert_match(/different Blood version/, error.message)

        Package.install(destination) { |package| Package.wasm_files(build, package, "1.0.0") }
        build.join("processor.wasm").binwrite("Different WASM module")
        error = assert_raises(RuntimeError) do
          Package.install(destination) { |package| Package.wasm_files(build, package, "1.0.0") }
        end

        assert_match(/files differ from their build provenance/, error.message)
        assert_equal("\0asm", destination.join("processor.wasm").binread)
      end
    end

    def test_install_replaces_stale_members_and_keeps_failed_output
      Dir.mktmpdir("install-", Toji.workspace("tmp/test/package").to_s) do |directory|
        destination = Pathname(directory).join("package")
        destination.mkpath
        destination.join("obsolete.txt").write("Old package")
        Package.install(destination) { |package| package.join("toji").binwrite("New package") }
        assert_equal(["toji"], destination.children.map { |path| path.basename.to_s })
        assert_raises(RuntimeError) do
          Package.install(destination) do |package|
            package.join("partial").write("Incomplete package")
            raise "Copy failed"
          end
        end

        assert_equal(["toji"], destination.children.map { |path| path.basename.to_s })
        assert_equal("New package", destination.join("toji").binread)
      end
    end

    def test_archive_preserves_binary_content_names_and_modes
      Dir.mktmpdir("archive-", Toji.workspace("tmp/test/package").to_s) do |temporary|
        directory = Pathname(temporary).join("toji-linux-x86_64")
        directory.join("notices").mkpath
        directory.join("toji").binwrite("\x7fELF\x00\xff".b)
        directory.join("toji").chmod(0o755)
        directory.join("notices/license with spaces.txt").write("License.\n")
        archive = Pathname(temporary).join("toji.tar.gz")
        Package.archive(directory, archive)
        entries = {}
        Zlib::GzipReader.open(archive.to_s) do |gzip|
          Gem::Package::TarReader.new(gzip) do |tar|
            tar.each { |entry| entries[entry.full_name] = [entry.header.mode, entry.file? ? entry.read : nil] }
          end
        end

        assert_equal(
          %w[
            toji-linux-x86_64
            toji-linux-x86_64/toji
            toji-linux-x86_64/notices
            toji-linux-x86_64/notices/license\ with\ spaces.txt
          ]
            .sort,
          entries.keys.sort
        )
        assert_equal([0o755, "\x7fELF\x00\xff".b], entries["toji-linux-x86_64/toji"])
        assert_equal("License.\n", entries["toji-linux-x86_64/notices/license with spaces.txt"][1])
      end
    end

    def test_archive_is_deterministic_and_preserves_existing_destination_on_failure
      Dir.mktmpdir("archive-atomic-", Toji.workspace("tmp/test/package").to_s) do |temporary|
        directory = Pathname(temporary).join("toji-linux-x86_64")
        directory.join("notices").mkpath
        directory.join("b.txt").write("second\n")
        directory.join("a.txt").write("first\n")
        first = Pathname(temporary).join("first.tar.gz")
        second = Pathname(temporary).join("second.tar.gz")
        require "rubygems/package"
        require "zlib"

        Package.archive(directory, first)
        Package.archive(directory, second)
        assert_equal(first.binread, second.binread)

        expected_mtime = Integer(ENV.fetch("SOURCE_DATE_EPOCH", "0"))
        Zlib::GzipReader.open(first) do |gz|
          assert_equal(expected_mtime, gz.mtime.to_i)
          Gem::Package::TarReader.new(gz) do |tar|
            tar.each { |entry| assert_equal(expected_mtime, entry.header.mtime) }
          end
        end

        original = first.binread
        File.symlink("a.txt", directory.join("unsupported"))
        assert_raises(RuntimeError) { Package.archive(directory, first) }
        assert_equal(original, first.binread)
        assert_empty(Pathname(temporary).glob(".first.tar.gz.*"))
      end
    end
  end
end
