/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.runtime

import com.facebook.react.BaseReactPackage
import com.facebook.react.bridge.NativeModule
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.devsupport.LogBoxModule
import com.facebook.react.devsupport.interfaces.DevSupportManager
import com.facebook.react.module.annotations.ReactModuleList
import com.facebook.react.module.model.ReactModuleInfo
import com.facebook.react.module.model.ReactModuleInfoProvider
import com.facebook.react.modules.core.DefaultHardwareBackBtnHandler
import com.facebook.react.modules.core.DeviceEventManagerModule
import com.facebook.react.modules.core.ExceptionsManagerModule
import com.facebook.react.modules.core.HeadlessJsTaskSupportModule
import com.facebook.react.modules.debug.DevMenuModule
import com.facebook.react.modules.debug.DevSettingsModule
import com.facebook.react.modules.debug.SourceCodeModule
import com.facebook.react.modules.deviceinfo.DeviceInfoModule
import com.facebook.react.modules.systeminfo.AndroidInfoModule
import java.util.HashMap

@ReactModuleList(
    nativeModules =
        [
            AndroidInfoModule::class,
            DeviceInfoModule::class,
            DevMenuModule::class,
            DevSettingsModule::class,
            SourceCodeModule::class,
            LogBoxModule::class,
            DeviceEventManagerModule::class,
            ExceptionsManagerModule::class,
            HeadlessJsTaskSupportModule::class,
        ],
)
internal class CoreReactPackage(
    private val devSupportManager: DevSupportManager,
    private val hardwareBackBtnHandler: DefaultHardwareBackBtnHandler,
) : BaseReactPackage() {

  override fun getModule(name: String, reactContext: ReactApplicationContext): NativeModule? =
      when (name) {
        AndroidInfoModule.NAME -> AndroidInfoModule(reactContext)
        DeviceInfoModule.NAME -> DeviceInfoModule(reactContext)
        SourceCodeModule.NAME -> SourceCodeModule(reactContext)
        DevMenuModule.NAME -> DevMenuModule(reactContext, devSupportManager)
        DevSettingsModule.NAME -> DevSettingsModule(reactContext, devSupportManager)
        DeviceEventManagerModule.NAME ->
            DeviceEventManagerModule(reactContext, hardwareBackBtnHandler)

        LogBoxModule.NAME -> LogBoxModule(reactContext, devSupportManager)
        ExceptionsManagerModule.NAME -> ExceptionsManagerModule(devSupportManager)
        HeadlessJsTaskSupportModule.NAME -> HeadlessJsTaskSupportModule(reactContext)
        else -> null
      }

  override fun getReactModuleInfoProvider(): ReactModuleInfoProvider {
    // A table, not `@ReactModule` reads: reflection over the modules costs milliseconds on a low-end phone's first
    // launch, on the thread that starts the JavaScript runtime. The names are the modules' compile-time constants.
    val modules = arrayOf(
        AndroidInfoModule.NAME to AndroidInfoModule::class.java.name,
        DeviceInfoModule.NAME to DeviceInfoModule::class.java.name,
        SourceCodeModule.NAME to SourceCodeModule::class.java.name,
        DevMenuModule.NAME to DevMenuModule::class.java.name,
        DevSettingsModule.NAME to DevSettingsModule::class.java.name,
        DeviceEventManagerModule.NAME to DeviceEventManagerModule::class.java.name,
        LogBoxModule.NAME to LogBoxModule::class.java.name,
        ExceptionsManagerModule.NAME to ExceptionsManagerModule::class.java.name,
        HeadlessJsTaskSupportModule.NAME to HeadlessJsTaskSupportModule::class.java.name,
    )
    val reactModuleInfoMap: MutableMap<String, ReactModuleInfo> = HashMap(modules.size * 2)
    for ((name, className) in modules) {
      reactModuleInfoMap[name] = ReactModuleInfo(name, className, false, false, false, true)
    }
    return ReactModuleInfoProvider { reactModuleInfoMap }
  }
}
