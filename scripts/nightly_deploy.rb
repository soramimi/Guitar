require 'open3'
require 'securerandom'

module NightlyDeploy
  HOST = 'guitar-nightly.lan'
  ROOT = '/srv/files-soramimi-jp/guitar/nightly'
  SSH = ['ssh', '-o', 'BatchMode=yes', '-o', 'StrictHostKeyChecking=yes'].freeze
  SCP = ['scp', '-p', '-o', 'BatchMode=yes', '-o', 'StrictHostKeyChecking=yes'].freeze

  def self.enabled?(env = ENV)
    env['DEPLOY'] == '1'
  end

  def self.branch(project, env = ENV)
    name = env['BRANCH_NAME']
    if name.nil? || name.empty?
      name, status = Open3.capture2('git', '-C', project, 'symbolic-ref', '--quiet', '--short', 'HEAD')
      raise 'Cannot determine branch; set BRANCH_NAME' unless status.success?
      name = name.strip
    end
    unless !name.empty? && name.split('/', -1).all? { |s| /\A[A-Za-z0-9][A-Za-z0-9._-]*\z/.match?(s) && !s.include?('..') }
      raise 'Invalid deployment branch'
    end
    name
  end

  def self.publish(file, branch, runner: ->(*args) { system(*args) })
    raise 'Invalid deployment branch' unless !branch.empty? && branch.split('/', -1).all? { |s| /\A[A-Za-z0-9][A-Za-z0-9._-]*\z/.match?(s) && !s.include?('..') }
    name = File.basename(file)
    raise 'Invalid installer name' unless /\ASetup-Guitar-[0-9.]+-windows-x64\.exe\z/.match?(name)
    raise 'Missing or empty installer' unless File.file?(file) && File.size?(file)
    dir = "#{ROOT}/#{branch}"
    final = "#{dir}/#{name}"
    stage = "#{dir}/.upload-#{SecureRandom.hex(16)}"
    check = ->(*args) { raise "Deployment failed: #{args.first}" unless runner.call(*args) }
    check.call(*SSH, HOST, "mkdir -p -- #{dir} && mkdir -m 700 -- #{stage}")
    begin
      # Relative source avoids interpreting a Windows drive letter as an SCP host.
      Dir.chdir(File.dirname(File.expand_path(file))) do
        check.call(*SCP, "./#{name}", "#{HOST}:#{stage}/#{name}")
      end
      check.call(*SSH, HOST, "mv -fT -- #{stage}/#{name} #{final}")
    ensure
      begin
        warn 'Deployment staging cleanup failed' unless runner.call(*SSH, HOST, "rm -rf -- #{stage}")
      rescue StandardError => e
        warn "Deployment staging cleanup failed: #{e.message}"
      end
    end
  end
end
