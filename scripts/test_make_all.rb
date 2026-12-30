# Run the driver only in a disposable tree. Never invoke real build or deployment tools.
require 'fileutils'
require 'open3'
require 'rbconfig'
require 'tmpdir'

def check_build(root, fail_at, expected)
  env = { 'DEPLOY' => '0', 'NO_RELEASE' => nil, 'FAIL_AT' => fail_at }
  output, status = Open3.capture2e(env, RbConfig.ruby, 'scripts/make_all.rb', chdir: root)
  raise "#{fail_at}: expected #{expected}, got #{status.exitstatus}\n#{output}" unless status.exitstatus == expected
  if expected != 0 && !output.include?('FATAL:')
    raise "Missing failure diagnostic: #{output}"
  end
  output
end

Dir.mktmpdir('guitar-build') do |root|
  scripts = File.join(root, 'scripts')
  FileUtils.mkdir_p(scripts)
  %w[make_all.rb nightly_deploy.rb].each { |f| FileUtils.cp(File.join(__dir__, f), scripts) }
  File.write(File.join(root, 'prepare.rb'), '$version_a, $version_b, $version_c, $version_d = 1, 2, 3, 4')
  if Gem.win_platform?
    File.write(File.join(scripts, 'winconf.rb'), <<~'CONF')
      $qt_win = $jom_win = $windeployqt = __dir__
      $vcvars_bat = File.join(__dir__, 'setup.bat')
      $innosetup = File.join(__dir__, 'installer.bat')
    CONF
    File.write(File.join(scripts, 'setup.bat'), "@exit /b 37\n")
    File.write(File.join(scripts, 'installer.bat'), <<~'BAT')
      @echo off
      if "%FAIL_AT%"=="installer" exit /b 42
      if "%FAIL_AT%"=="missing" exit /b 0
      echo ok>"_release\Setup-Guitar-1.2.3-windows-x64.exe"
      exit /b 0
    BAT
    FileUtils.mkdir_p(File.join(root, '_release'))
    %w[QtDarkStyle FileTypePlugin IncrementalSearchPlugin].each do |name|
      FileUtils.mkdir_p(File.join(root, 'subprojects', name))
    end
    bat = %w[darkstyleplugin filetypeplugin incrementalsearchplugin guitar_app].map { |name| "win_make_#{name}.bat" }
    bat.each { |file| File.write(File.join(scripts, file), "@exit /b 0\n") }
    bat.each_with_index do |file, i|
      copy = File.join(scripts, file)
      FileUtils.cp(File.join(__dir__, file), copy)
      out = check_build(root, 'setup', 37)
      raise 'continued after failure' if i+1 < bat.length && out.include?(bat[i+1])
      File.write(copy, "@exit /b 0\n")
    end
    check_build(root, 'installer', 42)
    check_build(root, nil, 0)
    check_build(root, 'missing', 1)
  elsif RUBY_PLATFORM.include?('linux')
    File.write(File.join(scripts, 'gcc_make_darkstyleplugin.sh'), "exit 37\n")
    check_build(root, 'plugin', 37)
  end
end
