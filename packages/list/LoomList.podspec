require 'json'

package = JSON.parse(File.read(File.join(__dir__, 'package.json')))

Pod::Spec.new do |s|
  s.name = 'LoomList'
  s.version = package['version']
  s.summary = 'A native, recycled list for Loom.'
  s.homepage = 'https://github.com/streetwriters/Loom'
  s.license = package['license']
  s.author = package['author']
  s.platforms = min_supported_versions
  s.source = { :git => 'https://github.com/streetwriters/Loom.git', :tag => "#{s.name}-#{s.version}" }
  s.source_files = 'src/React/**/*.{h,mm}', 'src/ReactCommon/**/*.{h,cpp}'
  s.exclude_files = 'src/**/tests/**'
  s.private_header_files = 'src/**/*.h'
  s.pod_target_xcconfig = {
    'CLANG_CXX_LANGUAGE_STANDARD' => 'c++20',
    'GCC_PREPROCESSOR_DEFINITIONS' => '$(inherited) LOOM_RENDERER=1',
    'HEADER_SEARCH_PATHS' => '"$(PODS_TARGET_SRCROOT)/src/ReactCommon" "$(PODS_TARGET_SRCROOT)/src/React/Views/LoomList"',
  }
  install_modules_dependencies(s)
end
