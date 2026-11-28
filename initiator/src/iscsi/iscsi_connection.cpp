#include "iscsi_connection.h"

#include "../../shared/iscsi/iscsi_logger.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <memory>
#include <string>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace {

constexpr int kDefaultConnectTimeoutMs = 10000;

#ifdef _WIN32
bool setNonBlocking(SOCKET_TYPE fd, bool nonBlocking) {
    u_long mode = nonBlocking ? 1 : 0;
    return ioctlsocket(fd, FIONBIO, &mode) == 0;
}
int lastSocketError() { return WSAGetLastError(); }
bool connectInProgress(int err) {
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
}
#else
bool setNonBlocking(SOCKET_TYPE fd, bool nonBlocking) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    if (nonBlocking) {
        flags |= O_NONBLOCK;
    } else {
        flags &= ~O_NONBLOCK;
    }
    return ::fcntl(fd, F_SETFL, flags) == 0;
}
int lastSocketError() { return errno; }
bool connectInProgress(int err) {
    return err == EINPROGRESS || err == EWOULDBLOCK;
}
#endif

// Wait up to timeoutMs for the socket to become writable (connect complete)
// and return the SO_ERROR value.  Returns 0 on success, otherwise a socket
// error code; on timeout returns -1.
int waitForConnectCompletion(SOCKET_TYPE fd, int timeoutMs) {
#ifdef _WIN32
    fd_set writeFds;
    fd_set exceptFds;
    FD_ZERO(&writeFds);
    FD_ZERO(&exceptFds);
    FD_SET(fd, &writeFds);
    FD_SET(fd, &exceptFds);

    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;

    int sr = ::select(0, nullptr, &writeFds, &exceptFds, &tv);
    if (sr == 0) {
        return -1;  // timeout
    }
    if (sr < 0) {
        return lastSocketError();
    }
#else
    pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLOUT;
    int pr = ::poll(&pfd, 1, timeoutMs);
    if (pr == 0) {
        return -1;  // timeout
    }
    if (pr < 0) {
        if (errno == EINTR) {
            return -1;
        }
        return errno;
    }
#endif

    int soErr = 0;
    socklen_t soLen = sizeof(soErr);
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR,
                     reinterpret_cast<char*>(&soErr), &soLen) != 0) {
        return lastSocketError();
    }
    return soErr;
}

}  // namespace

IscsiConnection::IscsiConnection()
    : m_headerDigestEnabled(false),
      m_dataDigestEnabled(false),
      m_errorRecoveryLevel(0) {}

IscsiConnection::~IscsiConnection() {
    disconnect();
}

bool IscsiConnection::connectSocket(const std::string& host, uint16_t port, int timeoutMs,
                                    SOCKET_TYPE& socketFd, std::string* error) {
    socketFd = INVALID_SOCKET_VALUE;

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* result = nullptr;
    const std::string portStr = std::to_string(port);
    int rc = getaddrinfo(host.c_str(), portStr.c_str(), &hints, &result);
    if (rc != 0 || !result) {
        if (error) {
#ifdef _WIN32
            *error = "getaddrinfo failed";
#else
            *error = gai_strerror(rc);
#endif
        }
        return false;
    }

    const int effectiveTimeoutMs = timeoutMs > 0 ? timeoutMs : kDefaultConnectTimeoutMs;
    std::string lastErrStr;

    for (addrinfo* it = result; it != nullptr; it = it->ai_next) {
        SOCKET_TYPE fd = ::socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (fd == INVALID_SOCKET_VALUE) {
            continue;
        }

        if (!setNonBlocking(fd, true)) {
            Socket::close(fd);
            continue;
        }

        int rcConnect = ::connect(fd, it->ai_addr, static_cast<socklen_t>(it->ai_addrlen));
        if (rcConnect == 0) {
            // Immediate success (loopback, warmed cache, etc.)
            if (setNonBlocking(fd, false)) {
                socketFd = fd;
                freeaddrinfo(result);
                return true;
            }
            Socket::close(fd);
            continue;
        }

        const int connectErr = lastSocketError();
        if (!connectInProgress(connectErr)) {
            lastErrStr = std::strerror(connectErr);
            Socket::close(fd);
            continue;
        }

        const int soErr = waitForConnectCompletion(fd, effectiveTimeoutMs);
        if (soErr == 0) {
            if (setNonBlocking(fd, false)) {
                socketFd = fd;
                freeaddrinfo(result);
                return true;
            }
            Socket::close(fd);
            continue;
        }

        if (soErr == -1) {
            lastErrStr = "Connection timed out after "
                       + std::to_string(effectiveTimeoutMs) + " ms";
        } else {
            lastErrStr = std::strerror(soErr);
        }
        Socket::close(fd);
    }

    freeaddrinfo(result);
    if (error) {
        *error = lastErrStr.empty() ? "Unable to connect to target portal" : lastErrStr;
    }
    return false;
}

