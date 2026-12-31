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
end
