import Foundation

private let cetusiscsiProtocolLogTimeFormatter: DateFormatter = {
    let formatter = DateFormatter()
    formatter.dateFormat = "HH:mm:ss"
    return formatter
}()

private let cetusiscsiProtocolLogTimeWithMillisecondsFormatter: DateFormatter = {
    let formatter = DateFormatter()
    formatter.dateFormat = "HH:mm:ss.SSS"
    return formatter
}()

private let cetusiscsiExportLogTimestampFormatter: DateFormatter = {
    let formatter = DateFormatter()
    formatter.dateFormat = "yyyy-MM-dd HH:mm:ss.SSS"
    return formatter
}()

func cetusiscsiFormatProtocolLogTime(_ date: Date) -> String {
    cetusiscsiProtocolLogTimeFormatter.string(from: date)
}

func cetusiscsiFormatProtocolLogTimeWithMilliseconds(_ date: Date) -> String {
    cetusiscsiProtocolLogTimeWithMillisecondsFormatter.string(from: date)
}

func cetusiscsiFormatExportLogTimestamp(_ date: Date) -> String {
    cetusiscsiExportLogTimestampFormatter.string(from: date)
}