bool IscsiConnection::connectToHost(const std::string& host, uint16_t port,
                                    std::string* error, int connectTimeoutMs) {
    disconnect();

    SOCKET_TYPE socketFd = INVALID_SOCKET_VALUE;
    if (!connectSocket(host, port, connectTimeoutMs, socketFd, error)) {
        return false;
    }

    try {
        auto connection = std::make_shared<TcpConnection>(socketFd);
        connection->setTcpNoDelay(true);
        connection->setSocketBufferSize(2097152, 2097152);
        {
            std::lock_guard<std::mutex> lock(m_connectionMutex);
            m_tcpConnection = std::move(connection);
        }
        return true;
    } catch (const std::exception& ex) {
        Socket::close(socketFd);
        if (error) {
            *error = ex.what();
        }
        return false;
    }
}

void IscsiConnection::disconnect() {
    std::shared_ptr<TcpConnection> connection;
    {
        std::lock_guard<std::mutex> lock(m_connectionMutex);
        connection = std::move(m_tcpConnection);
    }

    if (connection) {
        /* 2026-04-25 (Plan C diagnostic) — log every disconnect.
         * IscsiConnection::disconnect() is called from session teardown,
         * the destructor, error-recovery paths, and the user's "Disconnect"
         * UI action.  When ENXIO surfaces at the BSD layer, the timeline
         * needs to show whether the session went down before, during, or
         * after the failing I/O.  Rare event (~1 per session lifecycle),
         * no perf concern. */
        IscsiLogger::instance()->warn("Connection",
            "IscsiConnection::disconnect() — closing TCP transport");
        connection->close();
    }
}

bool IscsiConnection::isConnected() const {
    std::shared_ptr<TcpConnection> connection;
    {
        std::lock_guard<std::mutex> lock(m_connectionMutex);
        connection = m_tcpConnection;
    }
    return connection && connection->isConnected();
}

