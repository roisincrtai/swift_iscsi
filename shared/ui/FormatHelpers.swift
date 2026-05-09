import Foundation

/// Format byte count (UInt64) to human-readable string — used across all UI views
/// Matches Qt's formatBytes(uint64_t) pattern
func formatBytes(_ bytes: UInt64) -> String {
    if bytes < 1024 { return "\(bytes) B" }
    else if bytes < 1024 * 1024 { return String(format: "%.1f KB", Double(bytes) / 1024) }
    else if bytes < 1024 * 1024 * 1024 { return String(format: "%.1f MB", Double(bytes) / (1024*1024)) }
    else { return String(format: "%.2f GB", Double(bytes) / (1024*1024*1024)) }
}

/// Format byte values with SI/Binary suffixes (K, M, G, T)
/// Matches the Qt formatValue pattern for throughput metrics
func formatBytes(_ bytes: Double) -> String {
    if bytes >= 1_000_000_000 {
        return String(format: "%.1fG", bytes / 1_000_000_000)
    } else if bytes >= 10_000_000 {
        return String(format: "%.0fM", bytes / 1_000_000)
    } else if bytes >= 1_000_000 {
        return String(format: "%.1fM", bytes / 1_000_000)
    } else if bytes >= 10_000 {
        return String(format: "%.0fK", bytes / 1_000)
    } else if bytes >= 1_000 {
        return String(format: "%.1fK", bytes / 1_000)
    } else if bytes >= 10 {
        return String(format: "%.0f", bytes)
    } else {
        return String(format: "%.2f", bytes)
    }
}

/// Format operation counts with K/M suffixes
/// Used for IOPS and similar metrics
func formatOps(_ ops: Double) -> String {
    if ops >= 1_000_000 {
        return String(format: "%.1fM", ops / 1_000_000)
    } else if ops >= 10_000 {
        return String(format: "%.0fK", ops / 1_000)
    } else if ops >= 1_000 {
        return String(format: "%.1fK", ops / 1_000)
    } else if ops >= 10 {
        return String(format: "%.0f", ops)
    } else {
        return String(format: "%.2f", ops)
    }
}

/// Format generic numeric values with SI suffixes
/// Fallback formatter for any metric
func formatValue(_ val: Double) -> String {
    if val >= 1_000_000 {
        return String(format: "%.1fM", val / 1_000_000)
    } else if val >= 10_000 {
        return String(format: "%.0fK", val / 1_000)
    } else if val >= 1_000 {
        return String(format: "%.1fK", val / 1_000)
    } else if val >= 10 {
        return String(format: "%.0f", val)
    } else {
        return String(format: "%.2f", val)
    }
}

/// Format percentage values (0-100)
func formatPercent(_ percent: Double) -> String {
    return String(format: "%.1f%%", percent)
}

/// Format latency in milliseconds
func formatLatency(_ ms: Double) -> String {
    if ms >= 1_000 {
        return String(format: "%.2fs", ms / 1_000)
    } else if ms >= 100 {
        return String(format: "%.0fms", ms)
    } else if ms >= 1 {
        return String(format: "%.2fms", ms)
    } else {
        return String(format: "%.3fms", ms)
    }
}
