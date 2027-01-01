# Loom iOS integration. In the app's Podfile, replace
#
#   require Pod::Executable.execute_command('node', ['-p',
#     'require.resolve("react-native/scripts/react_native_pods.rb", {paths: [process.argv[1]]})', __dir__]).strip
#
# with
#
#   require_relative '../node_modules/react-native-loom/integration/ios/loom_pods'
#   require File.join(Loom.react_native_path(__dir__), 'scripts/react_native_pods')
#
# and pass `:path => Loom.react_native_path(__dir__)` to `use_react_native!`.
# (react-native.config.js `reactNativePath` does the same for autolinking; see docs.)

require 'fileutils'
require 'json'
require 'open3'

module Loom
  LOOM_BIN = File.expand_path('../../bin/loom.js', __dir__)

  # The public switches, with the same names and meaning as android/gradle.properties:
  #
  #   loom.renderer          true | false       Loom, or plain React Native (Fabric)            (default: true)
  #   loom.js                main | background  where JavaScript runs, decided at app startup   (default: background)
  #                                             (the Loom prebuilt and source builds are the same for both)
  #   loom.compileFromSource true | false       build Loom from source instead of the prebuilt (default: the prebuilt, or source for a linked Loom)
  #   loom.releaseProfiling  true | false       Release with DevTools and tracing kept         (default: false)
  #
  # Set them in ios/Podfile.properties.json (`{"loom.renderer": "true", ...}`) or in the environment.
  # The environment wins. Shells cannot `export` a name with a dot, so each switch also has an
  # exportable name: loom.renderer -> LOOM_RENDERER, loom.compileFromSource -> LOOM_COMPILE_FROM_SOURCE
  # (`export LOOM_JS=main`); `env loom.js=main pod install` works too.
  def self.env_name(key)
    key.sub(/\Aloom\./, 'LOOM_').gsub(/([a-z])([A-Z])/, '\\1_\\2').upcase
  end

  def self.setting(ios_dir, key)
    [key, env_name(key)].each { |name| return ENV[name] if ENV[name] && !ENV[name].empty? }
    file = File.join(ios_dir, 'Podfile.properties.json')
    return nil unless File.exist?(file)
    value = JSON.parse(File.read(file))[key]
    value.nil? ? nil : value.to_s
  end

  def self.boolean(ios_dir, key, default)
    value = setting(ios_dir, key)
    return default if value.nil?
    raise "Loom: #{key} must be true or false, got '#{value}'" unless %w[true false].include?(value)
    value == 'true'
  end

  # Applies the switches to the environment the Loom podspecs, Package.swift and rncore.rb read, and
  # returns :stock (plain React Native), :prebuilt (Loom's published core) or :source.
  def self.configure(ios_dir)
    renderer = boolean(ios_dir, 'loom.renderer', true)
    # Without an explicit setting a Loom linked into the app (`file:`, a workspace) has no published prebuilt: source.
    linked = !File.realpath(LOOM_BIN).include?("#{File::SEPARATOR}node_modules#{File::SEPARATOR}")
    compile = boolean(ios_dir, 'loom.compileFromSource', setting(ios_dir, 'loom.compileFromSource').nil? && linked)
    js = setting(ios_dir, 'loom.js') || 'background'
    raise "Loom: loom.js must be main or background, got '#{js}'" unless %w[main background].include?(js)
    if setting(ios_dir, 'loom.worker')
      Pod::UI.warn 'Loom: loom.worker is no longer a switch (the worker is always part of the Loom renderer); remove it.' if defined?(Pod::UI)
    end

    # The internal variables are derived, never set by apps. `loom.js` is not one of them: it only
    # changes the generated LoomRuntimeConfig pod (below), never a build setting of Loom.
    %w[RCT_LOOM_RENDERER_IOS RCT_LOOM_PROFILING_IOS].each { |k| ENV.delete(k) }
    ENV['RCT_LOOM_RENDERER_IOS'] = '1' if renderer
    @js = renderer ? js : nil

    # Release with DevTools and tracing: the release-profiling core of the prebuilt, or the debugger
    # macros in Release pods of a source build (scripts/cocoapods/utils.rb). Without the renderer it
    # applies to the source build only (React Native's own prebuilt has no such flavor).
    ENV['RCT_LOOM_PROFILING_IOS'] = '1' if boolean(ios_dir, 'loom.releaseProfiling', false)

    return :stock if !renderer && !compile
    ENV['RCT_USE_PREBUILT_RNCORE'] = compile ? '0' : '1'
    # The prebuilt core loads ReactNativeDependencies.framework: dependencies built from source are not embedded.
    ENV['RCT_USE_RN_DEP'] = '1' unless compile
    compile ? :source : :prebuilt
  end

  # The JavaScript-thread setting of this `pod install` (nil without the Loom renderer).
  def self.js_thread
    @js
  end

  # Generates the tiny LoomRuntimeConfig pod: one Objective-C file whose `+load` hands the app's
  # `loom.js` setting to Loom's runtime before `main`, so the app needs no AppDelegate edits and
  # Loom's binaries stay identical for both values. Rewritten only when its content changes.
  def self.runtime_config_pod(app_root)
    dir = File.join(app_root, 'node_modules', '.loom', 'LoomRuntimeConfig')
    FileUtils.mkdir_p(dir)
    on_main = js_thread == 'main'
    files = {
      'LoomRuntimeConfig.m' => <<~OBJC,
        // Generated by react-native-loom (integration/ios/loom_pods.rb) from `loom.js` at `pod install`.
        #import <Foundation/Foundation.h>
        #import <TargetConditionals.h>

        extern void LoomSetJavaScriptOnUIThread(BOOL onUIThread);

        @interface LoomRuntimeConfig : NSObject
        @end

        @implementation LoomRuntimeConfig
        + (void)load
        {
          BOOL onUIThread = #{on_main ? 'YES' : 'NO'};
          LoomSetJavaScriptOnUIThread(onUIThread);
        }
        @end
      OBJC
      'LoomRuntimeConfig.podspec' => <<~RUBY,
        # Generated by react-native-loom.
        Pod::Spec.new do |s|
          s.name         = "LoomRuntimeConfig"
          s.version      = "1.0.0"
          s.summary      = "Where JavaScript runs (loom.js=#{js_thread})."
          s.homepage     = "https://github.com/streetwriters/Loom"
          s.license      = "MIT"
          s.author       = "Loom"
          s.platforms    = { :ios => "15.1" }
          s.source       = { :path => "." }
          s.source_files = "LoomRuntimeConfig.m"
          s.static_framework = true
          s.dependency "React-Core"
        end
      RUBY
    }
    files.each do |name, content|
      path = File.join(dir, name)
      File.write(path, content) unless File.exist?(path) && File.read(path) == content
    end
    dir
  end

  # Returns the absolute react-native path to build with. `ios_dir` is the directory containing the
  # Podfile; the app root is its parent unless LOOM_APP_ROOT is set. Plain React Native (renderer off,
  # no source build) returns the stock package, so React Native's own prebuilt artifacts are used;
  # everything else materializes react-native + overrides.
  def self.react_native_path(ios_dir)
    @path ||= begin
      app_root = ENV['LOOM_APP_ROOT'] || File.expand_path('..', ios_dir)
      mode = configure(ios_dir)
      unless ENV['LOOM_SKIP_MATERIALIZE'] == '1'
        out, status = Open3.capture2e('node', LOOM_BIN, 'materialize', chdir: app_root)
        raise "loom materialize failed:\n#{out}" unless status.success?
        Pod::UI.puts(out.strip) if defined?(Pod::UI)
      end
      dir = File.join(app_root, 'node_modules', '.loom', 'react-native')
      raise "Loom: #{dir} missing; run `npx loom materialize`" unless File.exist?(File.join(dir, '.loom-stamp.json'))
      # The prebuilt may still turn out to be missing: rncore.rb says what was resolved once it has looked.
      Pod::UI.puts "Loom: #{mode}" if defined?(Pod::UI) && mode != :prebuilt
      if mode == :stock
        stock, status = Open3.capture2('node', '-p', "require('path').dirname(require.resolve('react-native/package.json', {paths: [process.argv[1]]}))", app_root)
        raise 'Loom: cannot resolve react-native' unless status.success?
        stock.strip
      else
        dir
      end
    end
  end
