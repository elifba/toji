# frozen_string_literal: true

require "fileutils"
require "json"
require "open3"
require "onyx/toplevel"

module TojiDemo
  ROOT = File.expand_path("../..", __dir__)

  def self.command(*arguments)
    out, err, status = Open3.capture3(*arguments)
    raise "#{arguments.first}: #{err}" unless status.success?

    out
  end

  def self.compose_sample(name:, kata:, cli:, description:, expected_pages:)
    kata = File.expand_path(kata)
    cli = File.expand_path(cli)
    $LOAD_PATH.unshift(File.join(kata, "lib"))
    require "kata"

    directory = File.join(ROOT, ".local/var/demo", name)
    FileUtils.mkdir_p(directory)
    bindings = File.join(directory, "inputs.json")
    source = File.join(ROOT, ".local/var/demo/dolor/dolor.pdf")
    source = File.join(ROOT, "web/demos/dolor.pdf") unless File.file?(source)
    File.write(bindings, JSON.generate("sample" => source))
    path = File.join(directory, "composed.pdf")
    FileUtils.rm_f(path)

    command(cli, "compose", File.join(__dir__, name, "#{name}.json"), "--inputs", bindings, "--output", path)
    Onyx::Sundries::Export.metadata!(path, description: description)
    Kata::Pdf.normalize(path, shell: Onyx::F)
    command("qpdf", "--check", path)
    command(cli, "verify", path)
    parsed = JSON.parse(command(cli, "describe", path))
    raise "Unexpected page count" unless parsed.fetch("pageCount") == expected_pages

    FileUtils.cp(path, File.join(directory, "#{name}.pdf"))
  end
end
