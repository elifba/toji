#!/usr/bin/env ruby
# frozen_string_literal: true

require "find"
require "rubygems/package"
require "fileutils"
require "pathname"
require "tmpdir"
require "zlib"

module Toji
  module Package
    module_function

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
  end
end

if $PROGRAM_NAME == __FILE__
  directory = Pathname(ARGV.fetch(0)).expand_path
  puts(Toji::Package.archive(directory, Pathname("#{directory}.tar.gz")))
end
