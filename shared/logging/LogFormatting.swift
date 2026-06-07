import Foundation

private let swiftiscsiProtocolLogTimeFormatter: DateFormatter = {
    let formatter = DateFormatter()
    formatter.dateFormat = "HH:mm:ss"
    return formatter
}()

private let swiftiscsiProtocolLogTimeWithMillisecondsFormatter: DateFormatter = {
    let formatter = DateFormatter()
    formatter.dateFormat = "HH:mm:ss.SSS"
    return formatter
}()

private let swiftiscsiExportLogTimestampFormatter: DateFormatter = {
    let formatter = DateFormatter()
    formatter.dateFormat = "yyyy-MM-dd HH:mm:ss.SSS"
    return formatter
}()

func swiftiscsiFormatProtocolLogTime(_ date: Date) -> String {
    swiftiscsiProtocolLogTimeFormatter.string(from: date)
}

func swiftiscsiFormatProtocolLogTimeWithMilliseconds(_ date: Date) -> String {
    swiftiscsiProtocolLogTimeWithMillisecondsFormatter.string(from: date)
}

func swiftiscsiFormatExportLogTimestamp(_ date: Date) -> String {
    swiftiscsiExportLogTimestampFormatter.string(from: date)
}