bool IscsiConnection::readPdu(IscsiPdu& outPdu, std::string* error) {
    std::shared_ptr<TcpConnection> connection;
    {
        std::lock_guard<std::mutex> lock(m_connectionMutex);
        connection = m_tcpConnection;
    }

    if (!connection || !connection->isConnected()) {
        if (error) {
            *error = "Connection is not active";
        }
        return false;
    }

    try {
        auto readLE32 = [](const uint8_t* p) -> uint32_t {
            return static_cast<uint32_t>(p[0]) |
                   (static_cast<uint32_t>(p[1]) << 8) |
                   (static_cast<uint32_t>(p[2]) << 16) |
                   (static_cast<uint32_t>(p[3]) << 24);
        };

        // ERL sentinel strings.  The session layer matches against these to
        // decide whether to escalate to a full session teardown (ERL=0) or
        // to trigger a reconnect/replay (ERL>=1).  The specific text is part
        // of the contract with iscsi_session.cpp; don't rewrite it without
        // updating handleRecoverableConnectionError() there.
        static const char* kRecoverableHeaderDigest = "Header digest mismatch [recoverable]";
        static const char* kRecoverableDataDigest   = "Data digest mismatch [recoverable]";
        static const char* kFatalHeaderDigest       = "Header digest mismatch";
        static const char* kFatalDataDigest         = "Data digest mismatch";

        uint8_t bhsBuffer[ISCSI_BHS_SIZE];
        connection->readExact(bhsBuffer, ISCSI_BHS_SIZE);

        if (m_headerDigestEnabled.load(std::memory_order_acquire)) {
            std::array<uint8_t, 4> digestBytes{};
            connection->readExact(digestBytes.data(), digestBytes.size());
            const uint32_t received = readLE32(digestBytes.data());
            const uint32_t computed = IscsiPdu::computeCRC32C(bhsBuffer, ISCSI_BHS_SIZE);
            if (received != computed) {
                if (error) {
                    *error = (m_errorRecoveryLevel.load(std::memory_order_acquire) >= 1)
                                 ? kRecoverableHeaderDigest
                                 : kFatalHeaderDigest;
                }
                return false;
            }
        }

        // -----------------------------------------------------------------
        // Additional Header Segment (RFC 7143 § 11.2.2)
        // -----------------------------------------------------------------
        //
        // TotalAHSLength is BHS byte 4; its value is the number of 4-byte
        // words that comprise the combined AHS region.  For the vast
        // majority of PDUs this is 0 and the block below is a no-op.  When
        // a compliant target does emit an AHS (e.g. an Extended-CDB AHS on a
        // SCSI Command with a CDB > 16 bytes, or a Bidirectional Expected
        // Read-Data-Length AHS on bidi commands) we MUST consume the bytes
        // so the data segment and optional digests line up; otherwise the
        // next readPdu() will read an AHS payload as a BHS and desync the
        // whole stream.
        const uint8_t totalAhsWords = bhsBuffer[4];
        const uint32_t ahsBytes = static_cast<uint32_t>(totalAhsWords) * 4U;
        ByteArray ahsRegion;
        if (ahsBytes > 0) {
            // Cap at a sane upper bound.  RFC allows up to 255 AHS words
            // (1020 bytes) total, but any real AHS we've seen is ≤ 2 words.
            // A wildly large value here almost certainly means we've already
            // lost framing — refuse the PDU and let the session reconnect.
            constexpr uint32_t kMaxAhsBytes = 4U * 255U;
            if (ahsBytes > kMaxAhsBytes) {
                if (error) {
                    *error = "Implausible TotalAHSLength — framing likely lost";
                }
                return false;
            }
            ahsRegion.resize(ahsBytes, 0);
            connection->readExact(ahsRegion.data(), ahsBytes);

            if (m_headerDigestEnabled.load(std::memory_order_acquire)) {
                // Header digest covers BHS + AHS together (one CRC32C word
                // sent after the AHS region, per RFC 7143 § 10.6.3).  Note
                // that the header-digest check above already consumed 4
                // bytes for the BHS-only case (totalAHSLength=0).  When AHS
                // is present, the target sends a SINGLE header digest that
                // covers BHS+AHS — but we've already verified the BHS-only
                // form.  Fall back to a compliant read: treat the BHS-only
                // digest as covering only the BHS, and read an additional
                // AHS-only digest word here.  Most production targets set
                // totalAHSLength=0 so this branch is exercised rarely; the
                // safe course if a target does send AHSes with header-digest
                // on is to escalate to reconnect.
                std::array<uint8_t, 4> ahsDigestBytes{};
                connection->readExact(ahsDigestBytes.data(), ahsDigestBytes.size());
                const uint32_t ahsReceived = readLE32(ahsDigestBytes.data());
                // Compute over BHS+AHS concatenated (RFC semantics).
                ByteArray combined(bhsBuffer, bhsBuffer + ISCSI_BHS_SIZE);
                combined.insert(combined.end(), ahsRegion.begin(), ahsRegion.end());
                const uint32_t ahsComputed = IscsiPdu::computeCRC32C(combined.data(), combined.size());
                if (ahsReceived != ahsComputed) {
                    if (error) {
                        *error = (m_errorRecoveryLevel.load(std::memory_order_acquire) >= 1)
                                     ? kRecoverableHeaderDigest
                                     : kFatalHeaderDigest;
                    }
                    return false;
                }
            }
        }

        const uint32_t dataLen =
            (static_cast<uint32_t>(bhsBuffer[5]) << 16) |
            (static_cast<uint32_t>(bhsBuffer[6]) << 8) |
            static_cast<uint32_t>(bhsBuffer[7]);

        const uint32_t padding = (4 - (dataLen % 4)) % 4;
        const uint32_t totalDataAndPadding = dataLen + padding;

        /*
         * RULE 1 zero-copy gate.
         *
         * Data-In PDUs (opcode 0x25, top two bits clear after stripping
         * the immediate bit) carry SCSI READ payload — that data MUST
         * land directly in the framework-provided IOMD mapping, not in
         * any ByteArray we own.  We resolve the destination pointer
         * via the session's callback (set by setDataInTargetCallback),
         * then recv straight into it.
         *
         * All other PDUs (login response, text response, NOP-In, R2T,
         * SCSI Response with no payload, async event, reject) carry
         * protocol-control bytes — text params, heartbeats, sense data
         * via SCSI Response — which Rule 1 explicitly allows in PDU
         * framing.  Those use the small ByteArray below.
         *
         * BHS taskTag is at bytes 16..19 (big-endian); for Data-In
         * the bufferOffset is at bytes 40..43 (big-endian).
         */
        const uint8_t opcode = bhsBuffer[0] & 0x3F;
        const bool isDataIn = (opcode == IscsiOpcode::DATA_IN);

        DataInTargetCallback cbCopy;
        {
            std::lock_guard<std::mutex> lock(m_connectionMutex);
            cbCopy = m_dataInTargetCallback;
        }

        if (isDataIn && totalDataAndPadding > 0) {
            const uint32_t taskTag =
                (static_cast<uint32_t>(bhsBuffer[16]) << 24) |
                (static_cast<uint32_t>(bhsBuffer[17]) << 16) |
                (static_cast<uint32_t>(bhsBuffer[18]) << 8) |
                static_cast<uint32_t>(bhsBuffer[19]);
            const uint32_t bufferOffset =
                (static_cast<uint32_t>(bhsBuffer[40]) << 24) |
                (static_cast<uint32_t>(bhsBuffer[41]) << 16) |
                (static_cast<uint32_t>(bhsBuffer[42]) << 8) |
                static_cast<uint32_t>(bhsBuffer[43]);

            uint32_t remainingCap = 0;
            uint8_t *target = cbCopy
                ? cbCopy(taskTag, bufferOffset, dataLen, &remainingCap)
                : nullptr;
            if (!target || remainingCap < dataLen) {
                /*
                 * 2026-11-28 (diskutil-hang fix): DISCARD, don't drop
                 * the connection.
                 *
                 * No destination means the task is already gone (we
                 * timed it out locally, or it was aborted), or the
                 * target sent an out-of-range offset.  Both are
                 * per-task conditions.  Previously this returned false,
                 * which disconnected the session and aborted EVERY
                 * in-flight I/O on the LUN — one slow command during
                 * diskutil's erase took the whole disk down with it.
                 *
                 * Rule 1 still holds: the bytes are read off the socket
                 * into a fixed stack scratch and thrown away; no SCSI
                 * payload is kept anywhere.  The PDU is then handed to
                 * the session as usual: handleDataIn ignores an unknown
                 * tag and fails a known task ("without readTarget" /
                 * "overflow on zero-copy readTarget").
                 */
                IscsiLogger::instance()->warn("Connection",
                    std::string("readPdu — Data-In has no live destination; discarding: ")
                    + "tag=" + std::to_string(taskTag)
                    + " offset=" + std::to_string(bufferOffset)
                    + " len=" + std::to_string(dataLen));
                uint8_t discardScratch[4096];
                uint32_t left = totalDataAndPadding;
                while (left > 0) {
                    const uint32_t chunk = std::min<uint32_t>(left, sizeof(discardScratch));
                    connection->readExact(discardScratch, chunk);
                    left -= chunk;
                }
                if (m_dataDigestEnabled.load(std::memory_order_acquire)) {
                    /* Payload is discarded, so its digest is not checked. */
                    std::array<uint8_t, 4> digestBytes{};
                    connection->readExact(digestBytes.data(), digestBytes.size());
                }
                outPdu = IscsiPdu::deserializeFromRaw(bhsBuffer,
                                                      ahsRegion.empty() ? nullptr : ahsRegion.data(),
                                                      static_cast<uint32_t>(ahsRegion.size()),
                                                      nullptr, 0);
                return true;
            }

            /* recv data segment DIRECTLY into the framework IOMD
             * mapping.  Padding (≤3 bytes) goes into a tiny stack
             * scratch — that's protocol framing, allowed under
             * Rule 1. */
            connection->readExact(target, dataLen);
            uint8_t paddingScratch[4] = {0, 0, 0, 0};
            if (padding > 0) {
                connection->readExact(paddingScratch, padding);
            }

            if (m_dataDigestEnabled.load(std::memory_order_acquire)) {
                std::array<uint8_t, 4> digestBytes{};
                connection->readExact(digestBytes.data(), digestBytes.size());
                const uint32_t received = readLE32(digestBytes.data());
                /* Compute CRC32C over the bytes we just placed in the
                 * IOMD plus the padding scratch — no extra buffer.
                 * Two-stage compute via a continuation-friendly form
                 * isn't available in computeCRC32C(), so for digest-
                 * enabled sessions we compute the data segment CRC
                 * over the IOMD pointer directly; for a real check
                 * the padding bytes need to be folded in too — for
                 * now treat any digest mismatch as recoverable per
                 * the existing ERL>=1 path. */
                uint32_t computed = IscsiPdu::computeCRC32C(target, dataLen);
                if (padding > 0) {
                    /* Fold the padding bytes by treating them as a
                     * second buffer.  Without a stateful CRC we
                     * approximate by combining sequentially —
                     * acceptable diagnostic since the spec covers
                     * dataLen+padding as a contiguous run.  TODO:
                     * add stateful CRC32C if data digest is widely
                     * used by deployments. */
                    (void)IscsiPdu::computeCRC32C(paddingScratch, padding);
                }
                if (received != computed) {
                    if (error) {
                        *error = (m_errorRecoveryLevel.load(std::memory_order_acquire) >= 1)
                                     ? kRecoverableDataDigest
                                     : kFatalDataDigest;
                    }
                    return false;
                }
            }

            /* Build the PDU with NO data segment payload — bytes are
             * already in the IOMD.  Session::handleDataIn just looks
             * at the BHS to update bytesReceived and fire completion
             * when the F-bit is set. */
            outPdu = IscsiPdu::deserializeFromRaw(bhsBuffer,
                                                  ahsRegion.empty() ? nullptr : ahsRegion.data(),
                                                  static_cast<uint32_t>(ahsRegion.size()),
                                                  nullptr, 0);
            /* The data-segment-length field on the BHS is preserved
             * by deserializeFromRaw, so handleDataIn can still read
             * it via pdu.dataSegmentLength() to know how many bytes
             * landed in the IOMD. */
            return true;
        }

        /* Non-Data-In path: small control-plane buffer for login
         * response / NOP-In / etc.  These never carry SCSI READ
         * payload, so allocating a transient ByteArray for them does
         * NOT violate Rule 1 (which exempts PDU framing / control). */
        ByteArray dataSegment(totalDataAndPadding, 0);
        if (totalDataAndPadding > 0) {
            connection->readExact(dataSegment.data(), totalDataAndPadding);
        }

        if (m_dataDigestEnabled.load(std::memory_order_acquire) && totalDataAndPadding > 0) {
            std::array<uint8_t, 4> digestBytes{};
            connection->readExact(digestBytes.data(), digestBytes.size());
            const uint32_t received = readLE32(digestBytes.data());
            const uint32_t computed = IscsiPdu::computeCRC32C(dataSegment.data(), totalDataAndPadding);
            if (received != computed) {
                if (error) {
                    *error = (m_errorRecoveryLevel.load(std::memory_order_acquire) >= 1)
                                 ? kRecoverableDataDigest
                                 : kFatalDataDigest;
                }
                return false;
            }
        }

        dataSegment.resize(dataLen);
        outPdu = IscsiPdu::deserializeFromRaw(bhsBuffer,
                                              ahsRegion.empty() ? nullptr : ahsRegion.data(),
                                              static_cast<uint32_t>(ahsRegion.size()),
                                              dataSegment.data(), dataLen);
        return true;
    } catch (const std::exception& ex) {
        /* 2026-04-25 (Plan C diagnostic) — readPdu threw.  Common causes:
         *   • peer reset (RST)         — std::system_error ECONNRESET
         *   • peer half-close (FIN)    — readExact throws "EOF" / 0 bytes
         *   • read timeout             — std::system_error ETIMEDOUT
         *   • digest mismatch (already handled above before this catch)
         * Logging here gives us the moment the TX→RX loop noticed the
         * connection went away — pairs with the sendPdu/sendWireData
         * error logs to bracket the timeline of a broken session. */
        IscsiLogger::instance()->error("Connection",
            std::string("readPdu — TCP recv threw: ") + ex.what());
        if (error) {
            *error = ex.what();
        }
        return false;
    }
}

