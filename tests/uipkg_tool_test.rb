#!/usr/bin/env ruby
# frozen_string_literal: true

# Compatibility entry only. The canonical tests are implemented in Python.
test_file = File.expand_path('uipkg_tool_test.py', __dir__)
warn 'DEPRECATED: use Python 3 tests/uipkg_tool_test.py directly.'

if Gem.win_platform?
  exec 'py', '-3', '-B', test_file, *ARGV
else
  exec ENV.fetch('PYTHON', 'python3'), '-B', test_file, *ARGV
end
