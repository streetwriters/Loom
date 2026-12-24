Pod::Spec.new do |s|
  s.name         = "RNTesterHost"
  s.version      = "0.0.1"
  s.summary      = "RNTester host code: root-view example views, C++ module and third-party component registration."
  s.homepage     = "https://reactnative.dev"
  s.license      = "MIT"
  s.author       = "Meta Platforms, Inc. and its affiliates"
  s.platforms    = min_supported_versions
  s.source       = {:git => "https://github.com/facebook/react-native.git", :tag => "0.0.1"}
  s.source_files = "ios/RNTesterHost/*.{h,mm}", "upstream/NativeExampleViews/*.{h,mm}"
  s.public_header_files = "ios/RNTesterHost/*.h", "upstream/NativeExampleViews/*.h"
  s.requires_arc = true
  s.module_name = "RNTesterHost"
  s.pod_target_xcconfig = {"CLANG_CXX_LANGUAGE_STANDARD" => rct_cxx_language_standard(), "DEFINES_MODULE" => "YES", "HEADER_SEARCH_PATHS" => "\"${PODS_ROOT}/Headers/Public/React-RCTAppDelegate\" \"${PODS_ROOT}/Headers/Private/React-RCTAppDelegate\""}
  install_modules_dependencies(s)
  s.dependency "React-RCTAppDelegate"
  s.dependency "NativeCxxModuleExample"
  s.dependency "MyNativeView"
  s.dependency "ReactCommon-Samples"
end
