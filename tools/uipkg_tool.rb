#!/usr/bin/env ruby
# frozen_string_literal: true

# Compatibility entry only. The canonical Windows-first implementation is uipkg_tool.py.
python_tool = File.expand_path('uipkg_tool.py', __dir__)
warn 'DEPRECATED: use Python 3 tools/uipkg_tool.py directly.'

if Gem.win_platform?
  exec 'py', '-3', '-B', python_tool, *ARGV
else
  exec ENV.fetch('PYTHON', 'python3'), '-B', python_tool, *ARGV
end
