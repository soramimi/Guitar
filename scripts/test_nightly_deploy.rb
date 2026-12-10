require 'tmpdir'
require_relative 'nightly_deploy'

def assert(value)
  raise 'Assertion failed' unless value
end

def fails
  begin
    yield
  rescue RuntimeError
    return
  end
  raise 'Expected failure'
end

[nil, '', '0', 'false', 'true'].each { |v| assert(!NightlyDeploy.enabled?({'DEPLOY'=>v})) }
assert(NightlyDeploy.enabled?({'DEPLOY'=>'1'}))
assert(NightlyDeploy.branch('.', {'BRANCH_NAME'=>'feature/test'}) == 'feature/test')
['../x', 'a;id', '/master', 'a//b', 'a/..', 'a b'].each do |b|
  fails { NightlyDeploy.branch('.', {'BRANCH_NAME'=>b}) }
end
Dir.mktmpdir do |dir|
  file = File.join(dir, 'Setup-Guitar-1.5.0-windows-x64.exe')
  File.write(file, 'installer')
  [nil, 0, 1, 2].each do |failure|
    calls = []
    runner = ->(*args) { calls << args; calls.size - 1 != failure }
    action = -> { NightlyDeploy.publish(file, 'v1.5', runner: runner) }
    failure.nil? ? action.call : fails(&action)
    assert(calls[0].last.start_with?('mkdir -p -- '))
    assert(calls.size == (failure == 0 ? 1 : failure == 1 ? 3 : 4))
    if failure != 0
      assert(calls[1].first == 'scp')
      assert(calls[1][-2].start_with?('./Setup-'))
      assert(calls[1].last.include?('/.upload-'))
      assert(calls.last.last.start_with?('rm -rf -- '))
    end
    assert(calls.any? { |a| a.last.start_with?('mv -fT -- ') } == (failure.nil? || failure == 2))
  end
  fails { NightlyDeploy.publish(file + '.missing', 'master', runner: ->(*) { raise 'unexpected call' }) }
end
puts 'Nightly deployment tests passed'
