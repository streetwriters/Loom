package com.loom.rntester

import android.content.Intent
import android.content.res.Configuration
import android.graphics.Color
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.TextView
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import com.facebook.react.ReactActivity
import com.facebook.react.ReactActivityDelegate
import com.facebook.react.defaults.DefaultReactActivityDelegate
import org.json.JSONArray
import org.json.JSONObject

class MainActivity : ReactActivity() {
  private var sequence = 0

  override fun getMainComponentName(): String = "RNTesterApp"

  // Shown below transparent system bars when the window draws edge to edge.
  private fun updateBackgroundColor() {
    val dark = resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK == Configuration.UI_MODE_NIGHT_YES
    window?.setBackgroundDrawable(android.graphics.drawable.ColorDrawable(if (dark) Color.rgb(11, 6, 0) else Color.rgb(243, 248, 255)))
  }

  override fun onCreate(savedInstanceState: Bundle?) {
    super.onCreate(savedInstanceState)
    // RNTester's ReportFullyDrawnView removes it on its first layout.
    fullyDrawnReporter.addReporter()
    updateBackgroundColor()
    // Keeps the root view out of the system bars on every API level, as RNTester's own activity does.
    reactDelegate?.reactRootView?.let { rootView ->
      val insetsType = WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout()
      ViewCompat.setOnApplyWindowInsetsListener(rootView) { view, windowInsets ->
        val insets = windowInsets.getInsets(insetsType)
        view.layoutParams = (view.layoutParams as FrameLayout.LayoutParams).apply { setMargins(insets.left, insets.top, insets.right, insets.bottom) }
        WindowInsetsCompat.CONSUMED
      }
    }
  }

  override fun onConfigurationChanged(newConfig: Configuration) {
    super.onConfigurationChanged(newConfig)
    updateBackgroundColor()
  }

  override fun createReactActivityDelegate(): ReactActivityDelegate =
      DefaultReactActivityDelegate(this, mainComponentName)

  // <scheme>://probe/dump/<label>: the mounted native views, logged in numbered chunks for scripts/oracle-diff.mjs.
  override fun onNewIntent(intent: Intent) {
    super.onNewIntent(intent)
    val uri = intent.data ?: return
    if (uri.host == "probe" && uri.pathSegments.firstOrNull() == "scroll") {
      Handler(Looper.getMainLooper()).postDelayed({ scrollPage() }, 100)
      return
    }
    if (uri.host == "probe" && uri.pathSegments.firstOrNull() == "dump") {
      val label = uri.pathSegments.getOrNull(1) ?: "dump"
      Handler(Looper.getMainLooper()).postDelayed({ dumpViews(label) }, 700)
    }
  }

  // <scheme>://probe/scroll: scrolls the largest vertical scroll view by one page, for per-viewport screenshots.
  private fun scrollPage() {
    var best: View? = null
    fun visit(view: View) {
      val name = view.javaClass.simpleName
      if (name == "ReactScrollView" && (best == null || view.width * view.height > best!!.width * best!!.height)) best = view
      if (view is android.view.ViewGroup) for (i in 0 until view.childCount) visit(view.getChildAt(i))
    }
    visit(window.decorView)
    best?.let { it.scrollBy(0, it.height - (48 * resources.displayMetrics.density).toInt()) }
  }

  private val session = java.lang.Long.toString(System.nanoTime() % 1679616L, 36)

  private fun dumpViews(label: String) {
    val root = window.decorView.findViewById<View>(android.R.id.content)
    val snapshot = JSONObject().put("label", label).put("platform", "android").put("app", packageName).put("views", describe(root, "0", 0.0, 0.0))
    val text = snapshot.toString()
    OracleFiles.write(this, "${System.currentTimeMillis()}-native$session${++sequence}", text)
  }

  private fun describe(view: View, path: String, offsetX: Double, offsetY: Double): JSONObject {
    val density = resources.displayMetrics.density
    val location = IntArray(2)
    view.getLocationInWindow(location)
    fun dp(px: Int) = Math.round(px / density * 100.0) / 100.0
    val node = JSONObject()
        .put("path", path)
        .put("type", view.javaClass.simpleName)
        .put("frame", JSONArray(listOf(dp(location[0]) + offsetX, dp(location[1]) + offsetY, dp(view.width), dp(view.height))))
    if (view is TextView) {
      node.put("text", view.text.toString())
    } else if (view.javaClass.simpleName == "PreparedLayoutTextView") {
      // The paragraph view keeps its text in a prepared layout, internal to React Native.
      try {
        val prepared = view.javaClass.getMethod("getPreparedLayout").invoke(view)
        val layout = prepared?.javaClass?.getMethod("getLayout")?.invoke(prepared) as? android.text.Layout
        if (layout != null) node.put("text", layout.text.toString()).put("lines", layout.lineCount)
      } catch (_: Throwable) {}
    }
    view.contentDescription?.let { node.put("label", it.toString()) }
    (view.getTag(com.facebook.react.R.id.react_test_id) as? String)?.let { node.put("testID", it) }
    if (view.alpha != 1f) node.put("alpha", view.alpha.toDouble())
    if (view.visibility != View.VISIBLE) node.put("visibility", view.visibility)
    var childOffsetX = offsetX
    var childOffsetY = offsetY
    // A scroll container's children are reported in content space: the scroll offset is run-dependent and recorded apart.
    if (view.javaClass.simpleName.contains("ScrollView")) {
      node.put("scroll", JSONArray(listOf(dp(view.scrollX), dp(view.scrollY))))
      childOffsetX += dp(view.scrollX)
      childOffsetY += dp(view.scrollY)
    }
    if (view is ViewGroup) {
      val children = JSONArray()
      for (i in 0 until view.childCount) {
        val child = view.getChildAt(i)
        // Loom's zero-size insets probe is not part of the React view tree.
        if (child.javaClass.simpleName.isEmpty() && child.width == 0 && child.height == 0) continue
        children.put(describe(child, "$path/${children.length()}", childOffsetX, childOffsetY))
      }
      node.put("children", children)
    }
    return node
  }
}
