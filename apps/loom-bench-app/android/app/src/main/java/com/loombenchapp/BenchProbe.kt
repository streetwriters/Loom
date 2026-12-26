package com.loombenchapp

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Debug
import android.os.Handler
import android.os.HandlerThread
import android.os.Process
import android.os.SystemClock
import android.util.Log
import android.view.Choreographer
import android.view.FrameMetrics
import android.view.ViewGroup
import android.view.MotionEvent
import android.view.View
import android.view.ViewTreeObserver
import com.facebook.react.uimanager.util.ReactFindViewUtil
import org.json.JSONObject
import java.io.File
import java.util.concurrent.ConcurrentHashMap

/**
 * Native measurement for the real-world benchmark (see bench/run.js and src/bench/probe.ts).
 *
 * Every timestamp is milliseconds since the process was forked, on SystemClock.uptimeMillis(), the
 * time base of MotionEvent.getEventTime(). Lines go to logcat, tag LoomBench:
 *
 *   mark <name> id=<id> t=<ms>          a JS-requested point (taken on the calling thread)
 *   arm id=<id> t=<ms>                  the probe now watches for the view nativeID bench-ready:<id>
 *   content_in_window id=<id> t=<ms>    first pre-draw in which that view is attached and laid out
 *   content_drawn id=<id> t=<ms>        the draw pass that includes it
 *   frame_committed id=<id> t=<ms>      the end of the frame that holds that draw (FrameMetrics:
 *                                       intended vsync + total duration), i.e. handed to the display
 *   first_content t=<ms>                the end of the first frame with a row of `bench-list` and without the JS splash, the
 *                                       same point as `committed` of the Nucleus bench app
 *   down t=<ms>                         every ACTION_DOWN (event time)
 *   frames label=.. n=.. p50=.. ..      frame statistics of a window
 *   cpu label=.. mainMs=.. jsMs=..      per-thread CPU time of a window (schedstat)
 *   mem label=.. pssKb=.. ..            memory sample
 *   blank label=.. samples=.. blankFrames=.. maxPx=.. px_frames=.. meanPct=..
 *                                       blank area of the list `nativeID=bench-list`, sampled each vsync
 *                                       while a window is open (see BlankSampler)
 *
 * Display-callback "displayed" marks were misleading in the Notesnook work; draw and commit marks
 * were the reliable ones, so those are what is reported.
 */
object BenchProbe {
  private const val TAG = "LoomBench"

  @Volatile var intent: Intent? = null
  var variant: String = ""
  var jsOnMain: Boolean = false
  var loom: Boolean = false

  private val processStart = Process.getStartUptimeMillis()
  private val armed = ConcurrentHashMap.newKeySet<String>()
  private val awaitingCommit = ConcurrentHashMap<String, Long>() // id -> drawn time (nanoTime)
  private var clockOffsetNs = 0L // nanoTime - uptime*1e6, to read FrameMetrics' monotonic stamps
  private var frameThread: HandlerThread? = null
  private var rootView: View? = null

  fun since(): Long = SystemClock.uptimeMillis() - processStart

  fun line(text: String) {
    Log.i(TAG, text)
  }

  @Volatile private var mounted = false

  /**
   * A launch that stalls (no `host_mounted` 15 s after the process started) logs every thread's stack under the tag
   * LoomBenchHang, so a hang the runner reports as a timeout leaves its evidence in logcat.
   */
  fun watchStartup() {
    Thread({
      Thread.sleep(15_000)
      if (!mounted) {
        Log.w("LoomBenchHang", "no host_mounted after 15 s: thread stacks follow")
        for ((thread, stack) in Thread.getAllStackTraces()) {
          Log.w("LoomBenchHang", "thread ${thread.name} state=${thread.state}")
          for (frame in stack.take(40)) Log.w("LoomBenchHang", "    at $frame")
        }
      }
    }, "bench-startup-watch").apply { isDaemon = true }.start()
  }

  // Each JS/native mark is also a zero-length trace section, so it lines up with the other sections.
  fun mark(name: String, id: String) {
    if (name == "host_mounted") mounted = true
    if (name == "js_ready" && framesSinceContent < 0) framesSinceContent = 0
    android.os.Trace.beginSection("lb.mark $name")
    android.os.Trace.endSection()
    line("mark $name id=$id t=${since()}")
  }

  fun arm(id: String) {
    if (armed.add(id)) {
      line("arm id=$id t=${since()}")
    }
  }

  private fun systemProperty(name: String): String =
      try {
        Class.forName("android.os.SystemProperties").getMethod("get", String::class.java, String::class.java).invoke(null, name, "") as String
      } catch (e: Exception) {
        ""
      }

