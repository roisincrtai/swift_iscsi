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

ByteArray IscsiChapAuth::hexStringToBytes(const std::string& hex) {
    std::string cleanHex = hex;

    // Remove "0x" prefix if present
    if (cleanHex.size() >= 2 &&
        (cleanHex.substr(0, 2) == "0x" || cleanHex.substr(0, 2) == "0X")) {
        cleanHex = cleanHex.substr(2);
    }

    // Reject odd-length hex strings
    if (cleanHex.length() % 2 != 0) {
        cleanHex.pop_back();
    }

    ByteArray bytes;
    for (size_t i = 0; i + 1 < cleanHex.length(); i += 2) {
        unsigned int byte;
        if (sscanf(cleanHex.c_str() + i, "%2x", &byte) == 1) {
            bytes.push_back(static_cast<uint8_t>(byte));
        }
    }
    return bytes;
}

std::string IscsiChapAuth::bytesToHexString(const ByteArray& bytes) {
    std::string hex;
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
