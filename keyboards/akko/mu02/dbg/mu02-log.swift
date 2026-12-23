// Shows and saves the debug log of an Akko MU02 running the "debug" firmware.
//
//   swift mu02-log.swift [file]
//
// Leave it running: it finds the keyboard again after every sleep, freeze or replug.
// Without a file name it writes mu02-log-<date>.txt in the current folder. Ctrl+C stops it.

import Foundation
import IOKit.hid

final class LogReader {
    let file: FileHandle
    let clock = DateFormatter()
    var line: [UInt8] = []

    init(path: String) {
        if !FileManager.default.fileExists(atPath: path) {
            _ = FileManager.default.createFile(atPath: path, contents: nil)
        }
        guard let handle = FileHandle(forWritingAtPath: path) else {
            print("Cannot write to \(path)")
            exit(1)
        }
        handle.seekToEndOfFile()
        file = handle
        clock.locale = Locale(identifier: "en_US_POSIX")
        clock.dateFormat = "yyyy-MM-dd HH:mm:ss.SSS"
    }

    func write(_ text: String) {
        let data = Data("\(clock.string(from: Date()))  \(text)\n".utf8)
        FileHandle.standardOutput.write(data)
        file.write(data)
    }

    func receive(_ bytes: UnsafeBufferPointer<UInt8>) {
        for byte in bytes where byte != 0 && byte != 13 {
            if byte == 10 {
                write(String(decoding: line, as: UTF8.self))
                line.removeAll()
            } else {
                line.append(byte)
            }
        }
    }
}

let start = DateFormatter()
start.locale = Locale(identifier: "en_US_POSIX")
start.dateFormat = "yyyyMMdd-HHmmss"
let path = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "mu02-log-\(start.string(from: Date())).txt"
let reader = LogReader(path: path)
let context = Unmanaged.passUnretained(reader).toOpaque()

let manager = IOHIDManagerCreate(kCFAllocatorDefault, IOOptionBits(kIOHIDOptionsTypeNone))
let match: [String: Any] = [
    kIOHIDVendorIDKey: 0x342D,
    kIOHIDProductIDKey: 0xE4CC,
    kIOHIDPrimaryUsagePageKey: 0xFF31, // QMK console
    kIOHIDPrimaryUsageKey: 0x0074
]
IOHIDManagerSetDeviceMatching(manager, match as CFDictionary)

IOHIDManagerRegisterDeviceMatchingCallback(manager, { context, _, _, _ in
    guard let context = context else { return }
    Unmanaged<LogReader>.fromOpaque(context).takeUnretainedValue().write("--- keyboard log connected")
}, context)
IOHIDManagerRegisterDeviceRemovalCallback(manager, { context, _, _, _ in
    guard let context = context else { return }
    let reader = Unmanaged<LogReader>.fromOpaque(context).takeUnretainedValue()
    reader.line.removeAll()
    reader.write("--- keyboard log disconnected (asleep, restarted or unplugged)")
}, context)
IOHIDManagerRegisterInputReportCallback(manager, { context, _, _, _, _, report, length in
    guard let context = context, length > 0 else { return }
    let reader = Unmanaged<LogReader>.fromOpaque(context).takeUnretainedValue()
    reader.receive(UnsafeBufferPointer(start: report, count: length))
}, context)

IOHIDManagerScheduleWithRunLoop(manager, CFRunLoopGetMain(), CFRunLoopMode.defaultMode.rawValue)
let result = IOHIDManagerOpen(manager, IOOptionBits(kIOHIDOptionsTypeNone))
if result != kIOReturnSuccess {
    print("macOS refused access (\(String(format: "%08x", UInt32(bitPattern: result)))). Allow Terminal in System Settings > Privacy & Security > Input Monitoring, then reopen Terminal.")
}
print("Saving to \(path). Waiting for the keyboard. Press Ctrl+C to stop.")
CFRunLoopRun()
