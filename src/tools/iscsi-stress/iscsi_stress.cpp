// iscsi-stress: product-level concurrency, robustness and stability tests.
//
//   concurrency.*  several sessions at once through the initiator's iSCSI core:
//                  verified I/O on separate regions, writers racing on the same
//                  blocks, login/logout churn, a discovery storm.
//   robustness.*   raw PDUs to the target: malformed, hostile and half-finished
//                  logins and commands.  After every case the target must still
//                  accept a normal login and serve I/O (no crash, no wedge).
//   stability.*    I/O through a built-in TCP proxy that cuts the connection
//                  every few seconds; the initiator must recover and every
//                  block must verify at the end.
//
// Tests that write need --write and overwrite the LUN.

#include "iscsi_initiator.h"
#include "iscsi_session.h"
#include "iscsi_logger.h"
#include "iscsi_auth.h"
#include "iscsi_pdu.h"

#include <arpa/inet.h>
#include <csignal>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// ---------------------------------------------------------------- options

struct Options {
    std::string host;
    uint16_t port = 3260;
    std::string target;
    uint64_t lun = 0;
    bool write = false;
    std::string only;
    int sessions = 4;
    int duration = 20;          // seconds for the timed tests
    int verbose = 0;
    std::string chapUser, chapSecret, mutualUser, mutualSecret;
};

void usage() {
    std::fprintf(stderr,
        "usage: iscsi-stress --portal HOST[:PORT] --target IQN [options]\n"
        "  --lun N              LUN to use (default 0)\n"
        "  --write              run the tests that write (destroys data on the LUN)\n"
        "  --only SUBSTRING     run only tests whose name contains SUBSTRING\n"
        "  --sessions N         concurrent sessions for concurrency tests (default 4)\n"
        "  --duration S         seconds for timed tests (default 20)\n"
        "  --chap USER:SECRET   CHAP credentials the target requires\n"
        "  --mutual USER:SECRET the target's credentials (mutual CHAP)\n"
        "  -v                   more output\n");
}

bool parseArgs(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> const char* {
            if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(2); }
            return argv[++i];
        };
        if (a == "--portal") {
            std::string p = next();
            auto colon = p.rfind(':');
            if (colon != std::string::npos) { o.host = p.substr(0, colon); o.port = (uint16_t)std::atoi(p.c_str() + colon + 1); }
            else o.host = p;
        } else if (a == "--target") o.target = next();
        else if (a == "--lun") o.lun = std::strtoull(next(), nullptr, 0);
        else if (a == "--write") o.write = true;
        else if (a == "--only") o.only = next();
        else if (a == "--sessions") o.sessions = std::max(1, std::atoi(next()));
        else if (a == "--duration") o.duration = std::max(2, std::atoi(next()));
        else if (a == "--chap" || a == "--mutual") {
            std::string v = next();
            auto colon = v.find(':');
            if (colon == std::string::npos) { std::fprintf(stderr, "%s needs USER:SECRET\n", a.c_str()); std::exit(2); }
            (a == "--chap" ? o.chapUser : o.mutualUser) = v.substr(0, colon);
            (a == "--chap" ? o.chapSecret : o.mutualSecret) = v.substr(colon + 1);
        } else if (a == "-v") o.verbose++;
        else if (a == "-h" || a == "--help") { usage(); std::exit(0); }
        else { usage(); return false; }
    }
    if (o.host.empty() || o.target.empty()) { usage(); return false; }
    return true;
}

const Options* gOpt = nullptr;

// ---------------------------------------------------------------- helpers

void put16(std::vector<uint8_t>& c, size_t at, uint32_t v) { c[at] = (uint8_t)(v >> 8); c[at + 1] = (uint8_t)v; }
void put24(std::vector<uint8_t>& c, size_t at, uint32_t v) { c[at] = (uint8_t)(v >> 16); c[at + 1] = (uint8_t)(v >> 8); c[at + 2] = (uint8_t)v; }
void put32(std::vector<uint8_t>& c, size_t at, uint32_t v) { for (int i = 0; i < 4; i++) c[at + i] = (uint8_t)(v >> (24 - 8 * i)); }
uint32_t get32(const uint8_t* d) { return (uint32_t)d[0] << 24 | (uint32_t)d[1] << 16 | (uint32_t)d[2] << 8 | d[3]; }
uint32_t get24(const uint8_t* d) { return (uint32_t)d[0] << 16 | (uint32_t)d[1] << 8 | d[2]; }

std::vector<uint8_t> rw10(uint8_t op, uint32_t lba, uint16_t blocks) {
    std::vector<uint8_t> c(10, 0); c[0] = op; put32(c, 2, lba); put16(c, 7, blocks); return c;
}

// Every block carries (lba, writer, generation) in its first 24 bytes and a
// pattern derived from them in the rest, so a torn or misplaced block shows.
void fillBlock(uint8_t* b, uint32_t bs, uint64_t lba, uint32_t writer, uint32_t gen) {
    uint64_t hdr[3] = {lba, writer, gen};
    std::memcpy(b, hdr, sizeof hdr);
    uint64_t x = lba * 0x9E3779B97F4A7C15ULL ^ ((uint64_t)writer << 40) ^ gen;
    for (uint32_t i = sizeof hdr; i < bs; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; b[i] = (uint8_t)x; }
}
// Returns true if the block is intact; fills writer/gen.
bool checkBlock(const uint8_t* b, uint32_t bs, uint64_t lba, uint32_t* writer, uint32_t* gen) {
    uint64_t hdr[3];
    std::memcpy(hdr, b, sizeof hdr);
    if (hdr[0] != lba) return false;
    std::vector<uint8_t> ref(bs);
    fillBlock(ref.data(), bs, lba, (uint32_t)hdr[1], (uint32_t)hdr[2]);
    if (std::memcmp(ref.data(), b, bs) != 0) return false;
    if (writer) *writer = (uint32_t)hdr[1];
    if (gen) *gen = (uint32_t)hdr[2];
    return true;
}

// ---------------------------------------------------------------- initiator-core sessions

AuthCredentials credsFromOptions() {
    AuthCredentials c;
    if (!gOpt->chapUser.empty()) {
        c.chapEnabled = true; c.chapUsername = gOpt->chapUser; c.chapSecret = gOpt->chapSecret;
        if (!gOpt->mutualUser.empty()) {
            c.mutualChapEnabled = true; c.mutualChapUsername = gOpt->mutualUser; c.mutualChapSecret = gOpt->mutualSecret;
        }
    }
    return c;
}

