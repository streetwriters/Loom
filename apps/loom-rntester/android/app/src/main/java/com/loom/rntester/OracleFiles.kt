package com.loom.rntester

import android.content.Context
import android.util.Log
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.bridge.ReactContextBaseJavaModule
import com.facebook.react.bridge.ReactMethod
import java.io.File

/** Oracle snapshots go to files the runner pulls; a file appears under its final name only once it is complete. */
object OracleFiles {
  fun write(context: Context, name: String, text: String) {
    val dir = File(context.getExternalFilesDir(null), "oracle").apply { mkdirs() }
    val partial = File(dir, "$name.part")
    partial.writeText(text)
    partial.renameTo(File(dir, "$name.json"))
    Log.i("RNTOracle", "snapshot ready $name")
  }
}

class OracleFileModule(private val context: ReactApplicationContext) : ReactContextBaseJavaModule(context) {
  override fun getName() = "RNTOracleFile"

  @ReactMethod
  fun write(name: String, text: String) = OracleFiles.write(context, name, text)
}
