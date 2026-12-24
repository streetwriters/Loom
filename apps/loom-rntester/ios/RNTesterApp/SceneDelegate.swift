import React
import React_RCTAppDelegate
import RNTesterHost
import ReactAppDependencyProvider
import UIKit

class SceneDelegate: RNTesterFactoryDelegate, UIWindowSceneDelegate {
  var window: UIWindow?
  var reactNativeFactory: RCTReactNativeFactory?

  func scene(
    _ scene: UIScene,
    willConnectTo session: UISceneSession,
    options connectionOptions: UIScene.ConnectionOptions
  ) {
    guard let windowScene = scene as? UIWindowScene else {
      return
    }

    // The JS probe logs through console.log, which a Release build does not print: forward its lines.
    RCTSetLogFunction { _, _, _, _, message in
      guard let message, message.contains("[oracle-file ") else { return }
      // "[oracle-file <name>] <json>": the probe's snapshot, written whole to the app's Documents.
      guard let close = message.firstIndex(of: "]"), let open = message.range(of: "[oracle-file ") else { return }
      let name = String(message[open.upperBound..<close])
      NativeProbe.write(name, String(message[message.index(after: close)...].dropFirst()))
    }
    dependencyProvider = RCTAppDependencyProvider()
    reactNativeFactory = RCTReactNativeFactory(delegate: self)
    RNTesterFactoryDelegate.enableObservers()
    rootViewFactory = reactNativeFactory?.rootViewFactory
    window = UIWindow(windowScene: windowScene)
    
    #if DEBUG
    let devMenuConfiguration = RCTDevMenuConfiguration(
      devMenuEnabled: true,
      shakeGestureEnabled: true,
      keyboardShortcutsEnabled: true
    )
    reactNativeFactory?.devMenuConfiguration = devMenuConfiguration
    #endif
    
    for context in connectionOptions.urlContexts { NativeProbe.handle(context.url, in: window) }
    reactNativeFactory?.startReactNative(
      withModuleName: "RNTesterApp",
      in: window,
      initialProperties: nil,
      connectionOptions: connectionOptions
    )

   
  }

  func scene(_ scene: UIScene, openURLContexts URLContexts: Set<UIOpenURLContext>) {
    RCTLinkingManager.scene(scene, openURLContexts: URLContexts)
    for context in URLContexts { NativeProbe.handle(context.url, in: window) }
  }

  func scene(_ scene: UIScene, continue userActivity: NSUserActivity) {
    RCTLinkingManager.scene(scene, continue: userActivity)
  }

  override func bundleURL() -> URL? {
    #if DEBUG
    // On a device, React Native's build step writes the Mac's address to ip.txt. This app's Metro
    // runs on 8088 by default (8081 is often taken by another project's dev server); the launch
    // environment's RCT_METRO_PORT (React Native's own name for it) picks another port, for a second Metro.
    let port = ProcessInfo.processInfo.environment["RCT_METRO_PORT"] ?? "8088"
    if let path = Bundle.main.path(forResource: "ip", ofType: "txt"),
       let ip = try? String(contentsOfFile: path, encoding: .utf8)
         .trimmingCharacters(in: .whitespacesAndNewlines),
       !ip.isEmpty {
      RCTBundleURLProvider.sharedSettings().jsLocation = "\(ip):\(port)"
    } else {
      // Simulator: the Mac is localhost.
      RCTBundleURLProvider.sharedSettings().jsLocation = "localhost:\(port)"
    }
    return RCTBundleURLProvider.sharedSettings().jsBundleURL(forBundleRoot: "index")
    #else
    return Bundle.main.url(forResource: "main", withExtension: "jsbundle")
    #endif
  }
}

/// <scheme>://probe/dump/<label>: the mounted native views, logged in numbered chunks for scripts/oracle-diff.mjs.
enum NativeProbe {
  private static var sequence = 0
  private static let session = String(Int.random(in: 100000...999999), radix: 36)

  static func handle(_ url: URL, in window: UIWindow?) {
    guard url.host == "probe" else { return }
    let parts = url.pathComponents.filter { $0 != "/" }
    if parts.first == "scroll" {
      DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { scrollPage(window) }
      return
    }
    guard parts.first == "dump" else { return }
    let label = parts.count > 1 ? parts[1] : "dump"
    DispatchQueue.main.asyncAfter(deadline: .now() + 0.7) { dump(label, window) }
  }