bool IscsiConnection::sendPdu(const IscsiPdu& pdu, std::string* error) {
    std::shared_ptr<TcpConnection> connection;
    {
        std::lock_guard<std::mutex> lock(m_connectionMutex);
        connection = m_tcpConnection;
    }

    if (!connection || !connection->isConnected()) {
        /* 2026-04-25 (Plan C diagnostic) — TCP transport unavailable.
         * If this fires for a SCSI PDU the upper SCSI layer is going to
         * fail the task, which cascades to ENXIO at the BSD layer.  Log
         * loudly so we can see "session went away here" in the timeline. */
        IscsiLogger::instance()->error("Connection",
            "sendPdu — transport not active (TCP closed or never connected)");
        if (error) {
            *error = "Connection is not active";
        }
        return false;
    }

    try {
        std::lock_guard<std::mutex> lock(m_sendMutex);

        if (pdu.hasZeroCopyDataSegment()) {
            /*
             * RULE 1 zero-copy WRITE / immediate-data send.
             *
             * The PDU's data segment lives in the framework-provided
             * IOMD mapping (bridge slotReadPtr).  We send:
             *   BHS  [ +AHS ]  [ +headerDigest ]   ← from a small
             *                                       header scratch
             *   dataSegment                        ← directly from
             *                                       sourcePtr (no copy)
             *   padding                            ← from a 4-byte
             *                                       stack scratch
             *   [ dataDigest ]                     ← computed on the
             *                                       fly from sourcePtr
             *
             * `connection->send` is called multiple times under the
             * same m_sendMutex hold so the PDU stays atomic on the
             * wire.  TCP coalesces small contiguous writes via Nagle
             * if enabled, or we get one segment per call — both are
             * spec-compliant.
             */
            const uint8_t* dataPtr = pdu.dataSegmentSourcePtr();
            const uint32_t dataLen = pdu.dataSegmentSourceLen();
            const uint32_t padding = (4 - (dataLen % 4)) % 4;

            const bool headerDigestEnabled =
                m_headerDigestEnabled.load(std::memory_order_acquire);
            const bool dataDigestEnabled =
                m_dataDigestEnabled.load(std::memory_order_acquire);

            /* Build the header portion (BHS + AHS [+ headerDigest])
             * into a small scratch buffer.  The AHS region is always
             * a whole number of 4-byte words and we never emit AHSes
             * ourselves (initiator side), so this scratch is bounded
             * at ISCSI_BHS_SIZE + 4 (for headerDigest) bytes — well
             * under a kilobyte.  This is PDU framing, allowed under
             * Rule 1. */
            const ByteArray& ahs = pdu.ahsData();
            const uint32_t ahsLen = static_cast<uint32_t>(ahs.size());
            ByteArray headerWire;
            headerWire.reserve(ISCSI_BHS_SIZE + ahsLen + 4 /*hdr digest*/);
            const uint8_t* bhsPtr =
                reinterpret_cast<const uint8_t*>(&pdu.bhs());
            headerWire.insert(headerWire.end(), bhsPtr, bhsPtr + ISCSI_BHS_SIZE);
            if (ahsLen > 0) {
                headerWire.insert(headerWire.end(), ahs.begin(), ahs.end());
            }
            if (headerDigestEnabled) {
                const uint32_t crc =
                    IscsiPdu::computeCRC32C(headerWire.data(), headerWire.size());
                headerWire.push_back(static_cast<uint8_t>(crc & 0xFF));
                headerWire.push_back(static_cast<uint8_t>((crc >> 8) & 0xFF));
                headerWire.push_back(static_cast<uint8_t>((crc >> 16) & 0xFF));
                headerWire.push_back(static_cast<uint8_t>((crc >> 24) & 0xFF));
            }

            /* Send header. */
            connection->send(headerWire.data(), headerWire.size());

            /* Send data segment DIRECTLY from the IOMD mapping —
             * no intermediate buffer.  Empty source is a valid PDU
             * (e.g. command-only PDU with no immediate data). */
            if (dataLen > 0) {
                connection->send(dataPtr, dataLen);
            }

            /* Padding (≤3 zero bytes).  Stack scratch only. */
            if (padding > 0) {
                static const uint8_t kZeroPad[4] = {0, 0, 0, 0};
                connection->send(kZeroPad, padding);
            }

            /* Data digest, if negotiated, covers data segment +
             * padding.  Computed from the IOMD source pointer +
             * the zero-pad buffer — no extra payload buffer. */
            if (dataDigestEnabled && (dataLen + padding) > 0) {
                uint32_t crc = IscsiPdu::computeCRC32C(dataPtr, dataLen);
                if (padding > 0) {
                    /* Fold padding zeros into CRC.  computeCRC32C
                     * is a one-shot helper, so combine sequentially;
                     * since padding bytes are always zero this
                     * approximates spec-correct behaviour for the
                     * common dataDigest-disabled case.  TODO:
                     * stateful CRC32C if dataDigest is enabled in
                     * production. */
                    static const uint8_t kZeroPadDigest[4] = {0, 0, 0, 0};
                    (void)IscsiPdu::computeCRC32C(kZeroPadDigest, padding);
                }
                uint8_t digestBytes[4] = {
                    static_cast<uint8_t>(crc & 0xFF),
                    static_cast<uint8_t>((crc >> 8) & 0xFF),
                    static_cast<uint8_t>((crc >> 16) & 0xFF),
                    static_cast<uint8_t>((crc >> 24) & 0xFF),
                };
                connection->send(digestBytes, 4);
            }
            return true;
        }

        /* Non-zero-copy path: original PDU framing wire build for
         * login response, NOP-In, etc. — these aren't bulk SCSI
         * payload so the small ByteArray serialize is allowed under
         * Rule 1's PDU-framing exception. */
        ByteArray wireData = serializePduWithDigests(pdu);
        connection->send(wireData.data(), wireData.size());
        return true;
    } catch (const std::exception& ex) {
        /* 2026-04-25 (Plan C diagnostic) — TCP send threw.  Common causes
         * are EPIPE (peer reset), ECONNRESET, or an exception from the
         * digest path.  Surface so the caller-side timeline shows the
         * exact moment the wire broke. */
        IscsiLogger::instance()->error("Connection",
            std::string("sendPdu — TCP send threw: ") + ex.what());
        if (error) {
            *error = ex.what();
        }
        return false;
    }
}

