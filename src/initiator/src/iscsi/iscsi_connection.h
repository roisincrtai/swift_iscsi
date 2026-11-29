#pragma once

#include "../../shared/iscsi/iscsi_pdu.h"
#include "../../shared/net/tcp_connection.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

class IscsiConnection {
public:
    IscsiConnection();
    ~IscsiConnection();

    IscsiConnection(const IscsiConnection&) = delete;
    IscsiConnection& operator=(const IscsiConnection&) = delete;

    /*
     * Zero-copy data-segment landing zone (RULE 1).
     *
     * Set by the session before readPdu().  When the connection is
     * about to read a Data-In PDU's data segment, it consults this
     * callback with (initiatorTaskTag, bufferOffset, dataLen) and
     * recv()s the segment bytes DIRECTLY into the returned pointer
     * — which the session arranges to be the framework-provided
     * IOMemoryDescriptor mapping (per-task slot mapped via
     * IOConnectMapMemory64).  No intermediate ByteArray, no PDU-
     * internal storage of bulk data — the network bytes land
     * straight into the kernel buffer the upper layer reads from.
     *
     * The callback returns the destination pointer plus its
     * remaining capacity at that offset.  Returning nullptr means
     * "no zero-copy slot available for this taskTag" — the
     * connection MUST then fail the PDU read (Rule 1 forbids any
     * fallback ByteArray for SCSI data payload).
     *
     * For non-Data-In PDUs (login response, NOP-In, etc.) the
     * connection still uses a small protocol-control buffer
     * because those data segments carry text parameters or
     * heartbeats, not SCSI payload — that is allowed under Rule 1
     * ("except the pdu" framing/control bytes).
     */
    using DataInTargetCallback =
        std::function<uint8_t*(uint32_t initiatorTaskTag,
                                uint32_t bufferOffset,
                                uint32_t dataLen,
                                uint32_t *outRemainingCapacity)>;
    void setDataInTargetCallback(DataInTargetCallback cb);

    // connectTimeoutMs <= 0 falls back to a reasonable default (10 s) so
    // blocked SYN retries never hold the I/O thread indefinitely.
    bool connectToHost(const std::string& host, uint16_t port,
                       std::string* error = nullptr, int connectTimeoutMs = 0);
    void disconnect();

    bool isConnected() const;

    bool readPdu(IscsiPdu& outPdu, std::string* error = nullptr);

    bool sendPdu(const IscsiPdu& pdu, std::string* error = nullptr);
    bool sendWireData(const ByteArray& wireData, std::string* error = nullptr);

    void setHeaderDigest(bool enable);
    void setDataDigest(bool enable);
    void setDigests(bool headerDigest, bool dataDigest);

    // The session tells us its currently-negotiated ErrorRecoveryLevel.
    //
    // At ERL == 0 a single digest mismatch is unrecoverable: the only
    // correct response is to surface a connection error and let the session
    // be torn down.  At ERL >= 1 digest errors may be recovered — our
    // implementation does this by closing the connection and letting the
    // session reconnect/replay (a coarser but spec-compliant alternative
    // to RFC 7143 SNACK-based retransmission, see notes in iscsi_session.cpp).
    //
    // Default is 0 (Session Recovery only) — matches what we advertise in
    // operational negotiation by default.
    void setErrorRecoveryLevel(int level);
    int errorRecoveryLevel() const;

    std::string peerAddress() const;
    uint16_t peerPort() const;

private:
    std::shared_ptr<TcpConnection> m_tcpConnection;
    mutable std::mutex m_connectionMutex;
    std::atomic<bool> m_headerDigestEnabled;
    std::atomic<bool> m_dataDigestEnabled;
    // A close that follows our disconnect() or the target's Logout Response
    // is the normal end of a connection, not an error.
    std::atomic<bool> m_closing{false};
    std::atomic<uint8_t> m_lastRxOpcode{0};
    std::atomic<int> m_errorRecoveryLevel;
    mutable std::mutex m_sendMutex;
    /* Callback storage — guarded by m_connectionMutex.  Set once at
     * session-create time, consumed during readPdu under the same
     * lock so an in-flight readPdu cannot observe a torn callback. */
    DataInTargetCallback m_dataInTargetCallback;

    static bool connectSocket(const std::string& host, uint16_t port, int timeoutMs,
                              SOCKET_TYPE& socketFd, std::string* error);
    ByteArray serializePduWithDigests(const IscsiPdu& pdu) const;
};