// One initiator (own name, own ISID) with one session to the target.
class Client {
public:
    explicit Client(const std::string& name, const std::string& host = "", uint16_t port = 0) {
        m_init.setInitiatorName(name);
        m_init.setSessionStateChangedCallback([this](IscsiSession*, SessionState s) {
            std::lock_guard<std::mutex> l(m_m); m_state = s; m_cv.notify_all();
        });
        IscsiTargetInfo info;
        info.targetName = gOpt->target;
        info.portalAddress = host.empty() ? gOpt->host : host;
        info.portalPort = port ? port : gOpt->port;
        m_session = m_init.createSession(info, credsFromOptions());
    }
    ~Client() {
        if (m_session) {
            if (state() == SessionState::LoggedIn) {
                m_init.logoutSession(m_session);
                waitFor([](SessionState s) { return s == SessionState::LoggedOut || s == SessionState::Free; }, 5000);
            }
            m_init.removeSession(m_session);
        }
    }
    IscsiInitiator& initiator() { return m_init; }
    SessionState state() { std::lock_guard<std::mutex> l(m_m); return m_state; }
    bool waitFor(std::function<bool(SessionState)> pred, int ms) {
        std::unique_lock<std::mutex> l(m_m);
        return m_cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return pred(m_state); });
    }
    bool login(int ms = 20000) {
        if (!m_session) return false;
        m_init.loginSession(m_session);
        return waitFor([](SessionState s) { return s == SessionState::LoggedIn || s == SessionState::Failed; }, ms)
            && state() == SessionState::LoggedIn;
    }
    // Runs one command, waits; returns success and fills `in` for reads.
    bool cmd(const std::vector<uint8_t>& cdb, bool read, bool write, uint8_t* buf, uint32_t len,
             int timeoutMs = 30000, ScsiTaskResult* out = nullptr) {
        auto p = std::make_shared<std::promise<ScsiTaskResult>>();
        auto f = p->get_future();
        auto fired = std::make_shared<std::atomic<bool>>(false);
        m_session->executeScsiCommand(ByteArray(cdb.begin(), cdb.end()),
            write ? buf : nullptr, write ? len : 0, len, read, write, gOpt->lun,
            [p, fired](ScsiTaskResult r) { if (!fired->exchange(true)) p->set_value(std::move(r)); },
            read ? buf : nullptr, read ? len : 0, timeoutMs);
        if (f.wait_for(std::chrono::milliseconds(timeoutMs + 10000)) != std::future_status::ready) return false;
        ScsiTaskResult r = f.get();
        if (out) *out = r;
        return r.success && r.status == 0;
    }
    bool capacity(uint64_t& blocks, uint32_t& bs) {
        std::vector<uint8_t> c(10, 0); c[0] = 0x25;
        uint8_t d[8] = {};
        if (!cmd(c, true, false, d, 8)) return false;
        blocks = (uint64_t)get32(d) + 1; bs = get32(d + 4);
        if (get32(d) == 0xFFFFFFFF) {
            std::vector<uint8_t> c16(16, 0); c16[0] = 0x9E; c16[1] = 0x10; put32(c16, 10, 32);
            uint8_t e[32] = {};
            if (!cmd(c16, true, false, e, 32)) return false;
            blocks = ((uint64_t)get32(e) << 32 | get32(e + 4)) + 1; bs = get32(e + 8);
        }
        return bs > 0;
    }
    bool tur() { std::vector<uint8_t> c(6, 0); return cmd(c, false, false, nullptr, 0, 10000); }
    IscsiSession* session() { return m_session; }
private:
    IscsiInitiator m_init;
    IscsiSession* m_session = nullptr;
    std::mutex m_m;
    std::condition_variable m_cv;
    SessionState m_state = SessionState::Free;
};

std::atomic<int> gNameSeq{0};
std::string clientName(const char* role) {
    return std::string("iqn.2026-11.com.cetuslab:stress-") + role + "-" + std::to_string(++gNameSeq);
}