  /// <scheme>://probe/scroll: scrolls the largest vertical scroll view by one page, for per-viewport screenshots.
  private static func scrollPage(_ window: UIWindow?) {
    var best: UIScrollView?
    func visit(_ view: UIView) {
      if let scroll = view as? UIScrollView, scroll.contentSize.height > scroll.bounds.height,
        best == nil || scroll.bounds.width * scroll.bounds.height > best!.bounds.width * best!.bounds.height {
        best = scroll
      }
      view.subviews.forEach(visit)
    }
    guard let root = window?.rootViewController?.view else { return }
    visit(root)
    guard let scroll = best else { return }
    let maxY = scroll.contentSize.height - scroll.bounds.height + scroll.adjustedContentInset.bottom
    let y = min(maxY, scroll.contentOffset.y + scroll.bounds.height - 48)
    scroll.setContentOffset(CGPoint(x: scroll.contentOffset.x, y: y), animated: false)
  }

  private static func dump(_ label: String, _ window: UIWindow?) {
    guard let root = window?.rootViewController?.view else { return }
    let snapshot: [String: Any] = [
      "label": label, "platform": "ios", "app": Bundle.main.bundleIdentifier ?? "",
      "views": describe(root, path: "0", offset: .zero),
    ]
    guard let data = try? JSONSerialization.data(withJSONObject: snapshot), let text = String(data: data, encoding: .utf8) else { return }
    sequence += 1
    write("\(Int(Date().timeIntervalSince1970 * 1000))-native\(session)\(sequence)", text)
  }

  /// Writes a snapshot to Documents/oracle under its final name only once it is complete.
  static func write(_ name: String, _ text: String) {
    guard let documents = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first else { return }
    let directory = documents.appendingPathComponent("oracle")
    try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
    let partial = directory.appendingPathComponent("\(name).part")
    let final = directory.appendingPathComponent("\(name).json")
    guard (try? text.write(to: partial, atomically: false, encoding: .utf8)) != nil else { return }
    try? FileManager.default.moveItem(at: partial, to: final)
    NSLog("snapshot ready %@", name)
  }

  private static func round2(_ value: CGFloat) -> Double { (Double(value) * 100).rounded() / 100 }

  private static func describe(_ view: UIView, path: String, offset: CGPoint) -> [String: Any] {
    let frame = view.convert(view.bounds, to: nil)
    var node: [String: Any] = [
      "path": path,
      "type": String(describing: type(of: view)),
      "frame": [round2(frame.minX + offset.x), round2(frame.minY + offset.y), round2(frame.width), round2(frame.height)],
    ]
    if let label = view as? UILabel {
      node["text"] = label.text ?? ""
    } else if let field = view as? UITextField {
      node["text"] = field.text ?? ""
    } else if let text = view as? UITextView {
      node["text"] = text.text ?? ""
    } else if view.responds(to: Selector(("attributedText"))), let value = view.value(forKey: "attributedText") as? NSAttributedString {
      node["text"] = value.string
    }
    if let label = view.accessibilityLabel, !label.isEmpty { node["label"] = label }
    if let id = view.accessibilityIdentifier, !id.isEmpty { node["testID"] = id }
    if view.alpha != 1 { node["alpha"] = Double(view.alpha) }
    if view.isHidden { node["visibility"] = 4 }
    if let imageView = view as? UIImageView {
      node["image"] = imageView.image.map { [round2($0.size.width), round2($0.size.height)] } ?? []
    }
    var childOffset = offset
    // A scroll container's children are reported in content space: the scroll offset is run-dependent and recorded apart.
    if let scroll = view as? UIScrollView {
      node["scroll"] = [round2(scroll.contentOffset.x), round2(scroll.contentOffset.y)]
      let inset = scroll.adjustedContentInset
      node["inset"] = [round2(inset.top), round2(inset.left), round2(inset.bottom), round2(inset.right)]
      childOffset.x += scroll.contentOffset.x
      childOffset.y += scroll.contentOffset.y
    }
    node["children"] = view.subviews.enumerated().map { describe($1, path: "\(path)/\($0)", offset: childOffset) }
    return node
  }
}
