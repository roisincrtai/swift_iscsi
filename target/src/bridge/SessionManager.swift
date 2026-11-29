import Foundation

/*
 * SessionManager.swift
 *
 * Manages the lifecycle of iSCSI sessions and coordinates between SwiftUI
 * and C++ iSCSI target classes via Swift-C++ interoperability.
 *
 * With C++ interop enabled, Swift can call C++ classes directly:
 *   import CetusISCSICxx
 *   let target = IscsiTarget()
 *   target.createSession(...)
 *
 * This file provides a Swift-friendly wrapper for the ViewModel layer.
 * The C++ networking layer (POSIX TCP/IP) handles all connectivity,
 * PDU serialization, and transmission.
 */

/// Information about an active session
public struct SessionInfo {
    public let id: UInt64
    public let initiatorName: String
    public let peerAddress: String
    public let peerPort: UInt16
    public let createdAt: Date

    public var uptime: TimeInterval {
        return Date().timeIntervalSince(createdAt)
    }
}

/// Statistics for a session
public struct SessionStats {
    public let isConnected: Bool
    public let bytesSent: UInt64
    public let bytesReceived: UInt64
    public let pduCount: UInt32
    public let uptime: TimeInterval
}

/// Manages iSCSI sessions between SwiftUI and C++ core.
/// Uses Swift-C++ interop to call C++ classes directly.
public class SessionManager {
    // TODO: Replace with direct C++ interop calls:
    //   import CetusISCSICxx
    //   private let target = IscsiTarget()

    private var sessions: [UInt64: SessionInfo] = [:]
    private let sessionsLock = NSLock()
    private var sessionCounter: UInt64 = 0

    public init() {
        // TODO: Initialize C++ IscsiTarget via interop
    }

    /// Create a new session for an incoming connection
    public func createSession(
        initiatorName: String,
        peerAddress: String,
        peerPort: UInt16
    ) -> UInt64? {
        let sessionID = sessionCounter
        sessionCounter += 1

        // TODO: Call C++ directly via interop:
        //   let session = target.createSession(initiatorName)

        sessionsLock.lock()
        sessions[sessionID] = SessionInfo(
            id: sessionID,
            initiatorName: initiatorName,
            peerAddress: peerAddress,
            peerPort: peerPort,
            createdAt: Date()
        )
        sessionsLock.unlock()

        return sessionID
    }

    /// Destroy a session and clean up resources
    public func destroySession(_ sessionID: UInt64) {
        sessionsLock.lock()
        sessions.removeValue(forKey: sessionID)
        sessionsLock.unlock()

        // TODO: Call C++ directly via interop:
        //   target.destroySession(sessionHandle)
    }

    /// Get statistics for a session
    public func getSessionStats(_ sessionID: UInt64) -> SessionStats? {
        sessionsLock.lock()
        defer { sessionsLock.unlock() }

        guard let sessionInfo = sessions[sessionID] else {
            return nil
        }

        // TODO: Query C++ session for real stats via interop
        return SessionStats(
            isConnected: true,
            bytesSent: 0,
            bytesReceived: 0,
            pduCount: 0,
            uptime: Date().timeIntervalSince(sessionInfo.createdAt)
        )
    }

    /// Get all active sessions
    public func getActiveSessions() -> [SessionInfo] {
        sessionsLock.lock()
        let all = Array(sessions.values)
        sessionsLock.unlock()
        return all
    }

    /// Close all sessions
    public func closeAllSessions() {
        sessionsLock.lock()
        let ids = Array(sessions.keys)
        sessionsLock.unlock()

        for id in ids {
            destroySession(id)
        }
    }
}