// The target is healthy if a fresh session logs in and reads block 0.
bool targetHealthy(std::string& why) {
    for (int attempt = 0; attempt < 3; attempt++) {
        Client c(clientName("health"));
        if (!c.login(15000)) { why = "health check: login failed"; std::this_thread::sleep_for(std::chrono::seconds(1)); continue; }
        uint64_t blocks; uint32_t bs;
        if (!c.capacity(blocks, bs)) { why = "health check: READ CAPACITY failed"; continue; }
        std::vector<uint8_t> b(bs);
        if (!c.cmd(rw10(0x28, 0, 1), true, false, b.data(), bs)) { why = "health check: READ failed"; continue; }
        why.clear();
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- raw iSCSI connection

class Raw {
public:
    ~Raw() { close(); }
    bool connect(const std::string& host, uint16_t port, int timeoutMs = 5000) {
        addrinfo hints{}, *res = nullptr;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0) return false;
        m_fd = ::socket(res->ai_family, SOCK_STREAM, 0);
        if (m_fd < 0) { freeaddrinfo(res); return false; }
        int one = 1;
        setsockopt(m_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
#ifdef SO_NOSIGPIPE
        setsockopt(m_fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
        fcntl(m_fd, F_SETFL, fcntl(m_fd, F_GETFL) | O_NONBLOCK);
        int rc = ::connect(m_fd, res->ai_addr, res->ai_addrlen);
        freeaddrinfo(res);
        if (rc != 0) {
            pollfd p{m_fd, POLLOUT, 0};
            if (poll(&p, 1, timeoutMs) != 1) { close(); return false; }
            int err = 0; socklen_t l = sizeof err;
            getsockopt(m_fd, SOL_SOCKET, SO_ERROR, &err, &l);
            if (err) { close(); return false; }
        }
        return true;
    }
    void close() { if (m_fd >= 0) { ::close(m_fd); m_fd = -1; } }
    bool send(const void* p, size_t n) {
        const uint8_t* b = (const uint8_t*)p;
        while (n) {
            ssize_t w = ::send(m_fd, b, n, 0);
            if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                pollfd pf{m_fd, POLLOUT, 0};
                if (poll(&pf, 1, 5000) != 1) return false;
                continue;
            }
            if (w <= 0) return false;
            b += w; n -= (size_t)w;
        }
        return true;
    }
    bool send(const std::vector<uint8_t>& v) { return send(v.data(), v.size()); }
    // 1 = got n bytes, 0 = peer closed, -1 = timeout/error
    int recvExact(uint8_t* b, size_t n, int timeoutMs) {
        auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
        while (n) {
            int left = (int)std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (left <= 0) return -1;
            pollfd p{m_fd, POLLIN, 0};
            if (poll(&p, 1, left) != 1) return -1;
            ssize_t r = ::recv(m_fd, b, n, 0);
            if (r == 0) return 0;
            if (r < 0) { if (errno == EAGAIN || errno == EINTR) continue; return 0; }
            b += r; n -= (size_t)r;
        }
        return 1;
    }
    // Reads one PDU (no digests).  1 ok, 0 closed, -1 timeout.
    int recvPdu(std::vector<uint8_t>& bhs, std::vector<uint8_t>& data, int timeoutMs = 5000, bool headerDigest = false) {
        bhs.assign(48, 0);
        int r = recvExact(bhs.data(), 48, timeoutMs);
        if (r != 1) return r;
        uint32_t ahs = bhs[4] * 4u, dlen = get24(&bhs[5]);
        uint32_t extra = ahs + (headerDigest ? 4 : 0);
        std::vector<uint8_t> skip(extra);
        if (extra && recvExact(skip.data(), extra, timeoutMs) != 1) return 0;
        data.assign((dlen + 3) & ~3u, 0);
        if (!data.empty() && recvExact(data.data(), data.size(), timeoutMs) != 1) return 0;
        data.resize(dlen);
        return 1;
    }
    // True if the peer closes (or answers with a reject/logout) within ms.
    bool closesOrRejects(int ms) {
        std::vector<uint8_t> bhs, data;
        auto end = Clock::now() + std::chrono::milliseconds(ms);
        while (Clock::now() < end) {
            int left = (int)std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
            int r = recvPdu(bhs, data, std::max(1, left));
            if (r == 0) return true;
            if (r < 0) return false;
            uint8_t op = bhs[0] & 0x3F;
            if (op == 0x3F || op == 0x26) return true;                 // Reject, Logout Response
            if (op == 0x23 && bhs[36] != 0) return true;               // Login Response with error status
        }
        return false;
    }
    int fd() const { return m_fd; }
private:
    int m_fd = -1;
};

std::string textOf(const std::map<std::string, std::string>& kv) {
    std::string s;
    for (auto& [k, v] : kv) { s += k; s += '='; s += v; s.push_back('\0'); }
    return s;
}
std::map<std::string, std::string> parseText(const std::vector<uint8_t>& d) {
    std::map<std::string, std::string> kv;
    size_t i = 0;
    while (i < d.size()) {
        size_t j = i; while (j < d.size() && d[j]) j++;
        std::string kvp((const char*)&d[i], j - i);
        auto eq = kvp.find('=');
        if (eq != std::string::npos) kv[kvp.substr(0, eq)] = kvp.substr(eq + 1);
        i = j + 1;
    }
    return kv;
}

std::vector<uint8_t> pdu(const std::vector<uint8_t>& bhs, const std::string& data) {
    std::vector<uint8_t> v = bhs;
    put24(v, 5, (uint32_t)data.size());
    v.insert(v.end(), data.begin(), data.end());
    while (v.size() % 4) v.push_back(0);
    return v;
}

struct RawSession {
    Raw conn;
    uint8_t isid[6] = {0x80, 0x12, 0x34, 0x56, 0x00, 0x00};
    uint16_t tsih = 0;
    uint32_t itt = 1, cmdSN = 1, expStatSN = 0;
    uint32_t mrdsl = 8192;

    std::vector<uint8_t> loginBhs(uint8_t csg, uint8_t nsg, bool transit) {
        std::vector<uint8_t> b(48, 0);
        b[0] = 0x43;
        b[1] = (uint8_t)((transit ? 0x80 : 0) | (csg << 2) | nsg);
        std::memcpy(&b[8], isid, 6);
        put16(b, 14, tsih);
        put32(b, 16, itt);
        put32(b, 24, cmdSN);
        put32(b, 28, expStatSN);
        return b;
    }
    // Sends one login PDU and reads the answer.  Returns false if closed.
    bool exchange(uint8_t csg, uint8_t nsg, bool transit, const std::string& text,
                  std::vector<uint8_t>& rbhs, std::map<std::string, std::string>& kv) {
        if (!conn.send(pdu(loginBhs(csg, nsg, transit), text))) return false;
        std::vector<uint8_t> data;
        if (conn.recvPdu(rbhs, data, 8000) != 1) return false;
        if ((rbhs[0] & 0x3F) != 0x23) return false;
        expStatSN = get32(&rbhs[24]) + 1;
        tsih = (uint16_t)(rbhs[14] << 8 | rbhs[15]);
        kv = parseText(data);
        return true;
    }
    // Full login to Full Feature Phase, with CHAP when configured.
    bool login(const std::string& sessionType, std::string& why, bool headerDigest = false) {
        if (!conn.connect(gOpt->host, gOpt->port)) { why = "connect failed"; return false; }
        std::map<std::string, std::string> keys = {
            {"InitiatorName", "iqn.2026-11.com.cetuslab:stress-raw"},
            {"SessionType", sessionType},
            {"AuthMethod", gOpt->chapUser.empty() ? "None" : "CHAP"},
        };
        if (sessionType == "Normal") keys["TargetName"] = gOpt->target;
        if (!gOpt->chapUser.empty()) keys["CHAP_A"] = "5";
        std::vector<uint8_t> rb; std::map<std::string, std::string> kv;
        bool transit = gOpt->chapUser.empty();
        if (!exchange(0, 1, transit, textOf(keys), rb, kv)) { why = "no login response"; return false; }
        if (rb[36] != 0) { why = "login rejected " + std::to_string(rb[36]) + "/" + std::to_string(rb[37]); return false; }
        if (!gOpt->chapUser.empty()) {
            if (!kv.count("CHAP_I") || !kv.count("CHAP_C")) { why = "no CHAP challenge"; return false; }
            uint8_t id = (uint8_t)std::stoi(kv["CHAP_I"], nullptr, 0);
            ByteArray ch = IscsiChapAuth::hexStringToBytes(kv["CHAP_C"]);
            ByteArray resp = IscsiChapAuth::md5Hash(id, gOpt->chapSecret, ch);
            std::map<std::string, std::string> a = {{"CHAP_N", gOpt->chapUser}, {"CHAP_R", IscsiChapAuth::bytesToHexString(resp)}};
            if (!exchange(0, 1, true, textOf(a), rb, kv)) { why = "no CHAP answer"; return false; }
            if (rb[36] != 0) { why = "CHAP rejected"; return false; }
        }
        // Security -> Operational
        for (int i = 0; i < 4 && !((rb[1] & 0x80) && (rb[1] & 0x03) == 1); i++)
            if (!exchange(0, 1, true, "", rb, kv)) { why = "security stage did not end"; return false; }
        std::map<std::string, std::string> op = {
            {"HeaderDigest", headerDigest ? "CRC32C" : "None"}, {"DataDigest", "None"},
            {"MaxRecvDataSegmentLength", std::to_string(mrdsl)}, {"InitialR2T", "Yes"},
            {"ImmediateData", "No"}, {"MaxBurstLength", "262144"}, {"FirstBurstLength", "65536"},
            {"ErrorRecoveryLevel", "0"}, {"MaxConnections", "1"}, {"DefaultTime2Wait", "0"},
            {"DefaultTime2Retain", "0"}, {"MaxOutstandingR2T", "1"},
            {"DataPDUInOrder", "Yes"}, {"DataSequenceInOrder", "Yes"},
        };
        if (!exchange(1, 3, true, textOf(op), rb, kv)) { why = "no operational answer"; return false; }
        for (int i = 0; i < 4 && !((rb[1] & 0x80) && (rb[1] & 0x03) == 3); i++)
            if (!exchange(1, 3, true, "", rb, kv)) { why = "operational stage did not end"; return false; }
        if (rb[36] != 0) { why = "operational stage rejected"; return false; }
        return true;
    }
    std::vector<uint8_t> scsiBhs(const std::vector<uint8_t>& cdb, bool read, bool write, uint32_t edtl, uint32_t tag) {
        std::vector<uint8_t> b(48, 0);
        b[0] = 0x01;
        b[1] = (uint8_t)(0x80 | (read ? 0x40 : 0) | (write ? 0x20 : 0) | 0x01);
        b[8] = 0; b[9] = (uint8_t)gOpt->lun;
        put32(b, 16, tag);
        put32(b, 20, edtl);
        put32(b, 24, cmdSN);
        put32(b, 28, expStatSN);
        std::copy(cdb.begin(), cdb.end(), b.begin() + 32);
        return b;
    }
    std::vector<uint8_t> dataOutBhs(uint32_t tag, uint32_t ttt, uint32_t offset, uint32_t dataSN, bool final) {
        std::vector<uint8_t> b(48, 0);
        b[0] = 0x05; b[1] = final ? 0x80 : 0;
        b[9] = (uint8_t)gOpt->lun;
        put32(b, 16, tag); put32(b, 20, ttt); put32(b, 28, expStatSN); put32(b, 36, dataSN); put32(b, 40, offset);
        return b;
    }
    // Waits for the SCSI Response (skipping Data-In / R2T / NOP-In) for tag.
    int waitResponse(uint32_t tag, int ms, uint8_t* status = nullptr) {
        auto end = Clock::now() + std::chrono::milliseconds(ms);
        std::vector<uint8_t> bhs, data;
        while (Clock::now() < end) {
            int r = conn.recvPdu(bhs, data, 2000);
            if (r == 0) return 0;
            if (r < 0) continue;
            uint8_t op = bhs[0] & 0x3F;
            if (op == 0x21 && get32(&bhs[16]) == tag) { if (status) *status = bhs[3]; expStatSN = get32(&bhs[24]) + 1; return 1; }
            if (op == 0x25 && get32(&bhs[16]) == tag && (bhs[1] & 0x01)) { if (status) *status = bhs[3]; return 1; }
        }
        return -1;
    }
};

// ---------------------------------------------------------------- framework

enum class Outcome { Pass, Fail, Skipped };
struct Test {
    const char* name;
    bool writes;
    std::function<Outcome(std::string&)> fn;
};

struct Geometry { uint64_t blocks = 0; uint32_t bs = 0; };
Geometry gGeo;

// The write tests use LBAs [kScratchStart, kScratchStart + kScratchBlocks).
uint64_t gScratchStart = 0, gScratchBlocks = 0;

#define CHECK(cond, msg) do { if (!(cond)) { why = (msg); return Outcome::Fail; } } while (0)

// ---------------------------------------------------------------- concurrency

// N sessions, each owning a region; random sizes, queue of writes then
// verified reads, for --duration seconds.
Outcome tMultiSessionIntegrity(std::string& why) {
    const int n = gOpt->sessions;
    const uint64_t region = gScratchBlocks / (uint64_t)n;
    if (region < 64) { why = "LUN too small"; return Outcome::Skipped; }
    std::atomic<bool> stop{false};
    std::atomic<long> ops{0};
    std::mutex wm; std::string firstError;
    auto fail = [&](const std::string& e) { std::lock_guard<std::mutex> l(wm); if (firstError.empty()) firstError = e; stop = true; };
    std::vector<std::thread> th;
    for (int s = 0; s < n; s++) th.emplace_back([&, s] {
        Client c(clientName("mix"));
        if (!c.login()) { fail("session " + std::to_string(s) + " login failed"); return; }
        std::mt19937 rng(1000 + s);
        const uint64_t base = gScratchStart + region * s;
        std::vector<uint32_t> gen(region, 0);
        const uint32_t bs = gGeo.bs;
        uint32_t g = 1;
        auto end = Clock::now() + std::chrono::seconds(gOpt->duration);
        while (!stop && Clock::now() < end) {
            uint32_t cnt = 1 + rng() % std::min<uint64_t>(256, region);
            uint64_t off = rng() % (region - cnt + 1);
            std::vector<uint8_t> buf((size_t)cnt * bs);
            if (rng() % 2) {
                for (uint32_t i = 0; i < cnt; i++) fillBlock(&buf[(size_t)i * bs], bs, base + off + i, (uint32_t)s, g);
                if (!c.cmd(rw10(0x2A, (uint32_t)(base + off), (uint16_t)cnt), false, true, buf.data(), (uint32_t)buf.size())) {
                    fail("session " + std::to_string(s) + " WRITE failed"); return; }
                for (uint32_t i = 0; i < cnt; i++) gen[off + i] = g;
                g++;
            } else {
                if (!c.cmd(rw10(0x28, (uint32_t)(base + off), (uint16_t)cnt), true, false, buf.data(), (uint32_t)buf.size())) {
                    fail("session " + std::to_string(s) + " READ failed"); return; }
                for (uint32_t i = 0; i < cnt; i++) {
                    if (!gen[off + i]) continue;
                    uint32_t w, gg;
                    if (!checkBlock(&buf[(size_t)i * bs], bs, base + off + i, &w, &gg) || w != (uint32_t)s || gg != gen[off + i]) {
                        fail("session " + std::to_string(s) + " read back wrong data at LBA " + std::to_string(base + off + i)); return; }
                }
            }
            ops++;
        }
    });
    for (auto& t : th) t.join();
    if (!firstError.empty()) { why = firstError; return Outcome::Fail; }
    why = std::to_string(ops.load()) + " verified commands on " + std::to_string(n) + " sessions";
    return Outcome::Pass;
}

// Writers race on the same blocks; every block must end up whole (one
// writer's complete block, never a mix).
Outcome tSharedBlocks(std::string& why) {
    const int n = gOpt->sessions;
    const uint32_t cnt = 64, bs = gGeo.bs;
    const uint64_t base = gScratchStart;
    std::atomic<bool> bad{false};
    std::vector<std::thread> th;
    for (int s = 0; s < n; s++) th.emplace_back([&, s] {
        Client c(clientName("race"));
        if (!c.login()) { bad = true; return; }
        std::vector<uint8_t> buf((size_t)cnt * bs);
        for (uint32_t g = 1; g <= 40 && !bad; g++) {
            for (uint32_t i = 0; i < cnt; i++) fillBlock(&buf[(size_t)i * bs], bs, base + i, (uint32_t)s, g);
            if (!c.cmd(rw10(0x2A, (uint32_t)base, (uint16_t)cnt), false, true, buf.data(), (uint32_t)buf.size())) bad = true;
        }
    });
    for (auto& t : th) t.join();
    CHECK(!bad, "a racing writer failed");
    Client c(clientName("race-check"));
    CHECK(c.login(), "verifier login failed");
    std::vector<uint8_t> buf((size_t)cnt * bs);
    CHECK(c.cmd(rw10(0x28, (uint32_t)base, (uint16_t)cnt), true, false, buf.data(), (uint32_t)buf.size()), "READ failed");
    for (uint32_t i = 0; i < cnt; i++)
        CHECK(checkBlock(&buf[(size_t)i * bs], bs, base + i, nullptr, nullptr), "torn block at LBA " + std::to_string(base + i));
    why = std::to_string(n) + " writers x 40 rounds, all blocks whole";
    return Outcome::Pass;
}

Outcome tLoginChurn(std::string& why) {
    const int threads = std::max(4, gOpt->sessions * 2), cycles = 15;
    std::atomic<int> ok{0}, failed{0};
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back([&] {
        for (int i = 0; i < cycles; i++) {
            Client c(clientName("churn"));
            if (c.login(20000) && c.tur()) ok++; else failed++;
        }
    });
    for (auto& t : th) t.join();
    CHECK(failed == 0, std::to_string(failed.load()) + " of " + std::to_string(threads * cycles) + " login/TUR/logout cycles failed");
    std::string h;
    CHECK(targetHealthy(h), "after churn: " + h);
    why = std::to_string(ok.load()) + " login/TUR/logout cycles";
    return Outcome::Pass;
}

Outcome tDiscoveryStorm(std::string& why) {
    const int n = 16;
    std::atomic<int> found{0}, failed{0};
    std::vector<std::thread> th;
    for (int i = 0; i < n; i++) th.emplace_back([&] {
        IscsiInitiator init;
        init.setInitiatorName(clientName("disc"));
        init.setDiscoveryTimeoutMs(15000);
        auto p = std::make_shared<std::promise<bool>>();
        auto f = p->get_future();
        auto fired = std::make_shared<std::atomic<bool>>(false);
        init.setTargetsDiscoveredCallback([p, fired](const std::vector<IscsiTargetInfo>& t) {
            bool has = false;
            for (auto& x : t) if (x.targetName == gOpt->target) has = true;
            if (!fired->exchange(true)) p->set_value(has);
        });
        init.setDiscoveryFailedCallback([p, fired](const std::string&) { if (!fired->exchange(true)) p->set_value(false); });
        init.discoverTargets(gOpt->host, gOpt->port, credsFromOptions());
        if (f.wait_for(std::chrono::seconds(25)) == std::future_status::ready && f.get()) found++; else failed++;
    });
    for (auto& t : th) t.join();
    CHECK(failed == 0, std::to_string(failed.load()) + " of " + std::to_string(n) + " concurrent discoveries failed");
    why = std::to_string(n) + " concurrent SendTargets";
    return Outcome::Pass;
}

// ---------------------------------------------------------------- robustness (raw)

// Each case runs, then the target must still serve a normal session.  A
// note starting with '!' is a protocol violation by the target.
Outcome robust(std::string& why, const std::function<std::string()>& attack) {
    std::string note = attack();
    std::string h;
    if (!targetHealthy(h)) { why = h + (note.empty() ? "" : " (after: " + note + ")"); return Outcome::Fail; }
    if (!note.empty() && note[0] == '!') { why = note.substr(1); return Outcome::Fail; }
    why = note;
    return Outcome::Pass;
}

std::vector<uint8_t> randomBytes(size_t n, uint32_t seed) {
    std::mt19937 r(seed); std::vector<uint8_t> v(n); for (auto& b : v) b = (uint8_t)r(); return v;
}

Outcome tGarbage(std::string& why) {
    return robust(why, [] {
        Raw r; if (!r.connect(gOpt->host, gOpt->port)) return std::string("connect failed");
        r.send(randomBytes(4096, 7));
        return std::string(r.closesOrRejects(5000) ? "target closed the connection" : "!target kept the connection after garbage");
    });
}
Outcome tTruncatedHeader(std::string& why) {
    return robust(why, [] {
        for (int n : {1, 20, 47}) { Raw r; if (r.connect(gOpt->host, gOpt->port)) { auto b = randomBytes((size_t)n, (uint32_t)n); b[0] = 0x43; r.send(b); } }
        return std::string();
    });
}
Outcome tHugeDataSegment(std::string& why) {
    return robust(why, [] {
        RawSession s; if (!s.conn.connect(gOpt->host, gOpt->port)) return std::string("connect failed");
        auto b = s.loginBhs(0, 1, true); put24(b, 5, 0xFFFFFF);
        s.conn.send(b);
        s.conn.send(randomBytes(256 * 1024, 3));
        return std::string(s.conn.closesOrRejects(5000) ? "target refused it" : "!target accepted a 16 MiB login data segment");
    });
}
Outcome tScsiBeforeLogin(std::string& why) {
    return robust(why, [] {
        RawSession s; if (!s.conn.connect(gOpt->host, gOpt->port)) return std::string("connect failed");
        s.conn.send(pdu(s.scsiBhs(rw10(0x28, 0, 1), true, false, 512, 1), ""));
        return std::string(s.conn.closesOrRejects(5000) ? "refused" : "!SCSI command before login did not end the connection");
    });
}
Outcome tLoginMissingInitiatorName(std::string& why) {
    std::string seen;
    Outcome o = robust(why, [&seen] {
        RawSession s; if (!s.conn.connect(gOpt->host, gOpt->port)) return std::string("connect failed");
        std::vector<uint8_t> rb; std::map<std::string, std::string> kv;
        bool got = s.exchange(0, 1, true, textOf({{"SessionType", "Normal"}, {"TargetName", gOpt->target}, {"AuthMethod", "None"}}), rb, kv);
        seen = got ? (rb[36] ? "rejected" : "ACCEPTED") : "closed";
        return seen;
    });
    if (o == Outcome::Pass && seen == "ACCEPTED") { why = "login without InitiatorName was accepted"; return Outcome::Fail; }
    return o;
}
Outcome tLoginUnknownTarget(std::string& why) {
    std::string seen;
    Outcome o = robust(why, [&seen] {
        RawSession s; if (!s.conn.connect(gOpt->host, gOpt->port)) return std::string("connect failed");
        std::vector<uint8_t> rb; std::map<std::string, std::string> kv;
        bool got = s.exchange(0, 1, true, textOf({{"InitiatorName", "iqn.2026-11.com.cetuslab:stress"}, {"SessionType", "Normal"},
            {"TargetName", "iqn.2000-01.invalid:no-such-target"}, {"AuthMethod", "None"}}), rb, kv);
        seen = got ? (rb[36] == 2 ? "rejected " + std::to_string(rb[36]) + "/" + std::to_string(rb[37]) : "status " + std::to_string(rb[36])) : "closed";
        return seen;
    });
    if (o == Outcome::Pass && seen.rfind("rejected", 0) != 0 && seen != "closed") { why = "unknown target not rejected (" + seen + ")"; return Outcome::Fail; }
    return o;
}
Outcome tLoginBadVersion(std::string& why) {
    return robust(why, [] {
        RawSession s; if (!s.conn.connect(gOpt->host, gOpt->port)) return std::string("connect failed");
        auto b = s.loginBhs(0, 1, true); b[2] = 0x20; b[3] = 0x10;  // versions the target cannot speak
        std::string t = textOf({{"InitiatorName", "iqn.2026-11.com.cetuslab:stress"}, {"SessionType", "Normal"}, {"TargetName", gOpt->target}, {"AuthMethod", "None"}});
        s.conn.send(pdu(b, t));
        return std::string(s.conn.closesOrRejects(5000) ? "refused" : "!unsupported version accepted");
    });
}
Outcome tLoginJunkKeys(std::string& why) {
    return robust(why, [] {
        std::string notes;
        const std::vector<std::map<std::string, std::string>> variants = {
            {{"MaxRecvDataSegmentLength", "0"}}, {{"MaxRecvDataSegmentLength", "abc"}},
            {{"MaxRecvDataSegmentLength", "99999999999999999999"}}, {{"HeaderDigest", "Bogus"}},
            {{"FirstBurstLength", "-1"}}, {{"X-unknown-key", "1"}}, {{std::string(300, 'K'), "v"}},
            {{"ErrorRecoveryLevel", "7"}}, {{"MaxBurstLength", ""}},
        };
        for (auto v : variants) {
            RawSession s; if (!s.conn.connect(gOpt->host, gOpt->port)) continue;
            v["InitiatorName"] = "iqn.2026-11.com.cetuslab:stress"; v["SessionType"] = "Normal"; v["TargetName"] = gOpt->target;
            v["AuthMethod"] = gOpt->chapUser.empty() ? "None" : "CHAP";
            std::vector<uint8_t> rb; std::map<std::string, std::string> kv;
            s.exchange(0, 1, true, textOf(v), rb, kv);
        }
        // Unterminated and oversized text.
        { RawSession s; if (s.conn.connect(gOpt->host, gOpt->port)) { std::string t(60000, 'A'); s.conn.send(pdu(s.loginBhs(0, 1, true), t)); s.conn.closesOrRejects(3000); } }
        return notes;
    });
}
Outcome tChapAbuse(std::string& why) {
    if (gOpt->chapUser.empty()) { why = "target has no CHAP configured (use --chap)"; return Outcome::Skipped; }
    std::vector<std::string> accepted;
    Outcome o = robust(why, [&accepted] {
        auto start = [](RawSession& s, std::map<std::string, std::string>& kv, std::vector<uint8_t>& rb, const char* alg) {
            if (!s.conn.connect(gOpt->host, gOpt->port)) return false;
            return s.exchange(0, 1, false, textOf({{"InitiatorName", "iqn.2026-11.com.cetuslab:stress"}, {"SessionType", "Normal"},
                {"TargetName", gOpt->target}, {"AuthMethod", "CHAP"}, {"CHAP_A", alg}}), rb, kv);
        };
        auto finish = [&accepted](RawSession& s, const char* name, std::map<std::string, std::string> answer) {
            std::vector<uint8_t> rb; std::map<std::string, std::string> kv;
            if (s.exchange(0, 1, true, textOf(answer), rb, kv) && rb[36] == 0) accepted.push_back(name);
        };
        { RawSession s; std::vector<uint8_t> rb; std::map<std::string, std::string> kv;
          if (start(s, kv, rb, "99") && rb[36] == 0 && kv.count("CHAP_C")) accepted.push_back("CHAP_A=99"); }
        { RawSession s; std::vector<uint8_t> rb; std::map<std::string, std::string> kv;
          if (start(s, kv, rb, "5")) finish(s, "non-hex CHAP_R", {{"CHAP_N", gOpt->chapUser}, {"CHAP_R", "0xzzzz"}}); }
        { RawSession s; std::vector<uint8_t> rb; std::map<std::string, std::string> kv;
          if (start(s, kv, rb, "5")) finish(s, "empty CHAP_R", {{"CHAP_N", gOpt->chapUser}, {"CHAP_R", ""}}); }
        { RawSession s; std::vector<uint8_t> rb; std::map<std::string, std::string> kv;
          if (start(s, kv, rb, "5") && kv.count("CHAP_I")) {
              uint8_t id = (uint8_t)std::stoi(kv["CHAP_I"], nullptr, 0);
              ByteArray ch = IscsiChapAuth::hexStringToBytes(kv["CHAP_C"]);
              ByteArray resp = IscsiChapAuth::md5Hash(id, gOpt->chapSecret, ch);
              finish(s, "wrong CHAP_N", {{"CHAP_N", "intruder"}, {"CHAP_R", IscsiChapAuth::bytesToHexString(resp)}});
          } }
        { RawSession s; std::vector<uint8_t> rb; std::map<std::string, std::string> kv;
          if (start(s, kv, rb, "5") && kv.count("CHAP_I")) {
              // Reflection: ask the target to answer its own challenge.
              uint8_t id = (uint8_t)std::stoi(kv["CHAP_I"], nullptr, 0);
              ByteArray ch = IscsiChapAuth::hexStringToBytes(kv["CHAP_C"]);
              ByteArray resp = IscsiChapAuth::md5Hash(id, gOpt->chapSecret, ch);
              finish(s, "reflected challenge", {{"CHAP_N", gOpt->chapUser}, {"CHAP_R", IscsiChapAuth::bytesToHexString(resp)},
                                                {"CHAP_I", kv["CHAP_I"]}, {"CHAP_C", kv["CHAP_C"]}});
          } }
        { RawSession s; std::vector<uint8_t> rb; std::map<std::string, std::string> kv;   // skip auth, jump to FFP
          if (s.conn.connect(gOpt->host, gOpt->port) &&
              s.exchange(0, 3, true, textOf({{"InitiatorName", "iqn.2026-11.com.cetuslab:stress"}, {"SessionType", "Normal"},
                  {"TargetName", gOpt->target}, {"AuthMethod", "None"}}), rb, kv) && rb[36] == 0 && (rb[1] & 0x80))
              accepted.push_back("AuthMethod=None");
        }
        return std::string();
    });
    if (o == Outcome::Pass && !accepted.empty()) {
        why = "target accepted: ";
        for (auto& a : accepted) why += a + "; ";
        return Outcome::Fail;
    }
    if (o == Outcome::Pass) why = "all 6 abuses refused";
    return o;
}

// Full-feature cases on a raw session.
Outcome ffp(std::string& why, const char* what, const std::function<std::string(RawSession&)>& body) {
    return robust(why, [&]() -> std::string {
        RawSession s; std::string w;
        if (!s.login("Normal", w)) return std::string("raw login failed: ") + w;
        return body(s);
    });
}
Outcome tReservedOpcode(std::string& why) {
    return ffp(why, "reserved opcode", [](RawSession& s) {
        std::vector<uint8_t> b(48, 0); b[0] = 0x1D; b[1] = 0x80; put32(b, 16, 77); put32(b, 24, s.cmdSN);
        s.conn.send(b);
        return std::string(s.conn.closesOrRejects(3000) ? "rejected" : "!reserved opcode neither rejected nor closed");
    });
}
Outcome tDuplicateTag(std::string& why) {
    return ffp(why, "duplicate ITT", [](RawSession& s) {
        for (int i = 0; i < 2; i++) { s.conn.send(pdu(s.scsiBhs(rw10(0x28, 0, 8), true, false, 4096, 42), "")); s.cmdSN++; }
        s.waitResponse(42, 3000); s.waitResponse(42, 3000);
        return std::string();
    });
}
Outcome tDataOutUnknownTag(std::string& why) {
    return ffp(why, "Data-Out for unknown ITT", [](RawSession& s) {
        s.conn.send(pdu(s.dataOutBhs(0xDEAD, 0x1234, 0, 0, true), std::string(512, 'x')));
        uint32_t tag = 9; s.conn.send(pdu(s.scsiBhs(std::vector<uint8_t>(6, 0), false, false, 0, tag), "")); s.cmdSN++;
        return std::string(s.waitResponse(tag, 5000) == 1 ? "session still serves commands" : "!session did not answer TUR");
    });
}
Outcome tDataOutBeyondBuffer(std::string& why) {
    if (!gOpt->write) { why = "needs --write"; return Outcome::Skipped; }
    return ffp(why, "Data-Out beyond the buffer", [](RawSession& s) {
        uint32_t tag = 11, bs = gGeo.bs;
        s.conn.send(pdu(s.scsiBhs(rw10(0x2A, (uint32_t)gScratchStart, 1), false, true, bs, tag), "")); s.cmdSN++;
        // Wait for the R2T, then answer with data far past the buffer and an oversized burst.
        std::vector<uint8_t> bhs, data; uint32_t ttt = 0xFFFFFFFF;
        for (int i = 0; i < 5; i++) { if (s.conn.recvPdu(bhs, data, 3000) != 1) break; if ((bhs[0] & 0x3F) == 0x31) { ttt = get32(&bhs[20]); break; } }
        s.conn.send(pdu(s.dataOutBhs(tag, ttt, 1u << 30, 0, false), std::string(4096, 'y')));
        s.conn.send(pdu(s.dataOutBhs(tag, ttt, 0, 1, true), std::string(bs + 4096, 'z')));
        s.waitResponse(tag, 5000);
        return std::string();
    });
}
Outcome tCmdSNOutOfWindow(std::string& why) {
    return ffp(why, "CmdSN out of window", [](RawSession& s) {
        uint32_t saved = s.cmdSN;
        s.cmdSN = saved + 100000;
        s.conn.send(pdu(s.scsiBhs(std::vector<uint8_t>(6, 0), false, false, 0, 21), ""));
        s.cmdSN = saved;
        s.conn.send(pdu(s.scsiBhs(std::vector<uint8_t>(6, 0), false, false, 0, 22), "")); s.cmdSN++;
        return std::string(s.waitResponse(22, 5000) == 1 ? "in-window command still served" : "!in-window command not served");
    });
}
Outcome tAbandonedWrite(std::string& why) {
    if (!gOpt->write) { why = "needs --write"; return Outcome::Skipped; }
    return robust(why, [] {
        for (int round = 0; round < 5; round++) {
            RawSession s; std::string w;
            if (!s.login("Normal", w)) return "raw login failed: " + w;
            uint32_t len = 256 * 1024;
            s.conn.send(pdu(s.scsiBhs(rw10(0x2A, (uint32_t)gScratchStart, (uint16_t)(len / gGeo.bs)), false, true, len, 5), ""));
            std::vector<uint8_t> bhs, data;
            if (s.conn.recvPdu(bhs, data, 3000) == 1 && (bhs[0] & 0x3F) == 0x31)
                s.conn.send(pdu(s.dataOutBhs(5, get32(&bhs[20]), 0, 0, false), std::string(4096, 'q')));
            // ...and disconnect mid-burst.
        }
        return std::string("5 writes abandoned mid-burst");
    });
}
Outcome tIdleConnectionFlood(std::string& why) {
    return robust(why, [] {
        std::vector<std::unique_ptr<Raw>> conns;
        for (int i = 0; i < 150; i++) { auto r = std::make_unique<Raw>(); if (r->connect(gOpt->host, gOpt->port, 2000)) conns.push_back(std::move(r)); }
        std::string note = std::to_string(conns.size()) + " idle connections";
        std::string h;
        bool healthyWhileHeld = targetHealthy(h);
        conns.clear();
        return note + (healthyWhileHeld ? ", target served a session meanwhile" : ", target refused sessions while flooded");
    });
}
Outcome tBadHeaderDigest(std::string& why) {
    return robust(why, [] {
        RawSession s; std::string w;
        if (!s.login("Normal", w, true)) return "raw login failed: " + w;
        auto b = s.scsiBhs(std::vector<uint8_t>(6, 0), false, false, 0, 3);
        uint32_t crc = IscsiPdu::computeCRC32C(b.data(), b.size()) ^ 0xFFFFFFFF;   // wrong on purpose
        b.push_back((uint8_t)crc); b.push_back((uint8_t)(crc >> 8)); b.push_back((uint8_t)(crc >> 16)); b.push_back((uint8_t)(crc >> 24));
        s.conn.send(b);
        return std::string(s.conn.closesOrRejects(5000) ? "connection dropped" : "!header digest error ignored");
    });
}
Outcome tSlowLogin(std::string& why) {
    return robust(why, [] {
        RawSession s; if (!s.conn.connect(gOpt->host, gOpt->port)) return std::string("connect failed");
        auto p = pdu(s.loginBhs(0, 1, true), textOf({{"InitiatorName", "iqn.2026-11.com.cetuslab:stress"}, {"SessionType", "Discovery"}, {"AuthMethod", "None"}}));
        for (size_t i = 0; i < p.size(); i++) { s.conn.send(&p[i], 1); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        std::vector<uint8_t> bhs, data;
        return std::string(s.conn.recvPdu(bhs, data, 5000) == 1 ? "byte-at-a-time login answered" : "no answer");
    });
}
Outcome tSessionReinstatement(std::string& why) {
    return robust(why, [] {
        RawSession a, b; std::string w;
        if (!a.login("Normal", w)) return "first login failed: " + w;
        std::memcpy(b.isid, a.isid, 6);                 // same ISID + InitiatorName, TSIH 0
        if (!b.login("Normal", w)) return "reinstating login failed: " + w;
        uint32_t tag = 30; b.conn.send(pdu(b.scsiBhs(std::vector<uint8_t>(6, 0), false, false, 0, tag), "")); b.cmdSN++;
        return std::string(b.waitResponse(tag, 5000) == 1 ? "new session serves commands" : "!new session silent");
    });
}
Outcome tLogoutThenCommand(std::string& why) {
    return ffp(why, "command after logout", [](RawSession& s) {
        std::vector<uint8_t> b(48, 0); b[0] = 0x46; b[1] = 0x80; put32(b, 16, 50); put32(b, 24, s.cmdSN); put32(b, 28, s.expStatSN);
        s.conn.send(b);
        std::vector<uint8_t> bhs, data; s.conn.recvPdu(bhs, data, 3000);
        s.conn.send(pdu(s.scsiBhs(rw10(0x28, 0, 1), true, false, gGeo.bs, 51), ""));
        return std::string();
    });
}
Outcome tNopPing(std::string& why) {
    std::string seen;
    Outcome o = ffp(why, "NOP-Out ping", [&seen](RawSession& s) {
        std::string payload(1024, 'p');
        std::vector<uint8_t> b(48, 0); b[0] = 0x40; b[1] = 0x80; put32(b, 16, 60); put32(b, 20, 0xFFFFFFFF); put32(b, 24, s.cmdSN); put32(b, 28, s.expStatSN);
        s.conn.send(pdu(b, payload));
        std::vector<uint8_t> bhs, data;
        for (int i = 0; i < 4; i++) if (s.conn.recvPdu(bhs, data, 3000) == 1 && (bhs[0] & 0x3F) == 0x20 && get32(&bhs[16]) == 60) {
            seen = data == std::vector<uint8_t>(payload.begin(), payload.end()) ? "echoed" : "answered without the data";
            return seen;
        }
        seen = "no NOP-In"; return seen;
    });
    if (o == Outcome::Pass && seen != "echoed") { why = "NOP-Out ping " + seen; return Outcome::Fail; }
    return o;
}

// ---------------------------------------------------------------- stability: connection drops

class Proxy {
public:
    bool start() {
        m_listen = ::socket(AF_INET, SOCK_STREAM, 0);
        int one = 1; setsockopt(m_listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = 0;
        if (bind(m_listen, (sockaddr*)&a, sizeof a) != 0 || listen(m_listen, 8) != 0) return false;
        socklen_t l = sizeof a; getsockname(m_listen, (sockaddr*)&a, &l);
        m_port = ntohs(a.sin_port);
        m_thread = std::thread([this] { run(); });
        return true;
    }
    ~Proxy() { m_stop = true; ::shutdown(m_listen, SHUT_RDWR); ::close(m_listen); cut(); if (m_thread.joinable()) m_thread.join(); }
    uint16_t port() const { return m_port; }
    void cut() {
        std::lock_guard<std::mutex> l(m_m);
        for (auto& [c, t] : m_pairs) { ::shutdown(c, SHUT_RDWR); ::shutdown(t, SHUT_RDWR); }
        m_cuts++;
    }
    int cuts() const { return m_cuts; }
private:
    void run() {
        while (!m_stop) {
            int c = ::accept(m_listen, nullptr, nullptr);
            if (c < 0) { if (m_stop) return; continue; }
            Raw up;
            if (!up.connect(gOpt->host, gOpt->port)) { ::close(c); continue; }
            int t = ::dup(up.fd());
            fcntl(t, F_SETFL, fcntl(t, F_GETFL) & ~O_NONBLOCK);
            { std::lock_guard<std::mutex> l(m_m); m_pairs.push_back({c, t}); }
            std::thread([this, c, t] { pump(c, t); }).detach();
        }
    }
    void pump(int a, int b) {
        pollfd p[2] = {{a, POLLIN, 0}, {b, POLLIN, 0}};
        std::vector<uint8_t> buf(256 * 1024);
        while (!m_stop) {
            if (poll(p, 2, 500) < 0) break;
            bool done = false;
            for (int i = 0; i < 2 && !done; i++) {
                if (!(p[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
                ssize_t n = ::recv(p[i].fd, buf.data(), buf.size(), 0);
                if (n <= 0) { done = true; break; }
                const uint8_t* q = buf.data(); ssize_t left = n;
                while (left > 0) { ssize_t w = ::send(p[1 - i].fd, q, (size_t)left, 0); if (w <= 0) { done = true; break; } q += w; left -= w; }
            }
            if (done) break;
        }
        { std::lock_guard<std::mutex> l(m_m);
          m_pairs.erase(std::remove_if(m_pairs.begin(), m_pairs.end(), [&](auto& x) { return x.first == a; }), m_pairs.end()); }
        ::close(a); ::close(b);
    }
    int m_listen = -1;
    uint16_t m_port = 0;
    std::atomic<bool> m_stop{false};
    std::atomic<int> m_cuts{0};
    std::thread m_thread;
    std::mutex m_m;
    std::vector<std::pair<int, int>> m_pairs;
};

Outcome tConnectionDrops(std::string& why) {
    Proxy proxy;
    CHECK(proxy.start(), "proxy did not start");
    Client c(clientName("drops"), "127.0.0.1", proxy.port());
    c.initiator().setRecoveryPolicy(20, 1);
    c.session()->setRecoveryPolicy(20, 1);
    CHECK(c.login(), "login through the proxy failed");
    const uint32_t bs = gGeo.bs;
    const uint64_t region = std::min<uint64_t>(gScratchBlocks, 8192);
    std::vector<uint32_t> gen(region, 0);
    std::mt19937 rng(77);
    std::atomic<bool> stop{false};
    std::thread cutter([&] {
        while (!stop) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500 + rng() % 1500));
            if (!stop) proxy.cut();
        }
    });
    long done = 0, retried = 0; uint32_t g = 1;
    auto end = Clock::now() + std::chrono::seconds(gOpt->duration);
    std::string err;
    while (Clock::now() < end && err.empty()) {
        uint32_t cnt = 1 + rng() % 128;
        uint64_t off = rng() % (region - cnt + 1);
        std::vector<uint8_t> buf((size_t)cnt * bs);
        for (uint32_t i = 0; i < cnt; i++) fillBlock(&buf[(size_t)i * bs], bs, gScratchStart + off + i, 9, g);
        // A command cut by a drop fails; the application retries it.
        bool ok = false;
        for (int attempt = 0; attempt < 40 && !ok; attempt++) {
            if (c.state() != SessionState::LoggedIn) c.waitFor([](SessionState s) { return s == SessionState::LoggedIn; }, 3000);
            ok = c.cmd(rw10(0x2A, (uint32_t)(gScratchStart + off), (uint16_t)cnt), false, true, buf.data(), (uint32_t)buf.size(), 10000);
            if (!ok) retried++;
        }
        if (!ok) { err = "a WRITE never succeeded across reconnects (session state " + std::to_string((int)c.state()) + ")"; break; }
        for (uint32_t i = 0; i < cnt; i++) gen[off + i] = g;
        g++; done++;
    }
    stop = true; cutter.join();
    CHECK(err.empty(), err);
    CHECK(proxy.cuts() > 0, "no connection was cut");
    // Verify everything on a direct session.
    Client v(clientName("drops-verify"));
    CHECK(v.login(), "verify login failed");
    for (uint64_t off = 0; off < region; off += 128) {
        uint32_t cnt = (uint32_t)std::min<uint64_t>(128, region - off);
        std::vector<uint8_t> buf((size_t)cnt * bs);
        CHECK(v.cmd(rw10(0x28, (uint32_t)(gScratchStart + off), (uint16_t)cnt), true, false, buf.data(), (uint32_t)buf.size()), "verify READ failed");
        for (uint32_t i = 0; i < cnt; i++) {
            if (!gen[off + i]) continue;
            uint32_t w, gg;
            CHECK(checkBlock(&buf[(size_t)i * bs], bs, gScratchStart + off + i, &w, &gg) && gg == gen[off + i],
                  "LBA " + std::to_string(gScratchStart + off + i) + " lost or stale after reconnects");
        }
    }
    why = std::to_string(done) + " writes verified across " + std::to_string(proxy.cuts()) + " cut connections (" +
          std::to_string(retried) + " retried)";
    return Outcome::Pass;
}

} // namespace

int main(int argc, char** argv) {
    Options opt;
    if (!parseArgs(argc, argv, opt)) return 2;
    gOpt = &opt;
    signal(SIGPIPE, SIG_IGN);
    IscsiLogger::instance()->setMinLevel(opt.verbose > 1 ? LogInfo : static_cast<LogLevel>(LogError + 1));

    {
        Client c(clientName("probe"));
        if (!c.login()) { std::fprintf(stderr, "login to %s at %s:%u failed\n", opt.target.c_str(), opt.host.c_str(), opt.port); return 2; }
        if (!c.capacity(gGeo.blocks, gGeo.bs)) { std::fprintf(stderr, "READ CAPACITY failed\n"); return 2; }
    }
    // Write tests use the middle of the LUN, at most 64 MiB of it.
    gScratchBlocks = std::min<uint64_t>(gGeo.blocks / 2, (64ull << 20) / gGeo.bs);
    gScratchStart = gGeo.blocks / 4;
    std::printf("target %s at %s:%u LUN %llu: %llu blocks of %u bytes\n", opt.target.c_str(), opt.host.c_str(), opt.port,
                (unsigned long long)opt.lun, (unsigned long long)gGeo.blocks, gGeo.bs);

    const std::vector<Test> tests = {
        {"concurrency.multi-session-integrity", true, tMultiSessionIntegrity},
        {"concurrency.shared-blocks-atomic", true, tSharedBlocks},
        {"concurrency.login-churn", false, tLoginChurn},
        {"concurrency.discovery-storm", false, tDiscoveryStorm},
        {"robustness.garbage-before-login", false, tGarbage},
        {"robustness.truncated-header", false, tTruncatedHeader},
        {"robustness.huge-data-segment", false, tHugeDataSegment},
        {"robustness.scsi-before-login", false, tScsiBeforeLogin},
        {"robustness.login-missing-initiator-name", false, tLoginMissingInitiatorName},
        {"robustness.login-unknown-target", false, tLoginUnknownTarget},
        {"robustness.login-bad-version", false, tLoginBadVersion},
        {"robustness.login-junk-keys", false, tLoginJunkKeys},
        {"robustness.chap-abuse", false, tChapAbuse},
        {"robustness.slow-login", false, tSlowLogin},
        {"robustness.session-reinstatement", false, tSessionReinstatement},
        {"robustness.reserved-opcode", false, tReservedOpcode},
        {"robustness.duplicate-task-tag", false, tDuplicateTag},
        {"robustness.data-out-unknown-tag", false, tDataOutUnknownTag},
        {"robustness.data-out-beyond-buffer", true, tDataOutBeyondBuffer},
        {"robustness.cmdsn-out-of-window", false, tCmdSNOutOfWindow},
        {"robustness.abandoned-write", true, tAbandonedWrite},
        {"robustness.bad-header-digest", false, tBadHeaderDigest},
        {"robustness.logout-then-command", false, tLogoutThenCommand},
        {"robustness.nop-ping", false, tNopPing},
        {"robustness.idle-connection-flood", false, tIdleConnectionFlood},
        {"stability.connection-drops", true, tConnectionDrops},
    };

    int pass = 0, fail = 0, skip = 0;
    std::vector<std::string> failures;
    for (const Test& t : tests) {
        if (!opt.only.empty() && std::string(t.name).find(opt.only) == std::string::npos) continue;
        std::string why;
        Outcome o;
        auto t0 = Clock::now();
        if (t.writes && !opt.write) { o = Outcome::Skipped; why = "needs --write"; }
        else o = t.fn(why);
        double secs = std::chrono::duration<double>(Clock::now() - t0).count();
        const char* tag = o == Outcome::Pass ? "PASS" : o == Outcome::Fail ? "FAIL" : "skip";
        std::printf("%s  %-44s %5.1fs  %s\n", tag, t.name, secs, why.c_str());
        std::fflush(stdout);
        if (o == Outcome::Pass) pass++;
        else if (o == Outcome::Fail) { fail++; failures.push_back(std::string(t.name) + ": " + why); }
        else skip++;
    }
    std::printf("\n%d passed, %d failed, %d skipped\n", pass, fail, skip);
    for (auto& f : failures) std::printf("  FAIL %s\n", f.c_str());
    return fail ? 1 : 0;
}
