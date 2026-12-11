# Loom: assets/loom/view-managers.txt records view manager names by ReactPackage class name (read before R8),
# and the app looks packages up by their runtime class name, so those names must survive minification.
-keepnames class * implements com.facebook.react.ReactPackage
-keepnames class * extends com.facebook.react.BaseReactPackage
-keepnames class * extends com.facebook.react.TurboReactPackage

# assets/loom/prop-appliers.txt records view manager classes by name (read before R8), and LoomPropApplier looks them up
# by their runtime class name. A renamed class is not found and is analyzed at run time instead.
-keepnames class * extends com.facebook.react.uimanager.ViewManager
