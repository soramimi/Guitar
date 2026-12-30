#!/usr/bin/ruby
# Master build script for the Guitar project.
# Detects the current platform (Windows/Linux) and builds all components:
#   1. FileTypePlugin subproject
#   2. IncrementalSearchPlugin subproject
#   3. QtDarkStyle plugin
#   4. Guitar main application
# MacOS is no longer supported.
#
# Usage: ruby make_all.rb
#
# Windows path constants below can be adjusted to match your local Qt installation.

require 'fileutils'
require_relative 'nightly_deploy'

$stdout.sync = true

# Resolve key directory paths relative to this script.
$project_dir = File.realpath("#{__dir__}/..")
Dir.chdir($project_dir) do
	# Run the project's preparation script (code generation, etc.) before building.
	load "#{$project_dir}/prepare.rb"
	
	# Platform detection flags.
	$is_win = false  # true when building with MSVC on Windows
	$is_gcc = false  # true when building with GCC on Linux
	
	# Build configuration flags.
	$make_debug = false    # set to true to also build the debug configuration
	$make_release = true   # set to false to skip the release configuration
end

$bin_dir = $project_dir + "/_bin"
$lib_dir = $project_dir + "/lib"
$release_dir = "#{$project_dir}/_release"

$deploy = NightlyDeploy.enabled?

# Windows-specific tool paths (MSVC / Qt installation locations).
$qt_win = ""
$jom_win = ""
$vcvars_bat = ""
$windeployqt = ""

# Detect the current platform and configure tool paths accordingly.
RUBY_PLATFORM =~ /(mswin|mingw|cygwin|linux|darwin)/
$platform = $1
case $platform
when "mswin", "mingw", "cygwin"
	$is_win = true
	load "#{__dir__}/winconf.rb"
when "linux"
	$is_gcc = true
when "darwin"
	puts "MacOS is no longer supported."
	exit 1
else
	puts "Unknown platform: #{RUBY_PLATFORM}"
	exit 1
end

ver = "#{$version_a}.#{$version_b}.#{$version_c}"
#if $branch == "master" or $branch == "main" then
#	# nop
#else
#	ver = ver + $branch
#end
$win_installer_name = "Setup-Guitar-#{ver}-windows-x64"
$win_installer_exe = "#{$win_installer_name}.exe"

# Set environment variables used by the platform-specific build scripts.
if $is_win
	# Pass Windows tool paths to the batch scripts as environment variables.
	ENV["BINDIR"] = ($bin_dir).gsub("/", "\\")
	ENV["LIBDIR"] = ($lib_dir).gsub("/", "\\")
	ENV["QMAKE"] = ($qt_win + "/bin/qmake.exe").gsub("/", "\\")
	ENV["JOM"] = ($jom_win).gsub("/", "\\")
	ENV["VCVARS_BAT"] = ($vcvars_bat).gsub("/", "\\")
	ENV["WINDEPLOYQT"] = ($windeployqt).gsub("/", "\\")
end
# Propagate build configuration flags to child scripts.
if not $make_debug then
	ENV["NO_DEBUG"] = "1"
end
if not $make_release then
	ENV["NO_RELEASE"] = "1"
end

# Run a shell command and abort the entire build if it fails.
def run(*command)
	label = command.join(" ")
	puts "--------\n> #{label}\n--------"
	started = system(*command)
	return if started
	abort "FATAL: Could not start #{label} in #{Dir.pwd}" if started.nil?

	status = $?
	code = status.exitstatus || 1
	warn "FATAL: #{label} failed in #{Dir.pwd} (#{status})"
	exit code
rescue SystemCallError => e
	abort "FATAL: #{label}: #{e.message}"
end

# Run a build script from the scripts directory.
def run_script(command)
	Dir.chdir(__dir__) {
		run command
	}
end

# Build a subproject in-place using its own GCC build script (Linux only).
def make_subproject_with_gcc(subproject_name)
	Dir.chdir($project_dir + "/subprojects/#{subproject_name}") {
		run "bash build-gcc.sh"
	}
end

# Build the DarkStylePlugin subproject for the current platform.
def make_darkstyleplugin()
	if $is_win then
		run_script("win_make_darkstyleplugin.bat")
	end
	if $is_gcc then
		run_script("bash gcc_make_darkstyleplugin.sh")
	end
end

# Build the FileTypePlugin subproject for the current platform.
def make_filetypeplugin()
	if $is_win then
		run_script("win_make_filetypeplugin.bat")
	end
	if $is_gcc then
		make_subproject_with_gcc("FileTypePlugin")
	end
end

# Build the IncrementalSearchPlugin subproject for the current platform.
def make_incrementalsearchplugin()
	if $is_win then
		run_script("win_make_incrementalsearchplugin.bat")
	end
	if $is_gcc then
		make_subproject_with_gcc("IncrementalSearchPlugin")
	end
end

# Build the main Guitar application for the current platform.
def make_guitar_app()
	if $is_win then
		run_script("win_make_guitar_app.bat")
	end
	if $is_gcc then
		run_script("bash gcc_make_guitar_app.sh")
	end
end

def make_installer()
	if $is_win then
		version = [$version_a, $version_b, $version_c, $version_d].join(".")
		installer = File.join($release_dir, $win_installer_exe)
		File.delete(installer) if File.exist?(installer)
		run $innosetup, "#{$project_dir}/scripts/Guitar.iss", "/DProjectRoot=#{$project_dir}",
			"/DMyAppVersion=#{version}", "/O#{$release_dir}", "/F#{$win_installer_name}"
		abort "FATAL: Missing or empty installer: #{installer}" unless File.file?(installer) && File.size?(installer)
	end
	if $is_gcc then
		puts "Linux installer not implemented yet."
	end
end

def deploy()
	NightlyDeploy.publish(File.join($release_dir, $win_installer_exe), NightlyDeploy.branch($project_dir))
end

# Remove all build output directories to start fresh.
def clean()
	[$bin_dir, $lib_dir, File.join($project_dir, "_build")].each do |path|
		FileUtils.rm_r(path) if File.exist?(path) || File.symlink?(path)
	end
end

# Entry point: clean, then build all components in dependency order.
def main()
	abort "No build configuration enabled" if !ENV["NO_RELEASE"].to_s.empty? && !ENV["NO_DEBUG"].to_s.empty?
	abort "Deployment is only supported on Windows" if $deploy && !$is_win
	clean()
	make_darkstyleplugin()
	make_filetypeplugin()
	make_incrementalsearchplugin()
	make_guitar_app()
	make_installer()
	deploy() if $deploy
end

begin
	main()
rescue StandardError => e
	abort "FATAL: #{e.message} (#{e.backtrace.first})"
end
