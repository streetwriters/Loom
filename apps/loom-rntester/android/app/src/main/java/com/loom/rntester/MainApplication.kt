package com.loom.rntester

import android.app.Application
import com.facebook.fbreact.specs.SampleLegacyModule
import com.facebook.fbreact.specs.SampleTurboModule
import com.facebook.react.BaseReactPackage
import com.facebook.react.PackageList
import com.facebook.react.ReactApplication
import com.facebook.react.ReactHost
import com.facebook.react.ReactNativeApplicationEntryPoint.loadReactNative
import com.facebook.react.ReactPackage
import com.facebook.react.bridge.NativeModule
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.defaults.DefaultReactHost.getDefaultReactHost
import com.facebook.react.internal.featureflags.ReactNativeFeatureFlags
import com.facebook.react.internal.featureflags.ReactNativeFeatureFlagsOverrides_RNOSS_Stable_Android
import com.facebook.react.internal.featureflags.ReactNativeFeatureFlagsProvider
import com.facebook.react.module.model.ReactModuleInfo
import com.facebook.react.module.model.ReactModuleInfoProvider
import com.facebook.react.uiapp.component.MyLegacyViewManager
import com.facebook.react.uiapp.component.MyNativeViewManager
import com.facebook.react.uiapp.component.ReportFullyDrawnViewManager
import com.facebook.react.uimanager.ViewManager

class MainApplication : Application(), ReactApplication {
  override val reactHost: ReactHost by lazy {
    getDefaultReactHost(
        context = applicationContext,
        packageList =
            PackageList(this).packages.apply {
              add(
                  object : BaseReactPackage() {
                    override fun getModule(name: String, reactContext: ReactApplicationContext): NativeModule? =
                        when (name) {
                          SampleTurboModule.NAME -> SampleTurboModule(reactContext)
                          SampleLegacyModule.NAME -> SampleLegacyModule(reactContext)
                          else -> null
                        }

                    override fun getReactModuleInfoProvider(): ReactModuleInfoProvider =
                        ReactModuleInfoProvider {
                          mapOf(
                              SampleTurboModule.NAME to
                                  ReactModuleInfo(SampleTurboModule.NAME, "SampleTurboModule", false, false, false, true),
                              SampleLegacyModule.NAME to
                                  ReactModuleInfo(SampleLegacyModule.NAME, "SampleLegacyModule", false, false, false, false),
                          )
                        }
                  })
              add(
                  object : ReactPackage {
                    override fun createNativeModules(c: ReactApplicationContext): List<NativeModule> = listOf(OracleFileModule(c))

                    override fun createViewManagers(c: ReactApplicationContext): List<ViewManager<*, *>> =
                        listOf(ReportFullyDrawnViewManager(), MyNativeViewManager(), MyLegacyViewManager(c))
                  })
            })
  }

  override fun onCreate() {
    super.onCreate()
    loadReactNative(this)
    // The observer APIs are off by default in React Native.
    ReactNativeFeatureFlags.dangerouslyForceOverride(
        object : ReactNativeFeatureFlagsProvider by ReactNativeFeatureFlagsOverrides_RNOSS_Stable_Android() {
          override fun enableIntersectionObserverByDefault(): Boolean = true

          override fun enableMutationObserverByDefault(): Boolean = true

          override fun enableResizeObserverByDefault(): Boolean = true
        })
  }
}