  /** The launch request: deep link (loombench://screen/<id>, loombench://suite/<id>) or extras. */
  fun config(): JSONObject {
    val i = intent
    val out = JSONObject()
    val data: Uri? = i?.data
    var screen = i?.getStringExtra("screen")
    var suite = i?.getStringExtra("suite")
    if (data != null && data.scheme == "loombench") {
      val id = data.path?.trim('/')?.takeIf { it.isNotEmpty() }
      when (data.host) {
        "screen" -> screen = screen ?: id
        "suite" -> suite = suite ?: id
      }
    }
    out.put("screen", screen)
    out.put("suite", suite)
    out.put("server", i?.getStringExtra("server") ?: data?.getQueryParameter("server") ?: "http://localhost:8099")
    out.put("network", i?.getStringExtra("network") ?: data?.getQueryParameter("network") ?: "fast")
    out.put("nocache", i?.getBooleanExtra("nocache", false) ?: false)
    out.put("plainImages", i?.getBooleanExtra("plainImages", false) ?: false)
    out.put("holdMs", i?.getIntExtra("holdMs", 0) ?: 0)
    out.put("snapshotVariant", i?.getIntExtra("snapshotVariant", 0) ?: 0)
    // Bench-only, as on iOS: render the chats list without LoomShell / keep a LoomShell not ready.
    out.put("noShell", i?.getBooleanExtra("noShell", false) ?: false)
    out.put("shellHoldMs", i?.getIntExtra("shellHoldMs", 0) ?: 0)
    // The checker launches with this so presence is deterministic across arms.
    out.put("freezePresence", i?.getBooleanExtra("freezePresence", false) ?: false)
    out.put("listArm", systemProperty("debug.loom.bench_list_arm"))
    out.put("variant", variant)
    out.put("jsOnMain", jsOnMain)
    out.put("loom", loom)
    out.put("platform", "android")
    return out
  }

  /**
   * `--ei jsprofile <ms>` (with optional `--ei jsprofileDelay <ms>`, default 2000): samples the
   * JavaScript stack with Hermes's sampling profiler for that window and writes a Chrome trace to
   * the app's external files dir (`.../files/jsprofile.json`), which `adb pull` reads on a release
   * build. Bench-only; does nothing without the extra. Summarize with bench/jsprofile-report.py.
   */
  private fun maybeProfileJs(activity: Activity) {
    val durationMs = activity.intent.getIntExtra("jsprofile", 0)
    if (durationMs <= 0) return
    val delayMs = activity.intent.getIntExtra("jsprofileDelay", 2000).toLong()
    val out = java.io.File(activity.getExternalFilesDir(null), "jsprofile.json")
    val handler = android.os.Handler(android.os.Looper.getMainLooper())
    handler.postDelayed(
        {
          com.facebook.hermes.instrumentation.HermesSamplingProfiler.enable()
          Log.i(TAG, "jsprofile start")
          handler.postDelayed(
              {
                com.facebook.hermes.instrumentation.HermesSamplingProfiler.disable()
                com.facebook.hermes.instrumentation.HermesSamplingProfiler.dumpSampledTraceToFile(
                    out.absolutePath)
                Log.i(TAG, "jsprofile written ${out.absolutePath}")
              },
              durationMs.toLong())
        },
        delayMs)
  }

  fun attach(activity: Activity) {
    maybeProfileJs(activity)
    val root = activity.window.decorView
    rootView = root
    clockOffsetNs = System.nanoTime() - SystemClock.uptimeMillis() * 1_000_000L
    root.viewTreeObserver.addOnPreDrawListener(
        object : ViewTreeObserver.OnPreDrawListener {
          override fun onPreDraw(): Boolean {
            onPreDraw(root)
            return true
          }
        })
    val thread = HandlerThread("bench-frames").also { it.start() }
    frameThread = thread
    activity.window.addOnFrameMetricsAvailableListener(
        { _, metrics, _ -> onFrame(metrics) }, Handler(thread.looper))
  }

  fun onTouch(event: MotionEvent) {
    if (event.actionMasked == MotionEvent.ACTION_DOWN) {
      line("down t=${event.eventTime - processStart}")
      synchronized(windows) {
        for (w in windows.values) {
          if (w.pendingTouch) {
            w.pendingTouch = false
            w.begin()
          }
        }
      }
    }
  }

  // ---- content marks -----------------------------------------------------------------------------

  /** Pre-draws after the screen said it is ready (`js_ready`) in which its `bench-list` may still appear. */
  private const val LIST_SEARCH_FRAMES = 30
  @Volatile private var framesSinceContent = -1
  private var listAttached = false
  private var listFirstRow = false
  private var firstContent = false
  private var listFilled = false

