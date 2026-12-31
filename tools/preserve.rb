#!/usr/bin/env ruby
# frozen_string_literal: true

require "hexapdf"
require_relative "support"

module Toji
  # Retains lexical operands while using HexaPDF's inline-image parser.
  class LexicalParser < HexaPDF::Content::Parser
    def parse(contents)
      tokenizer = HexaPDF::Content::Tokenizer.new(contents)
      operands = []
      start = 0
      loop do
        object = tokenizer.next_object(allow_keyword: true)
        break if object == HexaPDF::Tokenizer::NO_MORE_TOKENS

        if object.is_a?(HexaPDF::Tokenizer::Token)
          operands = parse_inline_image(tokenizer) if object == "BI"
          yield object.to_sym, operands, contents.byteslice(start...tokenizer.pos).strip
          operands = []
          start = tokenizer.pos
        else
          operands << object
        end
      end

      raise HexaPDF::MalformedPDFError, "Trailing PDF operands" unless operands.empty?
    end
  end

  private_constant :LexicalParser

  class Preservation
    BOXES = %i[MediaBox CropBox BleedBox TrimBox ArtBox].freeze
    PATHS = %i[m l c v y h re].freeze
    PAINTS = %i[S s F f f* B B* b b*].freeze
    TEXT = %i[BT ET Tf Tj TJ Td TD Tm T* ' " Tc Tw Tz TL Tr Ts].freeze
    IMAGE_KEYS = %i[Width Height ColorSpace BitsPerComponent Decode SMask Mask].freeze
    private_constant :BOXES, :PATHS, :PAINTS, :TEXT, :IMAGE_KEYS

    def self.read(path) = new(path).pages

    def initialize(path)
      @document = HexaPDF::Document.open(path.to_s, config: {"parser.on_correctable_error" => -> (*) { true }})
    end

    def pages
      @document.pages.map do |page|
        snapshot = {geometry: [], clips: [], transforms: [], texts: [], images: [], fonts: [], contexts: []}
        walk(page.contents, page[:Resources], snapshot, 0)
        snapshot.merge(
          boxes: BOXES.map { |key| value(page[key]) },
          rotation: page[:Rotate] || 0,
          unit: page[:UserUnit] || 1,
          fonts: snapshot[:fonts].sort
        )
      end
    end

    private

    def dictionary(object)
      @document.wrap(@document.deref(object), type: HexaPDF::Dictionary)
    end

    def value(object)
      object = @document.deref(object)
      object = object.value if object.is_a?(HexaPDF::Object)
      object.is_a?(Array) ? object.map { |item| value(item) } : object
    end

    def walk(contents, resources, snapshot, depth, matrix = [], clips = [], own_fonts: true)
      raise "Unexpected Form depth" if depth > 16

      resources = dictionary(resources || {})
      geometry = []
      stack = []
      pending = []
      LexicalParser.new.parse(contents) do |operator, operands, raw|
        if PATHS.include?(operator)
          geometry << raw
          snapshot[:contexts] << [operator, matrix, clips]
        elsif PAINTS.include?(operator)
          snapshot[:geometry] << geometry.join(" ")
          snapshot[:contexts] << [:paint, matrix, clips]
          geometry = []
          clips += pending unless pending.empty?
          pending = []
        elsif %i[W W*].include?(operator)
          snapshot[:clips] << [geometry.join(" "), operator]
          snapshot[:contexts] << [operator, matrix, clips]
          pending << [geometry.join(" "), operator, matrix]
        elsif operator == :n
          geometry = []
          clips += pending unless pending.empty?
          pending = []
        elsif operator == :q
          raise "Graphics state exceeds depth 64" if stack.length >= 64

          stack << [matrix, clips]
        elsif operator == :Q
          raise "Graphics-state underflow" if stack.empty?

          matrix, clips = stack.pop
        elsif operator == :cm
          snapshot[:transforms] << raw
          matrix += [raw]
        elsif operator == :sh
          snapshot[:contexts] << [:shading, matrix, clips]
        elsif TEXT.include?(operator)
          snapshot[:texts] << raw
          snapshot[:contexts] << [operator, matrix, clips]
        elsif operator == :BI
          snapshot[:images] << raw
          snapshot[:contexts] << [:image, matrix, clips]
        elsif operator == :Do
          target = dictionary(resources[:XObject])[operands.first]
          raise "Missing XObject: #{operands.first}" unless target

          if target[:Subtype] == :Form
            local = value(target.value[:Matrix])
            snapshot[:transforms] << [local, value(target[:BBox])]
            snapshot[:contexts] << [:form, matrix, clips]
            walk(
              target.stream,
              target[:Resources] || resources,
              snapshot,
              depth + 1,
              local ? matrix + [local] : matrix,
              clips,
              own_fonts: !target[:Resources].nil?
            )
          else
            snapshot[:images] << [
              Digest::SHA256.digest(target.stream),
              *IMAGE_KEYS.map { |key| key == :SMask || key == :Mask ? !target[key].nil? : value(target[key]) }
            ]
            snapshot[:contexts] << [:image, matrix, clips]
          end
        end
      end

      raise "Unclosed graphics state" unless stack.empty?
      raise "Unterminated clipping path" unless pending.empty?

      return unless own_fonts

      (resources && resources[:Font] || {}).each do |_name, font|
        font = dictionary(font)
        (font[:DescendantFonts] || [font]).each do |descendant|
          descriptor = dictionary(descendant)[:FontDescriptor]
          next unless descriptor

          descriptor = dictionary(descriptor)
          %i[FontFile FontFile2 FontFile3].each do |key|
            snapshot[:fonts] << [key.to_s, Digest::SHA256.digest(descriptor[key].stream)] if descriptor[key]
          end
        end
      end
    end
  end
end

if $PROGRAM_NAME == __FILE__
  source, *paths = ARGV
  abort("Usage: tools/preserve.rb ORIGINAL CANDIDATE...") if paths.empty?
  original = Toji::Preservation.read(source)
  paths.each do |path|
    raise "Protected PDF content changed in #{path}" unless Toji::Preservation.read(path) == original
  end
  puts(JSON.generate(independent: "hexapdf", pages: original.length, protected: true))
end