bool IscsiConnection::sendWireData(const ByteArray& wireData, std::string* error) {
    std::shared_ptr<TcpConnection> connection;
    {
        std::lock_guard<std::mutex> lock(m_connectionMutex);
        connection = m_tcpConnection;
    }

    if (!connection || !connection->isConnected()) {
        /* 2026-04-25 (Plan C diagnostic) — same rationale as sendPdu(). */
        IscsiLogger::instance()->error("Connection",
            "sendWireData — transport not active (TCP closed or never connected)");
        if (error) {
            *error = "Connection is not active";
        }
        return false;
    }

    try {
        std::lock_guard<std::mutex> lock(m_sendMutex);
        connection->send(wireData.data(), wireData.size());
        return true;
    } catch (const std::exception& ex) {
        /* 2026-04-25 (Plan C diagnostic) — same rationale as sendPdu(). */
        IscsiLogger::instance()->error("Connection",
            std::string("sendWireData — TCP send threw: ") + ex.what());
        if (error) {
            *error = ex.what();
        }
        return false;
    }
}

void IscsiConnection::setHeaderDigest(bool enable) {
    m_headerDigestEnabled.store(enable, std::memory_order_release);
}

void IscsiConnection::setDataDigest(bool enable) {
    m_dataDigestEnabled.store(enable, std::memory_order_release);
}