  private var listView: java.lang.ref.WeakReference<ViewGroup>? = null

  /**
   * The list's first mount: the first pre-draw with a row in the viewport, and the first with the viewport covered.
   * The search of the view tree stops once the list is found (it is kept) or soon after the screen said it is ready
   * without one: a per-frame search of the whole tree would weigh on every frame the bench measures.
   */
  private fun markListMount(root: View) {
    val list = listView?.get() ?: (ReactFindViewUtil.findView(root, "bench-list") as? ViewGroup)?.also {
      listView = java.lang.ref.WeakReference(it)
    }
    if (list == null) {
      if (framesSinceContent >= 0 && ++framesSinceContent > LIST_SEARCH_FRAMES) listFilled = true
      return
    }
    if (!list.isAttachedToWindow) return
    if (!listAttached) {
      listAttached = true
      line("list_attached t=${since()} h=${list.height}")
    }
    if (list.height <= 0) return
    val blank = BlankSampler.blankPx(list)
    if (!firstContent && android.os.Build.VERSION.SDK_INT >= 29 && blank < list.height && ReactFindViewUtil.findView(root, "bench-splash") == null) {
      firstContent = true
      root.viewTreeObserver.registerFrameCommitCallback { line("first_content t=${since()}") }
    }
    if (!listFirstRow && blank < list.height) {
      listFirstRow = true
      line("list_first_row t=${since()}")
    }
    if (!listFilled && blank == 0) {
      listFilled = true
      line("list_filled t=${since()}")
    }
  }

  /** Pre-draws a screen gets to show its `bench-ready` marker: a screen without one must not cost a tree walk per frame. */
  private const val READY_SEARCH_FRAMES = 240
  private var readySearchFrames = 0

  private fun onPreDraw(root: View) {
    if (!listFilled || !firstContent) markListMount(root)
    if (armed.isEmpty()) {
      readySearchFrames = 0
      return
    }
    if (++readySearchFrames > READY_SEARCH_FRAMES) {
      armed.clear()
      readySearchFrames = 0
      return
    }
    for (id in armed.toList()) {
      val view = ReactFindViewUtil.findView(root, "bench-ready:$id") ?: continue
      if (view.width <= 0 || !view.isAttachedToWindow) {
        continue
      }
      armed.remove(id)
      line("content_in_window id=$id t=${since()}")
      // The draw pass of this same frame: OnDraw runs right after pre-draw.
      val vto = view.viewTreeObserver
      vto.addOnDrawListener(
          object : ViewTreeObserver.OnDrawListener {
            override fun onDraw() {
              line("content_drawn id=$id t=${since()}")
              awaitingCommit[id] = System.nanoTime()
              view.post { view.viewTreeObserver.removeOnDrawListener(this) }
            }
          })
      view.invalidate()
    }
  }

  // ---- frames ------------------------------------------------------------------------------------

  private class Window(val label: String, var pendingTouch: Boolean) {
    val durations = ArrayList<Double>()
    var missed = 0
    var cpuBase: Map<Int, Long> = emptyMap()
    var startedAt = 0L
    var active = false
    val blank = BlankStats()

    fun begin() {
      active = true
      startedAt = SystemClock.uptimeMillis()
      cpuBase = cpuSnapshot().first
      BlankSampler.start()
      line("window_start label=$label t=${since()}")
    }
  }

  private val windows = LinkedHashMap<String, Window>()
  private var budgetMs = 1000.0 / 60

  fun setRefreshRate(hz: Float) {
    if (hz > 1f) budgetMs = 1000.0 / hz
  }

  private fun onFrame(m: FrameMetrics) {
    val totalMs = m.getMetric(FrameMetrics.TOTAL_DURATION) / 1e6
    val vsync = m.getMetric(FrameMetrics.INTENDED_VSYNC_TIMESTAMP)
    val end = vsync + m.getMetric(FrameMetrics.TOTAL_DURATION)
    if (awaitingCommit.isNotEmpty()) {
      for ((id, drawnNs) in awaitingCommit.entries.toList()) {
        if (end >= drawnNs && vsync <= drawnNs + 1_000_000L) {
          awaitingCommit.remove(id)
          line("frame_committed id=$id t=${(end - clockOffsetNs) / 1_000_000L - processStart}")
        }
      }
    }
    synchronized(windows) {
      for (w in windows.values) {
        if (w.active) {
          w.durations.add(totalMs)
          if (totalMs > budgetMs * 1.2) w.missed++
        }
      }
    }
  }

