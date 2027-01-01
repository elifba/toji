# frozen_string_literal: true

require "base64"
require "digest"
require "fileutils"
require "hexapdf"
require "json"
require "open3"
require "pathname"
require "tmpdir"
require "zlib"

module Toji
  ROOT = Pathname(__dir__).parent.expand_path
  Result = Data.define(:stdout, :stderr, :status)

  module Preservation
    def self.read(path) = JSON.parse(Toji.run(ENV.fetch("TOJI_PRESERVE"), path))
  end

  module_function

  def capture(*arguments, input: nil, chdir: ROOT)
    stdout, stderr, status = Open3.capture3(*arguments.map(&:to_s), stdin_data: input, chdir: chdir.to_s, binmode: true)
    Result.new(stdout, stderr, status)
  end

  def run(*arguments, **options)
    result = capture(*arguments, **options)
    unless result.status.success?
      raise "#{arguments.join(" ")} failed (#{result.status.exitstatus}):\n#{result.stdout}#{result.stderr}"
    end

    result.stdout
  end

  def workspace(*parts)
    path = ROOT.join(".local", *parts)
    path.mkpath
    path
  end

  def normalize_pdf_json(objects, value, strip_parent: false, parents: [])
    case value
    when String
      if value.end_with?(" R") && objects.key?("obj:#{value}")
        return {"cycle" => true} if parents.include?(value)

        item = objects.fetch("obj:#{value}")
        next_parents = parents + [value]
        if item.key?("stream")
          stream = item["stream"]
          dict = stream["dict"].reject { |key, _| %w[/Length /Filter /DecodeParms].include?(key) }
          {"data" => stream["data"], "dict" => normalize_pdf_json(objects, dict, strip_parent: strip_parent, parents: next_parents)}
        else
          normalize_pdf_json(objects, item["value"], strip_parent: strip_parent, parents: next_parents)
        end
      else
        value
      end
    when Hash
      filtered = strip_parent ? value.reject { |key, _| key == "/Parent" } : value
      filtered.transform_values { |item| normalize_pdf_json(objects, item, strip_parent: strip_parent, parents: parents) }
    when Array
      value.map { |item| normalize_pdf_json(objects, item, strip_parent: strip_parent, parents: parents) }
    else
      value
    end
  end

  module TestHelpers
    private

    def capture_command(*arguments, ok: true, input: nil, chdir: ROOT)
      result = Toji.capture(*arguments, input: input, chdir: chdir)
      assert_equal(ok, result.status.success?, "#{arguments.inspect}: #{result.stdout}#{result.stderr}")
      result
    end

    def cli_command(*arguments, status: 0, input: nil, chdir: ROOT)
      result = Toji.capture(@cli, *arguments, input: input, chdir: chdir)
      assert_equal(status, result.status.exitstatus, "#{arguments.inspect}: #{result.stdout}#{result.stderr}")
      result
    end

    def pdf_json(path) = JSON.parse(capture_command("qpdf", "--json", "--json-stream-data=inline", path).stdout)
  end
end
