import XCTest

/// The native touch driver for the iOS benchmark (the counterpart of the Android UIAutomator driver
/// in bench/lib/android.js). It launches the installed benchmark app cold, then serves the app's
/// touch requests: the app posts `{id, action, target, ...}` to the data server's /control/need, this
/// test polls them, performs the touch through XCUITest (real HID events, so the native probe sees a
/// UITouchPhaseBegan), and acknowledges through /control/ack. Nothing is synthesized in JS.
///
/// Configuration comes from the environment (xcodebuild passes TEST_RUNNER_<NAME> as <NAME>):
///   BENCH_SERVER  http://<mac>:<port> as the device reaches it
///   BENCH_BUNDLE  bundle id of the variant to launch
///   BENCH_SUITE   suite id (e.g. feed, busy:chat)
///   BENCH_NETWORK network profile name
///   BENCH_TIMEOUT seconds for the whole suite (default 240)
final class LoomBenchUITests: XCTestCase {
  private var server = ""

  override func setUp() {
    continueAfterFailure = true
  }

  /// Opens the inline-views screen and taps the inline `Pressable`; the counter in the surrounding
  /// text must become `Taps: 1`. Run directly (not through the suite driver):
  ///   TEST_RUNNER_BENCH_BUNDLE=<bundle> xcodebuild test -only-testing:LoomBenchUITests/LoomBenchUITests/testInlineTap
  func testInlineTap() throws {
    let env = ProcessInfo.processInfo.environment
    server = env["BENCH_SERVER"] ?? "http://localhost:8099"
    let bundle = env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.stock"
    let app = XCUIApplication(bundleIdentifier: bundle)
    app.launchArguments = ["-BenchScreen", "inline", "-BenchServer", server]
    app.launch()

    XCTAssertTrue(
      app.staticTexts["Inline views"].waitForExistence(timeout: 15),
      "inline screen did not launch")

    // Diagnostic: a normal, accessibility-exposed Pressable on the same screen must react to an
    // XCUITest tap. If this works, tap injection is fine and an inline child not reacting is a
    // renderer/touch-delivery difference, not a test-harness problem.
    let resize = app.buttons["Resize"].firstMatch
    for _ in 0..<6 where !resize.exists { app.swipeUp() }
    if resize.waitForExistence(timeout: 5) {
      resize.tap()
      XCTAssertTrue(
        app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "40 DIP")).firstMatch
          .waitForExistence(timeout: 5),
        "resize button did not react either: tap injection is broken")
    }

    // The tap row is below the fold, and iOS does not expose a control inside `Text` to accessibility,
    // so tap it by coordinate after scrolling to the bottom. The offset is the pill's centre on the
    // iPhone 17 Pro simulator in this layout.
    // Scroll to the tap row, then tap the pill between "Tap" and "here" using the row's own frame, so
    // the position follows the layout instead of a fixed screen coordinate.
    let row = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "Taps: 0")).firstMatch
    for _ in 0..<8 where !row.exists {
      app.swipeUp()
    }
    XCTAssertTrue(row.waitForExistence(timeout: 8), "tap row not found")
    row.coordinate(withNormalizedOffset: CGVector(dx: 0.11, dy: 0.5)).tap()

    // The row's text carries the counter; after tapping the pill it becomes "… Taps: 1".
    let updated = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "Taps: 1")).firstMatch
    XCTAssertTrue(updated.waitForExistence(timeout: 8), "inline tap did not update the counter")
  }

  /// The LoomList iOS host scenarios (plan 17 item 8): a jump, a press, a prepend above the viewport, sticky
  /// headers, a 50k-row jump and a reorder drop, all through real touches. Run directly:
  ///   TEST_RUNNER_BENCH_BUNDLE=com.loombenchapp.bench.js xcodebuild test -only-testing:LoomBenchUITests/LoomBenchUITests/testLoomListHost
  func testLoomListHost() throws {
    let env = ProcessInfo.processInfo.environment
    let bundle = env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js"

    func launch(_ screen: String) -> XCUIApplication {
      let app = XCUIApplication(bundleIdentifier: bundle)
      app.launchArguments = ["-BenchScreen", screen, "-LoomJsRenderer", "loom"]
      app.launch()
      return app
    }
    func any(_ app: XCUIApplication, _ id: String) -> XCUIElement {
      return app.descendants(matching: .any).matching(identifier: id).firstMatch
    }
    func status(_ app: XCUIApplication) -> String {
      let node = any(app, "ll-status")
      _ = node.waitForExistence(timeout: 15)
      return node.label
    }
    func statusWhere(_ app: XCUIApplication, _ predicate: (String) -> Bool, _ timeout: TimeInterval = 10) -> Bool {
      let deadline = Date().addingTimeInterval(timeout)
      while Date() < deadline {
        if predicate(status(app)) { return true }
        usleep(200_000)
      }
      return false
    }
    func offset(_ label: String) -> Double {
      guard let range = label.range(of: "offset ") else { return -1 }
      let rest = label[range.upperBound...]
      let digits = rest.prefix { $0.isNumber || $0 == "." }
      return Double(digits) ?? -1
    }
    // A row is a Pressable, which accessibility exposes as one element labelled with its texts, not as static texts.
    func posts(_ app: XCUIApplication) -> XCUIElementQuery {
      return app.descendants(matching: .any).matching(NSPredicate(format: "label BEGINSWITH %@", "Post "))
    }
    func postText(_ app: XCUIApplication) -> XCUIElement {
      return posts(app).firstMatch
    }
    func hittablePost(_ app: XCUIApplication) -> XCUIElement? {
      return posts(app).allElementsBoundByIndex.first(where: { $0.isHittable })
    }

    // A jump inside the window: the rows of the new anchor are placed and the host shows them, not a blank hold. The
    // screen runs its three jumps within 3.5 s, faster than a device answers queries, so the furthest offset is checked.
    func maxOffset(_ label: String) -> Double {
      guard let range = label.range(of: "max ") else { return -1 }
      return Double(label[range.upperBound...].prefix { $0.isNumber || $0 == "." }) ?? -1
    }
    var app = launch("loomlist-selftest")
    XCTAssertTrue(statusWhere(app, { $0.contains("step 3") && maxOffset($0) > 20000 }, 15), "selftest jump: \(status(app))")
    XCTAssertTrue(postText(app).waitForExistence(timeout: 8), "selftest rows not visible after the jump")
    print("LOOMLIST selftest \(status(app))")
    app.terminate()

    // A toolbar jump, a row press, then a data replacement: the host must keep showing rows through all three.
    app = launch("loomlist-feed")
    _ = status(app)
    any(app, "ll-mid").tap()
    XCTAssertTrue(statusWhere(app, { offset($0) > 10000 }), "feed jump: \(status(app))")
    XCTAssertTrue(postText(app).waitForExistence(timeout: 8), "feed rows not visible after the jump")
    guard let pressRow = hittablePost(app) else {
      XCTFail("feed: no hittable row after the jump")
      return
    }
    pressRow.tap()
    XCTAssertTrue(statusWhere(app, { $0.contains("press 1/") }), "feed row press: \(status(app))")
    // A held touch is a long press, not a tap: the second counter moves.
    guard let longRow = hittablePost(app) else {
      XCTFail("feed: no hittable row for the long press")
      return
    }
    longRow.press(forDuration: 1.2)
    XCTAssertTrue(statusWhere(app, { $0.contains("press 1/1") }), "feed row long press: \(status(app))")
    any(app, "ll-replace").tap()
    XCTAssertTrue(statusWhere(app, { _ in postText(app).exists }), "feed replace: \(status(app))")
    print("LOOMLIST feed \(status(app))")
    app.terminate()

    // A prepend above the viewport: the list stays anchored at the end and the count grows.
    app = launch("loomlist-chat")
    let before = status(app)
    any(app, "ll-prepend").tap()
    XCTAssertTrue(statusWhere(app, { $0.contains("rows 320") && $0.contains("prepends 1") }), "chat prepend: \(status(app)) (was \(before))")
    print("LOOMLIST chat \(status(app))")
    app.terminate()

    // Sticky section headers: after scrolling, a header is pinned at the top of the list.
    app = launch("loomlist-sections")
    _ = status(app)
    XCTAssertTrue(app.staticTexts["Day 1"].waitForExistence(timeout: 10), "sections: Day 1 header missing")
    app.swipeUp()
    app.swipeUp()
    app.swipeUp()
    let header = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "Day ")).firstMatch
    XCTAssertTrue(header.exists, "sections: no header visible after scrolling")
    // The header is pinned at the list's top edge, which is right below the status line.
    let listTop = status(app).isEmpty ? header.frame.minY : any(app, "ll-status").frame.maxY
    XCTAssertLessThan(header.frame.minY, listTop + 24, "sections: header not pinned (\(header.frame))")
    print("LOOMLIST sections \(status(app))")
    app.terminate()

    // A jump over 50000 rows: the destination window is prepared before the offset moves.
    app = launch("loomlist-100k")
    _ = status(app)
    any(app, "ll-mid").tap()
    XCTAssertTrue(statusWhere(app, { offset($0) > 4_000_000 }, 15), "100k jump: \(status(app))")
    XCTAssertTrue(
      posts(app).matching(NSPredicate(format: "label BEGINSWITH %@", "Post 50000")).firstMatch.waitForExistence(timeout: 10),
      "100k rows not visible after the jump")
    print("LOOMLIST 100k \(status(app))")
    app.terminate()

    // A drag to reorder: long press a row, drag it down a few rows, drop; the app receives one reorder.
    app = launch("loomlist-reorder")
    _ = status(app)
    let rows = posts(app)
    XCTAssertTrue(rows.firstMatch.waitForExistence(timeout: 10), "reorder rows missing")
    rows.element(boundBy: 0).press(forDuration: 0.9, thenDragTo: rows.element(boundBy: 3))
    XCTAssertTrue(statusWhere(app, { $0.contains("drops 1") }, 12), "reorder drop: \(status(app))")
    print("LOOMLIST reorder \(status(app))")
    app.terminate()
  }

  /// A reorder drag under right-to-left: the first row sits at the right edge, so dragging it toward the left passes the
  /// rows after it. The screen forces RTL on its first launch, so it is launched twice.
  func testLoomListReorderRtl() throws {
    let env = ProcessInfo.processInfo.environment
    let bundle = env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js"
    func launch() -> XCUIApplication {
      let app = XCUIApplication(bundleIdentifier: bundle)
      app.launchArguments = ["-BenchScreen", "rtlx", "-LoomJsRenderer", "loom"]
      app.launch()
      return app
    }
    func any(_ app: XCUIApplication, _ id: String) -> XCUIElement {
      return app.descendants(matching: .any).matching(identifier: id).firstMatch
    }
    var app = launch()
    XCTAssertTrue(any(app, "rtl-order").waitForExistence(timeout: 20), "rtlx did not open")
    sleep(5)
    app.terminate()
    app = launch()
    let order = any(app, "rtl-order")
    XCTAssertTrue(order.waitForExistence(timeout: 20), "rtlx did not open after the relaunch")
    sleep(4)
    let first = any(app, "rtl-r-0")
    let third = any(app, "rtl-r-2")
    XCTAssertTrue(first.waitForExistence(timeout: 10) && third.waitForExistence(timeout: 10), "reorder rows missing")
    XCTAssertGreaterThan(first.frame.midX, third.frame.midX, "row 0 is not at the right in RTL")
    // Past the middle of the third row (its left side in RTL): a drop on the exact middle may count as either side.
    first.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
      .press(forDuration: 0.9, thenDragTo: third.coordinate(withNormalizedOffset: CGVector(dx: 0.2, dy: 0.5)))
    let expected = "1,2,0,3,4,5,6,7"
    let done = NSPredicate(format: "label == %@", expected)
    expectation(for: done, evaluatedWith: order, handler: nil)
    waitForExpectations(timeout: 12)
    print("LOOMLIST rtl reorder \(order.label)")
    app.terminate()
  }

  /// Snapping and content insets on the LoomList iOS host (plan 6.4): a fling ends exactly on a placed row or on an
  /// interval/offset target, and a top inset shows up in the event offset as -80. Matrix values come from the bench
  /// screens: rows are 100 tall, cards 120 wide, offsets [0, 250, 700].
  func testLoomListSnap() throws {
    let env = ProcessInfo.processInfo.environment
    let bundle = env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js"

    func launch(_ screen: String) -> XCUIApplication {
      let app = XCUIApplication(bundleIdentifier: bundle)
      app.launchArguments = ["-BenchScreen", screen, "-LoomJsRenderer", "loom"]
      app.launch()
      return app
    }
    func any(_ app: XCUIApplication, _ id: String) -> XCUIElement {
      return app.descendants(matching: .any).matching(identifier: id).firstMatch
    }
    func status(_ app: XCUIApplication) -> String {
      let node = any(app, "ll-status")
      _ = node.waitForExistence(timeout: 15)
      return node.label
    }
    func offset(_ label: String) -> Double {
      guard let range = label.range(of: "offset ") else { return .nan }
      let digits = label[range.upperBound...].prefix { $0.isNumber || $0 == "-" || $0 == "." }
      return Double(digits) ?? .nan
    }
    func maxOffset(_ label: String) -> Double {
      guard let range = label.range(of: "max ") else { return -1 }
      let digits = label[range.upperBound...].prefix { $0.isNumber || $0 == "-" }
      return Double(digits) ?? -1
    }
    func settled(_ app: XCUIApplication, _ predicate: (Double) -> Bool) -> Bool {
      let deadline = Date().addingTimeInterval(6)
      while Date() < deadline {
        if predicate(offset(status(app))) { return true }
        usleep(200_000)
      }
      return false
    }

    // Item snapping: every row is 100 tall, so the resting offset is a row top.
    var app = launch("loomlist-snap-items")
    _ = status(app)
    app.swipeUp()
    XCTAssertTrue(settled(app, { $0 > 0 && abs($0.truncatingRemainder(dividingBy: 100)) < 1 }), "item snap: \(status(app))")
    print("LOOMLIST snap-items \(status(app))")
    app.terminate()

    // Interval snapping: cards are 120 wide with no gaps or padding.
    app = launch("loomlist-snap-interval")
    _ = status(app)
    app.swipeLeft()
    XCTAssertTrue(settled(app, { $0 > 0 && abs($0.truncatingRemainder(dividingBy: 120)) < 1 }), "interval snap: \(status(app))")
    print("LOOMLIST snap-interval \(status(app))")
    app.terminate()

    // Offset snapping: the app's own stopping points. A slow drag projects before the last offset, so the target is
    // 250 or 700, not the list end.
    app = launch("loomlist-snap-offsets")
    _ = status(app)
    app.swipeUp(velocity: .slow)
    XCTAssertTrue(
      settled(app, { value in [250, 700].contains { abs(value - Double($0)) <= 1 } }),
      "offset snap: \(status(app))")
    print("LOOMLIST snap-offsets \(status(app))")
    app.terminate()

    // A top content inset of 80: the event offset includes it, so logical 40 reads as -40 (RN ScrollView semantics).
    app = launch("loomlist-inset")
    _ = status(app)
    XCTAssertTrue(settled(app, { abs($0 + 40) < 1 }), "content inset: \(status(app))")
    print("LOOMLIST inset \(status(app))")
    app.terminate()
  }

  /// Pull-to-refresh on the iOS host: a pull at the top fires the RefreshControl element's onRefresh, which the bench
  /// screen shows as a count.
  func testLoomListRefresh() throws {
    let env = ProcessInfo.processInfo.environment
    let bundle = env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js"
    let app = XCUIApplication(bundleIdentifier: bundle)
    app.launchArguments = ["-BenchScreen", "loomlist-refresh", "-LoomJsRenderer", "loom"]
    app.launch()
    let status = app.descendants(matching: .any).matching(identifier: "ll-status").firstMatch
    XCTAssertTrue(status.waitForExistence(timeout: 15), "refresh screen did not launch")
    // A pull-to-refresh is a slow drag past the control's threshold, not a fling.
    let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.3))
    let end = app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.85))
    start.press(forDuration: 0.1, thenDragTo: end, withVelocity: .slow, thenHoldForDuration: 0.2)
    let deadline = Date().addingTimeInterval(8)
    var label = status.label
    while Date() < deadline && !(label.contains("count 1") || label.contains("count 2") || label.contains("count 3")) {
      usleep(200_000)
      label = status.label
    }
    XCTAssertTrue(label.contains("count 1") || label.contains("count 2") || label.contains("count 3"),
                  "pull did not refresh: \(label)")
    print("LOOMLIST refresh \(label)")
  }

  /// Drives the bench check screens so the host's stale-frame check (LoomList `loomTestHooks`) sees scrolling,
  /// jumps and rebinds; the counts are read from the `LoomListCheck` log lines after the run.
  func testLoomListCheck() throws {
    let env = ProcessInfo.processInfo.environment
    let bundle = env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js"

    func launch(_ screen: String) -> XCUIApplication {
      let app = XCUIApplication(bundleIdentifier: bundle)
      app.launchArguments = ["-BenchScreen", screen, "-LoomJsRenderer", "loom"]
      app.launch()
      return app
    }
    func any(_ app: XCUIApplication, _ id: String) -> XCUIElement {
      return app.descendants(matching: .any).matching(identifier: id).firstMatch
    }
    func status(_ app: XCUIApplication) -> String {
      let node = any(app, "ll-status")
      _ = node.waitForExistence(timeout: 15)
      return node.label
    }

    var app = launch("loomlist-check-feed")
    _ = status(app)
    for _ in 0..<6 {
      app.swipeUp(velocity: .fast)
      usleep(400_000)
    }
    for _ in 0..<3 {
      app.swipeDown(velocity: .fast)
      usleep(400_000)
    }
    print("LOOMLIST check-feed \(status(app))")
    app.terminate()

    app = launch("loomlist-check-chat")
    _ = status(app)
    for _ in 0..<4 {
      app.swipeUp(velocity: .fast)
      usleep(400_000)
    }
    print("LOOMLIST check-chat \(status(app))")
    app.terminate()
  }

  /// Input frame sync (local measurement, Android counterpart: /Volumes/Data/loom-tmp/input/run.sh): 12
  /// keystrokes into the amount field, then 8 held taps on tap-target. The app's probe writes
  /// Documents/loom-input.log. Env: BENCH_BUNDLE, INPUT_ROUTE (input-format | input-format-signal, -multiline),
  /// INPUT_SYNC (1 | 0).
  func testInputFormat() throws {
    let env = ProcessInfo.processInfo.environment
    let app = XCUIApplication(bundleIdentifier: env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js")
    app.launchArguments = [
      "-BenchScreen", env["INPUT_ROUTE"] ?? "input-format-signal", "-LoomJsRenderer", "loom",
      "-LoomInputProbe", "1", "-LoomInputSync", env["INPUT_SYNC"] ?? "1", "-LoomInPlace", env["INPUT_IN_PLACE"] ?? "1",
    ]
    app.launch()
    // A UITextField, or a UITextView for the multiline routes.
    let field = app.descendants(matching: .any).matching(identifier: "input-format-field").firstMatch
    XCTAssertTrue(field.waitForExistence(timeout: 20), "amount field not found")
    field.tap()
    Thread.sleep(forTimeInterval: 1.5)
    for _ in 0..<12 {
      field.typeText("5")
      Thread.sleep(forTimeInterval: 0.5)
    }
    let tap = app.descendants(matching: .any)["tap-target"].firstMatch
    XCTAssertTrue(tap.waitForExistence(timeout: 5), "tap target not found")
    for _ in 0..<8 {
      tap.press(forDuration: 0.4)
      Thread.sleep(forTimeInterval: 0.5)
    }
    Thread.sleep(forTimeInterval: 2.0)
  }

  /// input-grow: a multiline field grows by a line per newline. Prints `GROW <bundle> <label>` after each step.
  func testInputGrow() throws {
    let env = ProcessInfo.processInfo.environment
    let app = XCUIApplication(bundleIdentifier: env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js")
    app.launchArguments = ["-BenchScreen", "input-grow", "-BenchServer", env["BENCH_SERVER"] ?? "http://localhost:8099"]
    app.launch()
    let field = app.descendants(matching: .any).matching(identifier: "input-grow-uncontrolled").firstMatch
    XCTAssertTrue(field.waitForExistence(timeout: 30))
    func label() -> String {
      app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'uncontrolled h='")).firstMatch.label
    }
    Thread.sleep(forTimeInterval: 1.0)
    print("GROW empty \(label())")
    field.tap()
    field.typeText("abcd")
    Thread.sleep(forTimeInterval: 0.7)
    print("GROW typed \(label())")
    for i in 1...3 {
      field.typeText("\n")
      Thread.sleep(forTimeInterval: 0.7)
      print("GROW enter\(i) \(label()) frame=\(field.frame.height) value=\((field.value as? String ?? "").debugDescription)")
    }
  }

  /// kav: samples the bar's top edge while the keyboard opens. Prints `KAV <bundle> y=[...]`.
  func testKav() throws {
    let env = ProcessInfo.processInfo.environment
    let app = XCUIApplication(bundleIdentifier: env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js")
    app.launchArguments = ["-BenchScreen", "kav", "-BenchServer", env["BENCH_SERVER"] ?? "http://localhost:8099"]
    app.launch()
    let field = app.descendants(matching: .any).matching(identifier: "kav-input").firstMatch
    XCTAssertTrue(field.waitForExistence(timeout: 30))
    Thread.sleep(forTimeInterval: 1.0)
    var ys: [Int] = [Int(field.frame.minY)]
    field.tap()
    let end = Date().addingTimeInterval(2.0)
    while Date() < end {
      ys.append(Int(field.frame.minY))
    }
    var compact: [Int] = []
    for y in ys where compact.last != y { compact.append(y) }
    print("KAV \(env["BENCH_BUNDLE"] ?? "js") y=\(compact)")
  }

  /// safe-area: the top of the content inside a SafeAreaView. Prints `SAFE <bundle> y=<minY>`.
  func testSafeArea() throws {
    let env = ProcessInfo.processInfo.environment
    let app = XCUIApplication(bundleIdentifier: env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js")
    app.launchArguments = ["-BenchScreen", "safe-area", "-BenchServer", env["BENCH_SERVER"] ?? "http://localhost:8099"]
    app.launch()
    let inner = app.descendants(matching: .any).matching(identifier: "safe-inner").firstMatch
    XCTAssertTrue(inner.waitForExistence(timeout: 30))
    Thread.sleep(forTimeInterval: 1.0)
    print("SAFE \(env["BENCH_BUNDLE"] ?? "js") y=\(Int(inner.frame.minY)) height=\(Int(inner.frame.height))")
  }

  /// The signals demo screen: display-only state must not re-render, a render-body read must, and
  /// the loomComponent row body must run once. Values are printed as `SIGNALS ...` for the report.
  ///   TEST_RUNNER_BENCH_BUNDLE=com.loombenchapp.bench.js xcodebuild test -only-testing:LoomBenchUITests/LoomBenchUITests/testSignals
  func testSignals() throws {
    let env = ProcessInfo.processInfo.environment
    server = env["BENCH_SERVER"] ?? "http://localhost:8099"
    let bundle = env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js"
    let app = XCUIApplication(bundleIdentifier: bundle)
    app.launchArguments = ["-BenchScreen", "signals", "-BenchServer", server, "-LoomJsRenderer", "loom"]
    app.launch()
    XCTAssertTrue(app.staticTexts["Signals"].waitForExistence(timeout: 20), "signals screen did not launch")

    func element(_ id: String) -> XCUIElement {
      app.descendants(matching: .any).matching(identifier: id).firstMatch
    }
    func text(_ id: String) -> String {
      let node = element(id)
      _ = node.waitForExistence(timeout: 8)
      return node.label
    }

    let inc = element("inc")
    XCTAssertTrue(inc.waitForExistence(timeout: 8), "increment button missing")
    for _ in 0..<5 {
      inc.tap()
    }
    let count = text("count")
    let renders = text("renders")
    let doubled = text("doubled")
    let big = element("big").exists
    print("SIGNALS count=\(count) renders=\(renders) doubled=\(doubled) big=\(big)")

    let plainInc = element("plain-inc")
    XCTAssertTrue(plainInc.waitForExistence(timeout: 8), "plain increment missing")
    for _ in 0..<5 {
      plainInc.tap()
    }
    print("SIGNALS plain-count=\(text("plain-count")) plain-renders=\(text("plain-renders"))")

    // Bound style: the toggle runs, the swatch's opacity changes (screenshots compared by the harness).
    try XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: NSTemporaryDirectory() + "signals-before.png"))
    element("fade-native-toggle").tap()
    element("fade-js-toggle").tap()
    try XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: NSTemporaryDirectory() + "signals-after.png"))

    // loomComponent: the row title updates, its body did not run again.
    element("row-toggle").tap()
    print("SIGNALS row-title=\(text("row-title")) row-runs=\(text("row-runs")) parent-renders=\(text("parent-renders"))")
  }

  /// One perf variant (A/B/C from BENCH_PERF): the screen drives 200 views for 5 s and the probe
  /// logs `frames`/`cpu` lines; the result is also on screen as `perf-result`.
  func testSignalsPerf() throws {
    let env = ProcessInfo.processInfo.environment
    server = env["BENCH_SERVER"] ?? "http://localhost:8099"
    let bundle = env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.js"
    let variant = env["BENCH_PERF"] ?? "B"
    let app = XCUIApplication(bundleIdentifier: bundle)
    app.launchArguments = [
      "-BenchScreen", "signals", "-BenchServer", server, "-BenchNetwork", variant,
      "-LoomJsRenderer", "loom",
    ]
    app.launch()
    let result = app.descendants(matching: .any).matching(identifier: "perf-result").firstMatch
    XCTAssertTrue(result.waitForExistence(timeout: 20), "perf card missing")
    let ready = NSPredicate(format: "label CONTAINS %@", "cpu label=signals-")
    expectation(for: ready, evaluatedWith: result)
    waitForExpectations(timeout: 25)
    print("PERF \(variant) \(result.label)")
  }

  func testRunSuite() throws {
    let env = ProcessInfo.processInfo.environment
    server = env["BENCH_SERVER"] ?? "http://localhost:8099"
    let bundle = env["BENCH_BUNDLE"] ?? "com.loombenchapp.bench.stock"
    let suite = env["BENCH_SUITE"] ?? "feed"
    let network = env["BENCH_NETWORK"] ?? "fast"
    let timeout = Double(env["BENCH_TIMEOUT"] ?? "240") ?? 240

    let app = XCUIApplication(bundleIdentifier: bundle)
    app.launchArguments = ["-BenchSuite", suite, "-BenchServer", server, "-BenchNetwork", network]
    // Arm settings from the runner (renderer, fold, list arm), space separated.
    app.launchArguments += (env["BENCH_ARGS"] ?? "").split(separator: " ").map(String.init)
    app.launch()

    // The first launch of a freshly installed variant asks for local-network access (the data server
    // runs on the Mac); the `prime` run accepts it so later console-driven launches are not blocked.
    if suite == "prime" {
      let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
      for label in ["Allow", "OK"] {
        let button = springboard.alerts.buttons[label]
        if button.waitForExistence(timeout: 8) {
          button.tap()
          break
        }
      }
    }

    var after = 0
    let deadline = Date().addingTimeInterval(timeout)
    while Date() < deadline {
      guard let reply = get("/control/needs?after=\(after)") else { continue }
      for need in (reply["needs"] as? [[String: Any]]) ?? [] {
        let id = need["id"] as? Int ?? 0
        perform(app, need)
        post("/control/ack", ["id": id])
        after = max(after, id)
      }
      if (reply["done"] as? Bool) == true { return }
    }
    XCTFail("suite \(suite) did not finish in \(timeout) s")
  }

  // ---- touches ------------------------------------------------------------------------------

  private func element(_ app: XCUIApplication, _ id: String) -> XCUIElement {
    let e = app.descendants(matching: .any).matching(identifier: id).firstMatch
    _ = e.waitForExistence(timeout: 5)
    return e
  }

  private func perform(_ app: XCUIApplication, _ need: [String: Any]) {
    let action = need["action"] as? String ?? ""
    let target = need["target"] as? String
    switch action {
    case "tap":
      if let t = target { element(app, t).tap() }
    case "longPress":
      if let t = target { element(app, t).press(forDuration: (need["ms"] as? Double ?? 600) / 1000) }
    case "fling":
      let count = need["count"] as? Int ?? 1
      let gap = need["gapMs"] as? Double ?? 600
      // The finger speed of the Android driver's swipe: `span` of the screen height in `ms`.
      let distance = (need["span"] as? Double ?? 0.5) * Double(app.frame.height)
      let velocity = XCUIGestureVelocity(CGFloat(distance / ((need["ms"] as? Double ?? 110) / 1000)))
      for i in 0..<count {
        if need["dir"] as? String == "up" { app.swipeUp(velocity: velocity) } else { app.swipeDown(velocity: velocity) }
        if i < count - 1 { usleep(UInt32(gap * 1000)) }
      }
    case "swipe":
      let dir = need["dir"] as? String ?? "up"
      let el = target.map { element(app, $0) }
      switch dir {
      case "up": el?.swipeUp() ?? app.swipeUp()
      case "down": el?.swipeDown() ?? app.swipeDown()
      case "left": el?.swipeLeft() ?? app.swipeLeft()
      default: el?.swipeRight() ?? app.swipeRight()
      }
    case "type":
      if let t = target { element(app, t).tap() }
      let delay = need["delayMs"] as? Double ?? 0
      for ch in (need["text"] as? String ?? "") {
        app.typeText(String(ch))
        if delay > 0 { usleep(UInt32(delay * 1000)) }
      }
    case "key":
      let count = need["count"] as? Int ?? 1
      let gap = need["gapMs"] as? Double ?? 0
      for i in 0..<count {
        switch need["key"] as? String {
        case "delete": app.typeText(XCUIKeyboardKey.delete.rawValue)
        case "enter": app.typeText("\n")
        default: goBack(app)
        }
        if i < count - 1 && gap > 0 { usleep(UInt32(gap * 1000)) }
      }
    default:
      XCTFail("unsupported action \(action)")
    }
  }

  // iOS has no back key: use the navigation bar's back button, else tap the top of the screen,
  // which is the backdrop of a bottom sheet (dismisses it).
  private func goBack(_ app: XCUIApplication) {
    let back = app.navigationBars.buttons.element(boundBy: 0)
    if back.exists && back.isHittable && back.identifier != "menu" {
      back.tap()
    } else {
      app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.06)).tap()
    }
  }

  // ---- server -------------------------------------------------------------------------------

  private func get(_ path: String) -> [String: Any]? {
    guard let url = URL(string: server + path) else { return nil }
    var out: [String: Any]?
    let sem = DispatchSemaphore(value: 0)
    var req = URLRequest(url: url)
    req.timeoutInterval = 30
    URLSession.shared.dataTask(with: req) { data, _, _ in
      if let data = data { out = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] }
      sem.signal()
    }.resume()
    sem.wait()
    return out
  }

  /// Native sources under real multi-finger input on the source-layout screen. Screenshots go to SHOT_DIR.
  func testSourceGestures() throws {
    let env = ProcessInfo.processInfo.environment
    let shots = env["SHOT_DIR"] ?? NSTemporaryDirectory()
    let app = XCUIApplication(bundleIdentifier: env["BENCH_BUNDLE"] ?? "org.reactjs.native.example.LoomBenchApp")
    app.launchArguments = ["-BenchScreen", "source-layout"]
    app.launch()
    let gbox = app.descendants(matching: .any)["gbox"]
    let drag = app.descendants(matching: .any)["drag"]
    XCTAssertTrue(gbox.waitForExistence(timeout: 20), "gbox missing")
    XCTAssertTrue(drag.waitForExistence(timeout: 5), "drag missing")
    func labels() -> String {
      app.staticTexts.allElementsBoundByIndex.map { $0.label }.filter { $0.contains("vx") || $0.hasPrefix("s ") || $0.contains("Hold") }.joined(separator: " | ")
    }
    func shot(_ name: String) {
      sleep(1)
      try? XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: "\(shots)/\(name).png"))
      print("STEP \(name): \(labels())")
    }
    print("FRAMES gbox \(gbox.frame) hittable \(gbox.isHittable) type \(gbox.elementType.rawValue) drag \(drag.frame) window \(app.windows.firstMatch.frame)")
    shot("g0-start")

    gbox.pinch(withScale: 1.5, velocity: 1)
    shot("g1-pinch")
    gbox.pinch(withScale: 1.3, velocity: 1)
    shot("g2-pinch-again")
    gbox.rotate(.pi / 6, withVelocity: 1)
    shot("g3-rotate")

    let c = drag.frame
    let mid = CGPoint(x: c.midX, y: c.midY)
    // One finger drags 100 pt right; at 0.5 s a second lands on the circle (moved ~50 by then) and moves with it.
    // The centroid jumps when it lands; the pan must not: total 100.
    synthesize([
      [(mid, 0), (CGPoint(x: mid.x + 50, y: mid.y), 0.5), (CGPoint(x: mid.x + 100, y: mid.y), 1.0), (nil, 1.1)],
      [(CGPoint(x: mid.x + 50, y: mid.y + 18), 0.55), (CGPoint(x: mid.x + 100, y: mid.y + 18), 1.0), (nil, 1.1)],
    ])
    shot("p1-finger-lands")
    // Two fingers on the circle drag 100 pt down together, onto the gesture box above the list.
    let m2 = CGPoint(x: drag.frame.midX, y: drag.frame.midY)
    synthesize([
      [(CGPoint(x: m2.x - 12, y: m2.y), 0), (CGPoint(x: m2.x - 12, y: m2.y - 100), 1.0), (nil, 1.1)],
      [(CGPoint(x: m2.x + 12, y: m2.y), 0), (CGPoint(x: m2.x + 12, y: m2.y - 100), 1.0), (nil, 1.1)],
    ])
    shot("p2-two-finger-pan")
  }

  /// Multi-finger input through XCTest's event synthesis: each path is [(point or nil to lift, offset s)].
  private func synthesize(_ paths: [[(CGPoint?, Double)]]) {
    typealias InitTouch = @convention(c) (AnyObject, Selector, CGPoint, Double) -> AnyObject
    typealias Move = @convention(c) (AnyObject, Selector, CGPoint, Double) -> Void
    typealias Lift = @convention(c) (AnyObject, Selector, Double) -> Void
    typealias InitRecord = @convention(c) (AnyObject, Selector, NSString, Int) -> AnyObject
    typealias Add = @convention(c) (AnyObject, Selector, AnyObject) -> Void
    typealias Synth = @convention(c) (AnyObject, Selector, AutoreleasingUnsafeMutablePointer<NSError?>?) -> Bool
    func imp<T>(_ cls: AnyClass, _ sel: String, _: T.Type) -> T {
      unsafeBitCast(class_getMethodImplementation(cls, NSSelectorFromString(sel))!, to: T.self)
    }
    func alloc(_ cls: AnyClass) -> AnyObject {
      (cls as! NSObject.Type).perform(NSSelectorFromString("alloc")).takeUnretainedValue()
    }
    let pathCls: AnyClass = NSClassFromString("XCPointerEventPath")!
    let recCls: AnyClass = NSClassFromString("XCSynthesizedEventRecord")!
    let record = imp(recCls, "initWithName:interfaceOrientation:", InitRecord.self)(
      alloc(recCls), NSSelectorFromString("initWithName:interfaceOrientation:"), "multi" as NSString, 1)
    for steps in paths {
      let (p0, t0) = steps[0]
      let path = imp(pathCls, "initForTouchAtPoint:offset:", InitTouch.self)(
        alloc(pathCls), NSSelectorFromString("initForTouchAtPoint:offset:"), p0!, t0)
      for (point, t) in steps.dropFirst() {
        if let point {
          imp(pathCls, "moveToPoint:atOffset:", Move.self)(path, NSSelectorFromString("moveToPoint:atOffset:"), point, t)
        } else {
          imp(pathCls, "liftUpAtOffset:", Lift.self)(path, NSSelectorFromString("liftUpAtOffset:"), t)
        }
      }
      imp(recCls, "addPointerEventPath:", Add.self)(record, NSSelectorFromString("addPointerEventPath:"), path)
    }
    var error: NSError?
    let ok = imp(recCls, "synthesizeWithError:", Synth.self)(record, NSSelectorFromString("synthesizeWithError:"), &error)
    XCTAssertTrue(ok, "synthesize failed: \(String(describing: error))")
  }

  private func post(_ path: String, _ body: [String: Any]) {
    guard let url = URL(string: server + path) else { return }
    var req = URLRequest(url: url)
    req.httpMethod = "POST"
    req.httpBody = try? JSONSerialization.data(withJSONObject: body)
    let sem = DispatchSemaphore(value: 0)
    URLSession.shared.dataTask(with: req) { _, _, _ in sem.signal() }.resume()
    sem.wait()
  }
}
