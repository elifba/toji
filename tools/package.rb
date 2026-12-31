#!/usr/bin/env ruby
# frozen_string_literal: true

require "find"
require "rubygems/package"
require "shellwords"
require_relative "support"

module Toji
  module Package
    module_function

    def install(destination)
      destination = Pathname(destination)
      destination.parent.mkpath
      Dir.mktmpdir(".#{destination.basename}-", destination.parent.to_s) do |directory|
        package = Pathname(directory).join(destination.basename)
        package.mkpath
        yield package
        backup = nil
        if destination.exist? || File.symlink?(destination.to_s)
          backup = destination.parent.join(".#{destination.basename}.backup.#{Process.pid}")
          FileUtils.rm_rf(backup)
          File.rename(destination.to_s, backup.to_s)
        end
        begin
          File.rename(package.to_s, destination.to_s)
        rescue Exception
          File.rename(backup.to_s, destination.to_s) if backup && File.exist?(backup.to_s) && !destination.exist?
          raise
        end
        FileUtils.rm_rf(backup) if backup
      end

      destination
    end

    def archive(directory, destination)
      destination.parent.mkpath
      temporary = Dir::Tmpname.create([".#{destination.basename}.", ".tmp"], destination.parent.to_s) {}
      previous_epoch = ENV["SOURCE_DATE_EPOCH"]
      epoch = previous_epoch.to_s.empty? ? 0 : Integer(previous_epoch)
      ENV["SOURCE_DATE_EPOCH"] = epoch.to_s
      installed = false
      begin
        File.open(temporary, File::WRONLY | File::CREAT | File::EXCL | File::BINARY, 0o644) do |io|
          Zlib::GzipWriter.wrap(io) do |gzip|
            gzip.mtime = epoch
            Gem::Package::TarWriter.new(gzip) do |tar|
              Find.find(directory.to_s).to_a.sort.each do |path|
                name = Pathname(path).relative_path_from(directory.parent).to_s
                stat = File.lstat(path)
                mode = stat.mode & 0o7777
                if stat.directory?
                  tar.mkdir(name, mode)
                elsif stat.file?
                  tar.add_file_simple(name, mode, stat.size) do |entry|
                    File.open(path, "rb") { |file| IO.copy_stream(file, entry) }
                  end
                else
                  raise "Unsupported package member: #{path}"
                end
              end
            end
          end
        end
        File.rename(temporary, destination.to_s)
        installed = true
      ensure
        FileUtils.rm_f(temporary) unless installed
        ENV["SOURCE_DATE_EPOCH"] = previous_epoch
      end

      destination
    end

    def wasm_files(build, package, blood_version)
      record = build.join("processor-provenance.json")
      raise "WASM build provenance is missing. Rebuild WASM." unless record.file?

      provenance = JSON.parse(record.read)
      unless provenance.fetch("blood") == blood_version
        raise "WASM build uses a different Blood version. Rebuild with Blood #{blood_version}."
      end

      digests = %w[processor.mjs processor.wasm].to_h do |name|
        FileUtils.cp(build.join(name), package.join(name))
        [name, Digest::SHA256.file(package.join(name)).hexdigest]
      end

      raise "WASM files differ from their build provenance. Rebuild WASM." unless provenance.fetch("files") == digests

      provenance
    end

    def blood_distribution(compiler, version)
      real_parent = Pathname(compiler).realpath.parent
      candidates = [
        real_parent.parent.parent.join("toolchains", "v#{version}"),
        Pathname(compiler).expand_path.parent.parent.join("toolchains", "v#{version}"),
        real_parent
      ]
      candidates.find { |dir| dir.join("LICENSE").file? && dir.join("THIRD-PARTY-NOTICES.md").file? } || real_parent
    end

    def publish(kind, build, compiler)
      native = kind == "native"
      raise "Expected native or wasm" unless native || kind == "wasm"
      if native && !RUBY_PLATFORM.match?(/x86_64-linux/)
        raise "This development bundle supports Linux x86_64 only."
      end

      work = build.parent.join("workspace")
      version = Toji.run(compiler, "--version", chdir: work).split.fetch(1)
      vein = work.join("vein.sha256").read.strip
      output = Toji.workspace("var/package").join(native ? "toji-linux-x86_64" : "wasm")
      install(output) do |destination|
        if native
          executable = build.join("toji")
          info = JSON.parse(Toji.run(executable, "--version"))
          direct = Toji.run("readelf", "-d", executable)
          needed = direct.lines.grep(/\(NEEDED\)/).join
          %w[libz. libstdc++ libgcc_s].each do |name|
            raise "Unexpected dynamic dependency: #{name}" if needed.include?(name)
          end
          FileUtils.cp(executable, destination, preserve: true)
          info["files"] = {"toji" => Digest::SHA256.file(destination.join("toji")).hexdigest}
          info["platform"] = Toji.run("uname", "-srm").strip
          info["dependencies"] = Toji.run("ldd", executable)
          info["directDependencies"] = direct
          info["compiler"] = Toji.run(*Shellwords.split(ENV.fetch("CXX", "clang++")), "--version").lines.first.strip
          destination.join("README.md").write(<<~MARKDOWN)
            # Toji #{VERSION}

            Run `./toji --help` for command syntax.

            Copyright (C) 2026 Recai Oktaş. Toji is licensed under GPL-3.0-only. See [LICENSE](notices/toji.txt).
          MARKDOWN
        else
          info = wasm_files(build, destination, version)
        end
        unless info.fetch("blood") == version && info.fetch("veinSha256") == vein
          raise "Processor dependencies differ from the build. Rebuild before packaging."
        end

        notices = destination.join("notices")
        notices.mkpath
        distribution = blood_distribution(compiler, version)
        {
          "toji.txt" => ROOT.join("LICENSE"),
          "blood.txt" => distribution.join("LICENSE"),
          "blood-notices.md" => distribution.join("THIRD-PARTY-NOTICES.md"),
          "unicode.txt" => distribution.join("UNICODE-LICENSE.txt"),
          "lexer.txt" => work.join("pdf/vendor/blood/LICENSE")
        }.each { |name, path| FileUtils.cp(path, notices.join(name)) }
        sources = [ROOT.join("Makefile"), ROOT.join("VERSION"), ROOT.join("tools/package.rb"),
                   ROOT.join("tools/support.rb"),
                   *ROOT.glob("lib/{engine,imprint,toji}/**/*.{blood,mjs,sh}").sort]
        sources.concat(ROOT.glob("{lib,cli}/src/**/*.{cpp,hh}").sort) if native
        info.merge!(
          "version" => VERSION,
          "license" => "GPL-3.0-only",
          "status" => "development; platform evidence remains open",
          "revision" => ENV.fetch("TOJI_REVISION", "uncommitted"),
          "lockSha256" => Digest::SHA256.file(work.join("package.lock")).hexdigest,
          "sourceSha256" => sources.to_h { |path| [path.relative_path_from(ROOT).to_s, Digest::SHA256.file(path).hexdigest] }
        )
        destination.join("provenance.json").write(JSON.pretty_generate(info) + "\n")
      end
      native ? archive(output, Pathname("#{output}.tar.gz")) : output
    end
  end
end

if $PROGRAM_NAME == __FILE__
  kind, directory, compiler = ARGV
  puts(Toji::Package.publish(kind, Pathname(directory).expand_path, File.realpath(compiler)))
end