  fun windowStart(label: String, onTouch: Boolean) {
    // Zero-length marks bracket each measured window in the system trace (analysis of main-thread CPU).
    android.os.Trace.beginSection("lb.window+ $label"); android.os.Trace.endSection()
    val w = Window(label, onTouch)
    synchronized(windows) { windows[label] = w }
    if (!onTouch) w.begin()
  }

  fun windowStop(label: String) {
    android.os.Trace.beginSection("lb.window- $label"); android.os.Trace.endSection()
    val w = synchronized(windows) { windows.remove(label) } ?: return
    val d = w.durations.sorted()
    fun q(p: Double): Double = if (d.isEmpty()) 0.0 else d[((d.size - 1) * p).toInt()]
    val over32 = d.count { it >= 32.0 }
    line(
        "frames label=$label n=${d.size} p50=${"%.1f".format(q(0.5))} p90=${"%.1f".format(q(0.9))} " +
            "p99=${"%.1f".format(q(0.99))} max=${"%.1f".format(d.lastOrNull() ?: 0.0)} over32=$over32 " +
            "missed=${w.missed} budget=${"%.2f".format(budgetMs)} windowMs=${SystemClock.uptimeMillis() - w.startedAt}")
    BlankSampler.stop()
    line(w.blank.summary(w.label))
    val (now, names) = cpuSnapshot()
    var main = 0L
    var js = 0L
    var total = 0L
    for ((tid, ns) in now) {
      val delta = ns - (w.cpuBase[tid] ?: 0L)
      total += delta
      val name = names[tid] ?: ""
      if (tid == Process.myPid()) main += delta
      else if (Regex("mqt_v_js|mqt_js|JavaScript|loom-js").containsMatchIn(name)) js += delta
    }
    line("cpu label=$label mainMs=${main / 1_000_000} jsMs=${js / 1_000_000} totalMs=${total / 1_000_000}")
  }

  // CPU time per thread in ns (schedstat), plus thread names.
  private fun cpuSnapshot(): Pair<Map<Int, Long>, Map<Int, String>> {
    val times = HashMap<Int, Long>()
    val names = HashMap<Int, String>()
    File("/proc/self/task").listFiles()?.forEach { dir ->
      val tid = dir.name.toIntOrNull() ?: return@forEach
      runCatching {
        times[tid] = File(dir, "schedstat").readText().split(" ")[0].toLong()
        names[tid] = File(dir, "comm").readText().trim()
      }
    }
    return Pair(times, names)
  }

  /** Page faults and CPU ticks of this process so far. */
  fun faults(label: String) {
    val stat = java.io.File("/proc/self/stat").readText().substringAfterLast(')').trim().split(' ')
    line("[hostdump] faults label=$label minflt=${stat[7]} majflt=${stat[9]} utime=${stat[11]} stime=${stat[12]}")
    val (times, names) = cpuSnapshot()
    line("[hostdump] threads label=$label " + times.entries.filter { it.value > 1_000_000L }.joinToString(" ") { "${it.key}:${names[it.key]?.replace(' ', '_')}:${it.value / 1_000_000}" })
  }

  fun memory(label: String) {
    // Collect first: unreachable objects (the shadow nodes stock holds until a collection) must not count.
    // Native peers of collected Java objects are freed by cleaners after the collection: repeat until the native heap settles.
    var previous = -1L
    for (pass in 0 until 10) {
      // Not System.gc(): on Android it collects only after System.runFinalization().
      Runtime.getRuntime().gc()
      Runtime.getRuntime().runFinalization()
      Thread.sleep(300)
      val now = Debug.getNativeHeapAllocatedSize()
      if (previous >= 0 && Math.abs(now - previous) < 256 * 1024) break
      previous = now
    }
    val info = Debug.MemoryInfo()
    Debug.getMemoryInfo(info)
    val rt = Runtime.getRuntime()
    line(
        "mem label=$label pssKb=${info.totalPss} nativeKb=${Debug.getNativeHeapAllocatedSize() / 1024} " +
            "javaKb=${(rt.totalMemory() - rt.freeMemory()) / 1024} " +
            "pssJavaKb=${info.getMemoryStat("summary.java-heap")} pssNativeKb=${info.getMemoryStat("summary.native-heap")} " +
            "pssCodeKb=${info.getMemoryStat("summary.code")} pssStackKb=${info.getMemoryStat("summary.stack")} " +
            "pssGraphicsKb=${info.getMemoryStat("summary.graphics")} pssOtherKb=${info.getMemoryStat("summary.private-other")} " +
            "pssSystemKb=${info.getMemoryStat("summary.system")} t=${since()}")
  }

