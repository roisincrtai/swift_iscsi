#include "iscsi_auth.h"
#include <cstdio>
#include <cstring>

// Use CommonCrypto on macOS for MD5
// Note: iSCSI CHAP (RFC 3720) mandates MD5 — cannot migrate to SHA256
#ifdef __APPLE__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#include <CommonCrypto/CommonDigest.h>
#else
// Fallback: minimal MD5 implementation would be needed for non-Apple platforms
#error "Non-Apple platforms need an MD5 implementation (e.g., OpenSSL)"
#endif

// arc4random for secure random bytes (available on macOS/BSD)
#include <stdlib.h>

// ============================================================================
// IscsiChapAuth Implementation
// ============================================================================

IscsiChapAuth::IscsiChapAuth()
    : m_targetIdentifier(0) {
}

void IscsiChapAuth::setTargetChallenge(uint8_t identifier, const ByteArray& challenge) {
    m_targetIdentifier = identifier;
    m_targetChallenge = challenge;
}

ByteArray IscsiChapAuth::computeResponse(const std::string& secret) const {
    ByteArray response = md5Hash(m_targetIdentifier, secret, m_targetChallenge);
    m_lastComputedResponse = response;
    return response;
}

ByteArray IscsiChapAuth::computeResponse(const std::string& username, const std::string& secret) const {
    // CHAP response = MD5(identifier + secret + challenge)
    ByteArray data;
    data.push_back(m_targetIdentifier);
    data.insert(data.end(), secret.begin(), secret.end());
    data.insert(data.end(), m_targetChallenge.begin(), m_targetChallenge.end());

#ifdef __APPLE__
    ByteArray response(CC_MD5_DIGEST_LENGTH);
    CC_MD5(data.data(), static_cast<CC_LONG>(data.size()), response.data());
#endif

    m_lastComputedResponse = response;
    return response;
}

ByteArray IscsiChapAuth::getResponse() const {
    return m_lastComputedResponse;
}

ByteArray IscsiChapAuth::generateChallenge(int length) {
    ByteArray challenge(length);
    arc4random_buf(challenge.data(), length);
    return challenge;
}

uint8_t IscsiChapAuth::generateIdentifier() {
    return static_cast<uint8_t>(arc4random_uniform(256));
}

bool IscsiChapAuth::validateInitiatorResponse(const ByteArray& response) const {
    ByteArray expectedResponse = md5Hash(m_targetIdentifier, std::string(), m_targetChallenge);
    return response == expectedResponse;
}

bool IscsiChapAuth::validateTargetResponse(const ByteArray& response, const std::string& secret,
                                            uint8_t identifier, const ByteArray& challenge) const {
    ByteArray expectedResponse = md5Hash(identifier, secret, challenge);
    return response == expectedResponse;
}

ByteArray IscsiChapAuth::md5Hash(uint8_t identifier, const std::string& secret, const ByteArray& challenge) {
    ByteArray data;
    data.push_back(identifier);
    data.insert(data.end(), secret.begin(), secret.end());
    data.insert(data.end(), challenge.begin(), challenge.end());

#ifdef __APPLE__
    ByteArray hash(CC_MD5_DIGEST_LENGTH);
    CC_MD5(data.data(), static_cast<CC_LONG>(data.size()), hash.data());
    return hash;
#else
    return ByteArray();
#endif
}

// Binary values in iSCSI text keys (RFC 7143 §6.1): "0x" + base16 or
// "0b" + base64.  An odd number of hex digits implies a leading zero.
// Returns an empty array for malformed input.
ByteArray IscsiChapAuth::hexStringToBytes(const std::string& value) {
    ByteArray bytes;
    if (value.size() >= 2 && value[0] == '0' && (value[1] == 'b' || value[1] == 'B')) {
        static const std::string alphabet =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        uint32_t acc = 0;
        int bits = 0;
        for (size_t i = 2; i < value.size(); ++i) {
            const char c = value[i];
            if (c == '=') break;
            const size_t v = alphabet.find(c);
            if (v == std::string::npos) return ByteArray();
            acc = (acc << 6) | static_cast<uint32_t>(v);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                bytes.push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
            }
        }
        return bytes;
    }
    std::string hex = value;
    if (hex.size() >= 2 && hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X')) {
        hex = hex.substr(2);
    }
    if (hex.size() % 2 != 0) {
        hex.insert(hex.begin(), '0');
    }
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = nibble(hex[i]), lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return ByteArray();
        bytes.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return bytes;
}

// Encodes a binary value for an iSCSI text key: "0x" followed by base16.
std::string IscsiChapAuth::bytesToHexString(const ByteArray& bytes) {
    std::string hex = "0x";
    char buf[3];
    for (uint8_t byte : bytes) {
        snprintf(buf, sizeof(buf), "%02x", byte);
        hex += buf;
    }
    return hex;
}

#ifdef __APPLE__
#pragma clang diagnostic pop
#endif