end

# Reanimated animates through React Native's shared animation backend, which Loom implements on
# its own renderer (no shadow tree). Reanimated compiles that choice in from static feature flags
# (`ReanimatedUtils.get_static_feature_flags`, read by its podspec), so switch them:
# USE_ANIMATION_BACKEND on, and FORCE_REACT_RENDER_FOR_SETTLED_ANIMATIONS (which cannot be
# combined with it) off. Prepending works before Reanimated's helper is loaded.
module ReanimatedUtils; end

module Loom
  def self.reanimated_static_flags(flags)
    return flags unless flags.include?('USE_ANIMATION_BACKEND') # no backend in this Reanimated
    flags
      .gsub(/\[USE_ANIMATION_BACKEND:[a-z]+\]/, '[USE_ANIMATION_BACKEND:true]')
      .gsub(/\[FORCE_REACT_RENDER_FOR_SETTLED_ANIMATIONS:[a-z]+\]/,
            '[FORCE_REACT_RENDER_FOR_SETTLED_ANIMATIONS:false]')
  end

  module ReanimatedStaticFlags
    def get_static_feature_flags
      Loom.reanimated_static_flags(super)
    end
  end
end

ReanimatedUtils.singleton_class.prepend(Loom::ReanimatedStaticFlags)

# Reanimated adapter (adapters/reanimated): for a supported Reanimated, the RNReanimated target leaves out its
# files the adapter has a copy of and compiles the adapter and those copies in their place, as Android does in CMake.
# Everything is in Reanimated's own target, so it links the same as static libraries and as dynamic frameworks.
# node_modules is not modified.
module Loom
  def self.reanimated_package
    return @reanimated_package if defined?(@reanimated_package)
    @reanimated_package = begin
      app_root = ENV['LOOM_APP_ROOT'] || File.expand_path('..', Pod::Config.instance.installation_root.to_s)
      package = `node --print "require.resolve('react-native-reanimated/package.json', {paths: [process.argv[1]]})" "#{app_root}" 2>/dev/null`.strip
      !package.empty? && File.exist?(package) ? package : nil
    rescue StandardError
      nil
    end
  end

  def self.reanimated_version
    reanimated_package && JSON.parse(File.read(reanimated_package))['version']
  end

  def self.reanimated_adapter_supported?
    return @reanimated_adapter_supported unless @reanimated_adapter_supported.nil?
    @reanimated_adapter_supported = begin
      supported = JSON.parse(File.read(File.expand_path('../../adapters/reanimated/supported.json', __dir__)))['versions']
      !reanimated_version.nil? && supported.include?(reanimated_version)
    rescue StandardError
      false
    end
  end

  # The adapter's copies of Reanimated's own files for the installed version.
  def self.reanimated_patched_files
    Dir[File.expand_path("../../adapters/reanimated/patched/#{reanimated_version}/*.cpp", __dir__)].sort
  end

  def self.add_reanimated_adapter(projects)
    adapter = File.expand_path('../../adapters/reanimated', __dir__)
    sources = Dir[File.join(adapter, 'cpp', '*.cpp')].sort +
      reanimated_patched_files
    # Reanimated 4.8.0 and 4.9.0 changed internal APIs the adapter uses (see the LOOM_REANIMATED_GE_ blocks in the sources).
    flags = "-I\"#{adapter}/cpp\" -Wno-documentation"
    ['4.8', '4.9'].each do |minor|
      flags += " -DLOOM_REANIMATED_GE_#{minor.tr('.', '_')}=1" if Gem::Version.new(reanimated_version) >= Gem::Version.new("#{minor}.0")
    end
    projects.each do |project|
      target = project.targets.find { |t| t.name == 'RNReanimated' }
      next unless target
      avoid_taken_uuids(project)
      group = project.main_group.find_subpath('LoomReanimatedAdapter', true)
      # A podspec's compiler_flags are set on each of its files, so the added ones take them too.
      own = target.source_build_phase.files.find { |f| f.file_ref&.path.to_s.end_with?('.cpp') && f.settings && f.settings['COMPILER_FLAGS'] }
      pod_flags = own ? "#{own.settings['COMPILER_FLAGS']} " : ''
      sources.each do |path|
        file = group.files.find { |f| f.real_path.to_s == path } || group.new_reference(path)
        next if target.source_build_phase.files_references.include?(file)
        target.source_build_phase.add_file_reference(file).settings = {'COMPILER_FLAGS' => pod_flags + flags}
      end
    end
  end

  # CocoaPods' UUID generator drains the same list it counts from, so the counter restarts at 0 once the leftover batch of
  # ids runs out, and the root object and the groups already hold those ids: an object added in a hook replaces them and
  # Xcode cannot open the project. Check each id as it is handed out.
  def self.avoid_taken_uuids(project)
    return if project.singleton_class.method_defined?(:loom_checked_uuids)
    project.define_singleton_method(:loom_checked_uuids) { true }
    project.define_singleton_method(:generate_uuid) do
      uuid = super()
      uuid = super() while objects_by_uuid.key?(uuid)
      uuid
    end
  end

  module ReanimatedSourceExclusion
    def initialize(parent = nil, name = nil, *args, **kwargs, &block)
      super
      if parent && parent.name == 'RNReanimated' && name == 'common' && Loom.reanimated_adapter_supported?
        self.exclude_files = Loom.reanimated_patched_files.map { |file| "Common/cpp/reanimated/**/#{File.basename(file)}" }
      end
    end
  end

  # A pod that finds React Native through Node (Reanimated, Worklets) puts the installed package's ReactCommon on its
  # header path, not the tree the app builds with: its code would compile against React Native's own headers, whose
  # inline functions lack Loom's changes. Point every pod at the tree instead; it holds every file the package does.
  def self.use_materialized_headers(sandbox_root)
    path = @path
    return unless path && path.end_with?(File.join('node_modules', '.loom', 'react-native'))
    Dir.glob(File.join(sandbox_root.to_s, 'Target Support Files', '*', '*.xcconfig')).each do |file|
      text = File.read(file)
      # Absolute: a pod's relative path to node_modules/react-native climbs to wherever the package is hoisted (a
      # monorepo's root), while the materialized tree sits in the app's own node_modules.
      fixed = text.gsub(%r{(?:\$[({]\w+[)}]/)?(?:\.\./)+node_modules/react-native/}) { "#{path}/" }
      fixed = fixed.gsub(%r{(?<![\w/.])node_modules/react-native/}, 'node_modules/.loom/react-native/')
      File.write(file, fixed) unless fixed == text
    end
  end
