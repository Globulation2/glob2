// SPDX-License-Identifier: GPL-3.0-or-later
//
// Apple's Declared Age Range (iOS, iPadOS and macOS 26+), the platform age
// signal of the App Store builds (src/app/AgeGate.h). The game asks for an
// age gate of 13 and learns only which side of it the player is on. The C++
// side declares glob2_request_age_range and polls for the answer on the game
// thread. Linked by the iOS Xcode project (platforms/mobile/ios.py) and by the
// Mac App Store client (CMakeLists.txt, distribution=app_store).
//
// The callback gets 0 unavailable (an older system, an error, or no window
// yet), 1 declined (the player or a parent chose not to share), 2 under 13,
// 3 aged 13 or over. It is called at most once, on any thread: the system has been
// seen never to answer, so the C++ side stops waiting after a while. Meanwhile it
// asks glob2_age_range_showing whether the player is busy with the system's sheet.

import Foundation
#if os(iOS)
import UIKit
#elseif os(macOS)
import AppKit
#endif

#if canImport(DeclaredAgeRange)
import DeclaredAgeRange
#endif

#if os(iOS)
@MainActor
private func presenter() -> UIViewController? {
    let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
    let window = scenes.flatMap { $0.windows }.first { $0.isKeyWindow } ?? scenes.first?.windows.first
    var controller = window?.rootViewController
    while let presented = controller?.presentedViewController {
        controller = presented
    }
    return controller
}
#elseif os(macOS)
@MainActor
private func presenter() -> NSWindow? {
    NSApplication.shared.keyWindow ?? NSApplication.shared.mainWindow ?? NSApplication.shared.windows.first
}
#endif

#if os(iOS)
@MainActor private weak var anchor: UIViewController?

/// The system presents its sheet from the anchor, inside the game's own scene,
/// which stays active; it presents nothing until the sheet is ready. An inactive
/// scene means some other system interface has the player's attention.
@MainActor
private func covered() -> Bool {
    guard let anchor else { return false }
    let scene = anchor.viewIfLoaded?.window?.windowScene
    return anchor.presentedViewController != nil || (scene.map { $0.activationState != .foregroundActive } ?? false)
}
#elseif os(macOS)
@MainActor private weak var anchor: NSWindow?

@MainActor
private func covered() -> Bool {
    guard let anchor else { return false }
    return anchor.attachedSheet != nil || !NSApplication.shared.isActive
}
#endif

/// Called on the game thread, which is the main thread on Apple systems.
@_cdecl("glob2_age_range_showing")
public func glob2AgeRangeShowing() -> Bool {
#if os(iOS) || os(macOS)
    guard Thread.isMainThread else { return false }
    return MainActor.assumeIsolated { covered() }
#else
    return false
#endif
}

#if canImport(DeclaredAgeRange)
/// The answer for an age gate of 13: under 13, 13 or over, or neither bound known.
@available(iOS 26.0, macOS 26.0, *)
private func code(for response: AgeRangeService.Response) -> Int32 {
    switch response {
    case .declinedSharing:
        return 1
    case .sharing(let range):
        if let upper = range.upperBound, upper < 13 {
            return 2
        }
        if let lower = range.lowerBound, lower >= 13 {
            return 3
        }
        return 0
    @unknown default:
        return 0
    }
}
#endif

@_cdecl("glob2_request_age_range")
public func glob2RequestAgeRange(_ done: @convention(c) (Int32) -> Void) {
#if canImport(DeclaredAgeRange) && (os(iOS) || os(macOS))
    guard #available(iOS 26.0, macOS 26.0, *) else {
        done(0)
        return
    }
    Task { @MainActor in
        guard let from = presenter() else {
            done(0)
            return
        }
        anchor = from
        do {
            done(code(for: try await AgeRangeService.shared.requestAgeRange(ageGates: 13, in: from)))
        } catch {
            done(0)
        }
    }
#else
    done(0)
#endif
}
