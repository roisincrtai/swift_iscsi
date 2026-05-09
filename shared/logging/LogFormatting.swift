import Foundation

private let hpiscsiProtocolLogTimeFormatter: DateFormatter = {
    let formatter = DateFormatter()
    formatter.dateFormat = "HH:mm:ss"
    return formatter
}()

private let hpiscsiProtocolLogTimeWithMillisecondsFormatter: DateFormatter = {
    let formatter = DateFormatter()
    formatter.dateFormat = "HH:mm:ss.SSS"
    return formatter
}()

private let hpiscsiExportLogTimestampFormatter: DateFormatter = {
    let formatter = DateFormatter()
    formatter.dateFormat = "yyyy-MM-dd HH:mm:ss.SSS"
    return formatter
}()

func hpiscsiFormatProtocolLogTime(_ date: Date) -> String {
    hpiscsiProtocolLogTimeFormatter.string(from: date)
}

func hpiscsiFormatProtocolLogTimeWithMilliseconds(_ date: Date) -> String {
    hpiscsiProtocolLogTimeWithMillisecondsFormatter.string(from: date)
}

func hpiscsiFormatExportLogTimestamp(_ date: Date) -> String {
    hpiscsiExportLogTimestampFormatter.string(from: date)
}
