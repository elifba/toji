#!/usr/bin/env ruby
# frozen_string_literal: true

require_relative "../compose"

TojiDemo.compose_sample(
  name: "minim",
  kata: ARGV.fetch(0),
  cli: ARGV.fetch(1),
  description: "Prepared practice pages for italic letterforms, steady pen movement, rhythm, spacing, and repeated writing exercises",
  expected_pages: 3
)