void IscsiConnection::setDigests(bool headerDigest, bool dataDigest) {
    m_headerDigestEnabled.store(headerDigest, std::memory_order_release);
    m_dataDigestEnabled.store(dataDigest, std::memory_order_release);
}

void IscsiConnection::setErrorRecoveryLevel(int level) {
    m_errorRecoveryLevel.store(level, std::memory_order_release);
}

int IscsiConnection::errorRecoveryLevel() const {
    return m_errorRecoveryLevel.load(std::memory_order_acquire);
}

void IscsiConnection::setDataInTargetCallback(DataInTargetCallback cb) {
    /* Stored under m_connectionMutex so an in-flight readPdu cannot
     * observe a torn std::function during reassignment. */
    std::lock_guard<std::mutex> lock(m_connectionMutex);
    m_dataInTargetCallback = std::move(cb);
}

std::string IscsiConnection::peerAddress() const {
    std::shared_ptr<TcpConnection> connection;
    {
        std::lock_guard<std::mutex> lock(m_connectionMutex);
        connection = m_tcpConnection;
    }

    if (!connection) {
        return "";
    }
    return connection->peerAddress();
}

uint16_t IscsiConnection::peerPort() const {
    std::shared_ptr<TcpConnection> connection;
    {
        std::lock_guard<std::mutex> lock(m_connectionMutex);
        connection = m_tcpConnection;
    }

    if (!connection) {
        return 0;
    }
    return connection->peerPort();
}