  /** What one window saw of the list's blank area (viewport pixels no visible, opaque row covers). */
  class BlankStats {
    var samples = 0
    var blankFrames = 0
    var maxPx = 0
    var pxFrames = 0L
    var pctSum = 0.0
    var noList = 0
    fun add(blankPx: Int, viewport: Int) {
      samples++
      if (blankPx > BLANK_FRAME_PX) blankFrames++
      if (blankPx > maxPx) maxPx = blankPx
      pxFrames += blankPx
      pctSum += if (viewport > 0) 100.0 * blankPx / viewport else 0.0
    }
    fun summary(label: String): String =
        "blank label=$label samples=$samples blankFrames=$blankFrames maxPx=$maxPx px_frames=$pxFrames " +
            "meanPct=${"%.3f".format(if (samples > 0) pctSum / samples else 0.0)} noList=$noList"
  }

  const val BLANK_FRAME_PX = 4

  /**
   * Once per vsync while any window is open: finds the view with nativeID `bench-list` (a LoomList host or a
   * ScrollView), takes the rows that are visible and opaque, and measures how much of the viewport they leave
   * uncovered. The same code reads every list arm, so the number is comparable.
   */
  private object BlankSampler : Choreographer.FrameCallback {
    private var running = false
    private var cached: View? = null

    fun start() {
      if (running) return
      running = true
      Choreographer.getInstance().postFrameCallback(this)
    }

    fun stop() {
      val anyActive = synchronized(windows) { windows.values.any { it.active } }
      if (!anyActive) {
        running = false
        cached = null
      }
    }

    override fun doFrame(frameTimeNanos: Long) {
      if (!running) return
      try {
        sample()
      } catch (_: RuntimeException) {
        // The view tree changed under the walk (a child removed mid-iteration): no sample for this frame.
        cached = null
      }
      Choreographer.getInstance().postFrameCallback(this)
    }

    private fun sample() {
      val root = rootView ?: return
      var list = cached
      if (list == null || !list.isAttachedToWindow) {
        list = ReactFindViewUtil.findView(root, "bench-list")
        cached = list
      }
      val stats = synchronized(windows) { windows.values.filter { it.active }.map { it.blank } }
      if (stats.isEmpty()) return
      if (list == null || list !is ViewGroup || list.height <= 0) {
        for (st in stats) st.noList++
        return
      }
      val blank = blankPx(list)
      if (blank > 0) {
        android.os.Trace.beginSection("lb.blank px=$blank")
        android.os.Trace.endSection()
      }
      for (st in stats) st.add(if (blank > 0) blank else 0, list.height)
    }

    /** Viewport pixels of `list` that no visible opaque row covers. */
    fun blankPx(list: ViewGroup): Int {
      val viewportTop = list.scrollY
      val viewportBottom = viewportTop + list.height
      var content: ViewGroup = list
      // A ScrollView keeps its rows in one content container; a LoomList host holds them itself.
      if (list.javaClass.simpleName != "LoomListView" && list.childCount == 1 && list.getChildAt(0) is ViewGroup) {
        content = list.getChildAt(0) as ViewGroup
      }
      val spans = ArrayList<IntArray>()
      collectRows(content, content.height, spans, 0, 0)
      spans.sortBy { it[0] }
      var covered = 0
      var cursor = viewportTop
      for (span in spans) {
        val from = maxOf(span[0], cursor)
        val to = minOf(span[1], viewportBottom)
        if (to > from) covered += to - from
        cursor = maxOf(cursor, to)
      }
      return list.height - covered
    }

    // Rows are the visible, opaque children; a child that spans most of the container is a wrapper. `origin` is the
    // group's top in the content's coordinates: a wrapper's children are placed relative to the wrapper.
    private fun collectRows(group: ViewGroup, height: Int, out: ArrayList<IntArray>, depth: Int, origin: Int) {
      for (i in 0 until group.childCount) {
        val child = group.getChildAt(i)
        if (child.visibility != View.VISIBLE || child.alpha < 0.05f || child.width <= 0 || child.height <= 0) continue
        val top = origin + child.top + child.translationY.toInt()
        if (depth < 2 && child is ViewGroup && height > 0 && child.height >= height * 0.8) {
          // A wrapper spanning most of the container holds the rows. A single row can also be that tall (a media post is
          // most of a viewport, a LoomList cell wraps its row): it covers its own area when it paints a background, so
          // count it as well as its children.
          if (child.background != null) out.add(intArrayOf(top, top + child.height))
          collectRows(child, height, out, depth + 1, top)
          continue
        }
        out.add(intArrayOf(top, top + child.height))
      }
    }
  }
}
