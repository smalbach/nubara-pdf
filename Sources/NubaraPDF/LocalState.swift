import SwiftUI

/// `@State` is a macro in recent SDKs and its plugin ships only with Xcode.
/// Going through the property wrapper type lets the app build with just the Command Line Tools.
typealias LocalState<Value> = SwiftUI.State<Value>
