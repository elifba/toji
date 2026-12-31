#!/usr/bin/env ruby
# frozen_string_literal: true

require "fileutils"
require "json"
require "open3"

ROOT = File.expand_path("../..", __dir__)
CLI = File.expand_path(ENV.fetch("TOJI_CLI"))
KATA = File.expand_path(ENV.fetch("KATA", File.join(ROOT, "../kata")))

def command(*arguments, **options)
  out, err, status = Open3.capture3(*arguments, **options)
  raise "#{arguments.join(" ")}:\n#{out}#{err}" unless status.success?

  out
end

def remake(name)
  case name
  when "dolor", "minim", "culpa", "nulla"
    require "bundler"

    Bundler.with_unbundled_env do
      command(
        "direnv",
        "exec",
        KATA,
        "env",
        "PATH=#{File.dirname(CLI)}:#{ENV.fetch("PATH")}",
        "bundle",
        "exec",
        File.join(__dir__, name, "#{name}.rb"),
        KATA,
        CLI,
        chdir: KATA
      )
    end
  when "lorem", "ipsum"
    require_relative "lorem/lorem"
    ReadingDemo.build(name, CLI)
  when "magna"
    magna
  else
    abort("Unknown sample: #{name}")
  end
end

def magna
  directory = File.join(ROOT, ".local/var/demo/magna")
  FileUtils.mkdir_p(directory)
  source = File.join(ROOT, ".local/var/demo/dolor/dolor.pdf")
  source = File.join(ROOT, "web/test/fixtures/dolor.pdf") unless File.file?(source)
  inputs = File.join(directory, "inputs.json")
  File.write(inputs, JSON.generate("fixture" => source))
  staged = File.join(directory, "composed.pdf")
  FileUtils.rm_f(staged)
  command(CLI, "compose", File.join(__dir__, "magna/magna.json"), "--inputs", inputs, "--output", staged)
  command("qpdf", "--check", staged)
  command(CLI, "verify", staged)
  count, status = Open3.capture2("qpdf", "--show-npages", staged)
  raise "Expected 240 pages" unless status.success? && count.to_i == 240

  File.rename(staged, File.join(directory, "magna.pdf"))
end

def install
  files = {
    "dolor/dolor.pdf" => "web/test/fixtures/dolor.pdf",
    "minim/minim.pdf" => "web/test/fixtures/recipe/minim.pdf",
    "culpa/culpa.pdf" => "web/test/fixtures/recipe/culpa.pdf",
    "nulla/nulla.json" => "web/test/fixtures/recipe/nulla.json",
    "lorem/lorem.pdf" => "web/test/fixtures/toc/lorem.pdf",
    "ipsum/ipsum.pdf" => "web/test/fixtures/toc/ipsum.pdf",
    "magna/magna.pdf" => ".local/var/fixtures/magna.pdf"
  }
  files.each do |source, destination|
    source = File.join(ROOT, ".local/var/demo", source)
    next unless File.file?(source)

    destination = File.join(ROOT, destination)
    FileUtils.mkdir_p(File.dirname(destination))
    FileUtils.cp(source, destination)
  end

  FileUtils.cp(File.join(__dir__, "magna/magna.json"), File.join(ROOT, "web/test/fixtures/magna.json"))
end

ARGV.each { |name| name == "install" ? install : remake(name) }