end

Pod::Specification.prepend(Loom::ReanimatedSourceExclusion) if defined?(Pod::Specification)

# Wrapped in place rather than prepended: a plugin that wraps this method later with alias_method (React Native
# Firebase does) would alias the prepended method, and the two would call each other until the stack overflows.
if defined?(Pod::Installer)
  Pod::Installer.class_eval do
    original = instance_method(:run_podfile_post_install_hooks)
    define_method(:run_podfile_post_install_hooks) do
      original.bind(self).call
      if Loom.reanimated_adapter_supported?
        Loom.add_reanimated_adapter(generated_projects || [pods_project])
      elsif Loom.reanimated_version
        supported = JSON.parse(File.read(File.expand_path('../../adapters/reanimated/supported.json', __dir__)))['versions']
        Pod::UI.warn "Loom: react-native-reanimated #{Loom.reanimated_version} has no Loom adapter (supported: #{supported}); layout animations will mount without animating."
      end
      Loom.use_materialized_headers(sandbox.root)
    end
    private :run_podfile_post_install_hooks
  end
end

# Adds the generated LoomRuntimeConfig pod to every app target, without a Podfile edit: the first
# `pod 'React...'` of a target (`use_react_native!` declares React-Core) brings it along.
module Loom
  module RuntimeConfigDsl
    def pod(name = nil, *requirements)
      result = super
      if Loom.js_thread && name.to_s.start_with?('React') && !Loom.instance_variable_get(:@config_targets)&.include?(current_target_definition)
        (Loom.instance_variable_get(:@config_targets) || Loom.instance_variable_set(:@config_targets, [])) << current_target_definition
        app_root = ENV['LOOM_APP_ROOT'] || File.expand_path('..', Pod::Config.instance.installation_root.to_s)
        pod 'LoomRuntimeConfig', :path => Loom.runtime_config_pod(app_root)
      end
      result
    end
  end
end

Pod::Podfile::DSL.prepend(Loom::RuntimeConfigDsl) if defined?(Pod::Podfile::DSL)
