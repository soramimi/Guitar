#!/usr/bin/env ruby
require_relative 'nightly_deploy'

if $PROGRAM_NAME == __FILE__
  abort 'Usage: ruby scripts/deploy.rb INSTALLER.exe' unless ARGV.size == 1
  begin
    NightlyDeploy.publish(File.expand_path(ARGV[0]), NightlyDeploy.branch(File.expand_path('..', __dir__)))
  rescue StandardError => e
    abort e.message
  end
end
