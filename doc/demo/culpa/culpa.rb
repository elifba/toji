#!/usr/bin/env ruby
# frozen_string_literal: true

require_relative "../compose"

TojiDemo.compose_sample(
  name: "culpa",
  kata: ARGV.fetch(0),
  cli: ARGV.fetch(1),
  description: "Full and partial crosshatch practice sheets for consistent stroke direction, controlled intersections, and repeated pen movements",
  expected_pages: 2
)