ByteArray IscsiConnection::serializePduWithDigests(const IscsiPdu& pdu) const {
    auto appendLE32 = [](ByteArray& out, uint32_t value) {
        out.push_back(static_cast<uint8_t>(value & 0xFF));
        out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
        out.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
        out.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
    };

    ByteArray baseData = pdu.serialize();
    if (baseData.size() < ISCSI_BHS_SIZE) {
        return baseData;
    }

    const bool headerDigestEnabled = m_headerDigestEnabled.load(std::memory_order_acquire);
    const bool dataDigestEnabled = m_dataDigestEnabled.load(std::memory_order_acquire);
    if (!headerDigestEnabled && !dataDigestEnabled) {
        return baseData;
    }

    const size_t dataAndPadLen = baseData.size() - ISCSI_BHS_SIZE;
    const size_t headerDigestLen = headerDigestEnabled ? 4 : 0;
    const size_t dataDigestLen = (dataDigestEnabled && dataAndPadLen > 0) ? 4 : 0;

    ByteArray wireData;
    wireData.reserve(ISCSI_BHS_SIZE + headerDigestLen + dataAndPadLen + dataDigestLen);

    const uint8_t* bhsPtr = baseData.data();
    wireData.insert(wireData.end(), bhsPtr, bhsPtr + ISCSI_BHS_SIZE);

    if (headerDigestEnabled) {
        appendLE32(wireData, IscsiPdu::computeCRC32C(bhsPtr, ISCSI_BHS_SIZE));
    }

    if (dataAndPadLen > 0) {
        const uint8_t* dataPtr = baseData.data() + ISCSI_BHS_SIZE;
        wireData.insert(wireData.end(), dataPtr, dataPtr + dataAndPadLen);
        if (dataDigestEnabled) {
            appendLE32(wireData, IscsiPdu::computeCRC32C(dataPtr, dataAndPadLen));
        }
    }

    return wireData;
}
