// scsi-conformance: SCSI command conformance tests for the initiator's iSCSI core.
//
// Logs in to one target LUN with the same IscsiInitiator / IscsiSession code
// the app uses and runs a catalogue of SPC and SBC commands against it. Each
// test checks what the initiator is responsible for: the command reaches the
// target, status and sense data come back intact, residual counts are right,
// data arrives complete and in the right place (no write past the buffer),
// nothing hangs, and the session survives every error.
//
// A command the target does not implement (CHECK CONDITION, ILLEGAL REQUEST,
// INVALID COMMAND OPERATION CODE) is reported as "unsupported", not as a
// failure: that is the target's choice.
//
// The tests that write need --write, and they overwrite part of the LUN.

#include "iscsi_initiator.h"
#include "iscsi_session.h"
#include "iscsi_logger.h"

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
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

// ---------------------------------------------------------------- options

struct Options {
    std::string host;
    uint16_t port = 3260;
    std::string target;
    std::string initiator = "iqn.2026-11.com.cetuslab:conformance";
    uint64_t lun = 0;
    bool write = false;
    std::string only;
    int verbose = 0;
    // Login proposals; 0 / -1 = the session's default.
    uint32_t mrdsl = 0, firstBurst = 0, maxBurst = 0;
    int initialR2T = -1, immediateData = -1, digest = -1;
    // CHAP: target authenticates us; mutual: we authenticate the target too.
    std::string chapUser, chapSecret, mutualUser, mutualSecret;
};

void usage() {
    std::fprintf(stderr,
        "usage: scsi-conformance --portal HOST[:PORT] --target IQN [options]\n"
        "  --lun N                 LUN to test (default 0)\n"
        "  --write                 run the tests that write (destroys data on the LUN)\n"
        "  --only SUBSTRING        run only tests whose name contains SUBSTRING\n"
        "  --initiator IQN         initiator name\n"
        "  --mrdsl N               MaxRecvDataSegmentLength to propose\n"
        "  --first-burst N         FirstBurstLength to propose\n"
        "  --max-burst N           MaxBurstLength to propose\n"
        "  --initial-r2t yes|no    InitialR2T to propose\n"
        "  --immediate-data yes|no ImmediateData to propose\n"
        "  --digest none|crc32c    header and data digests to propose\n"
        "  --chap USER:SECRET      authenticate to the target with CHAP\n"
        "  --mutual USER:SECRET    also require the target to authenticate (mutual CHAP)\n"
        "  -v                      print every command's result\n");
}

bool parseArgs(int argc, char** argv, Options& o) {
    auto yesno = [](const char* v) { return std::strcmp(v, "yes") == 0 ? 1 : 0; };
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
        else if (a == "--initiator") o.initiator = next();
        else if (a == "--mrdsl") o.mrdsl = (uint32_t)std::strtoul(next(), nullptr, 0);
        else if (a == "--first-burst") o.firstBurst = (uint32_t)std::strtoul(next(), nullptr, 0);
        else if (a == "--max-burst") o.maxBurst = (uint32_t)std::strtoul(next(), nullptr, 0);
        else if (a == "--initial-r2t") o.initialR2T = yesno(next());
        else if (a == "--immediate-data") o.immediateData = yesno(next());
        else if (a == "--digest") o.digest = std::strcmp(next(), "crc32c") == 0 ? 1 : 0;
        else if (a == "--chap" || a == "--mutual") {
            std::string v = next();
            auto colon = v.find(':');
            if (colon == std::string::npos) { std::fprintf(stderr, "%s needs USER:SECRET\n", a.c_str()); std::exit(2); }
            (a == "--chap" ? o.chapUser : o.mutualUser) = v.substr(0, colon);
            (a == "--chap" ? o.chapSecret : o.mutualSecret) = v.substr(colon + 1);
        }
        else if (a == "-v") o.verbose++;
        else if (a == "-h" || a == "--help") { usage(); std::exit(0); }
        else { usage(); return false; }
    }
    if (o.host.empty() || o.target.empty()) { usage(); return false; }
    return true;
}

// ---------------------------------------------------------------- commands

enum class Dir { None, In, Out };

struct Sense {
    bool valid = false;
    uint8_t key = 0, asc = 0, ascq = 0;
};

struct Result {
    bool completed = false;     // callback arrived before the timeout
    ScsiTaskResult r;
    std::vector<uint8_t> data;  // Data-In (EDTL bytes; only readBytesReceived are meaningful)
    bool overrun = false;       // bytes were written past EDTL into the guard area
    Sense sense;
};

Sense parseSense(const ByteArray& raw) {
    Sense s;
    const uint8_t* b = raw.data();
    size_t n = raw.size();
    // Accept the sense buffer with or without the iSCSI 2-byte SenseLength prefix.
    if (n >= 2 && ((b[0] & 0x7F) < 0x70 || (b[0] & 0x7F) > 0x73)) { b += 2; n -= 2; }
    if (n < 1) return s;
    uint8_t code = b[0] & 0x7F;
    if ((code == 0x70 || code == 0x71) && n >= 14) {
        s.valid = true; s.key = b[2] & 0x0F; s.asc = b[12]; s.ascq = b[13];
    } else if ((code == 0x72 || code == 0x73) && n >= 4) {
        s.valid = true; s.key = b[1] & 0x0F; s.asc = b[2]; s.ascq = b[3];
    }
    return s;
}

class Lun {
public:
    Lun(IscsiSession* s, uint64_t lun, int verbose) : m_session(s), m_lun(lun), m_verbose(verbose) {}

    // Runs one command and waits for it.  For Dir::In a buffer of edtl bytes
    // plus a guard area is handed to the session; the guard must stay intact.
    Result run(const std::vector<uint8_t>& cdb, Dir dir, uint32_t edtl,
               const uint8_t* out = nullptr, uint32_t outLen = 0, int timeoutMs = 30000) {
        constexpr uint32_t kGuard = 4096;
        auto res = std::make_shared<Result>();
        auto buf = std::make_shared<std::vector<uint8_t>>(edtl + kGuard, 0xA5);
        auto done = std::make_shared<std::promise<void>>();
        auto fut = done->get_future();
        auto fired = std::make_shared<std::atomic<bool>>(false);
        m_session->executeScsiCommand(
            ByteArray(cdb.begin(), cdb.end()),
            dir == Dir::Out ? out : nullptr, dir == Dir::Out ? outLen : 0,
            edtl, dir == Dir::In, dir == Dir::Out, m_lun,
            [res, done, fired](ScsiTaskResult r) {
                if (fired->exchange(true)) return;
                res->r = std::move(r);
                res->completed = true;
                done->set_value();
            },
            dir == Dir::In ? buf->data() : nullptr, dir == Dir::In ? edtl : 0, timeoutMs);
        if (fut.wait_for(std::chrono::milliseconds(timeoutMs + 5000)) != std::future_status::ready) {
            res->completed = false;
        }
        if (dir == Dir::In) {
            res->data.assign(buf->begin(), buf->begin() + edtl);
            for (uint32_t i = edtl; i < edtl + kGuard; i++) if ((*buf)[i] != 0xA5) { res->overrun = true; break; }
        }
        res->sense = parseSense(res->r.senseData);
        if (m_verbose) {
            std::printf("      cdb %02x: done=%d status=0x%02x resp=%u read=%u resid=%u%s%s sense=%x/%02x/%02x %s\n",
                cdb[0], res->completed, res->r.status, res->r.response, res->r.readBytesReceived,
                res->r.residualCount, res->r.underflow ? " U" : "", res->r.overflow ? " O" : "",
                res->sense.key, res->sense.asc, res->sense.ascq, res->r.errorMessage.c_str());
        }
        return *res;
    }

    // Starts a command without waiting; wait() collects it.
    struct Pending {
        std::shared_ptr<Result> res;
        std::shared_ptr<std::vector<uint8_t>> buf;
        std::future<void> fut;
        uint32_t edtl = 0;
        uint32_t tag = 0;                       // initiator task tag
        std::shared_ptr<std::atomic<int>> completions;
    };
    Pending start(const std::vector<uint8_t>& cdb, Dir dir, uint32_t edtl,
                  const uint8_t* out = nullptr, uint32_t outLen = 0, int timeoutMs = 60000) {
        Pending p;
        p.res = std::make_shared<Result>();
        p.buf = std::make_shared<std::vector<uint8_t>>(edtl, 0);
        p.edtl = edtl;
        auto done = std::make_shared<std::promise<void>>();
        p.fut = done->get_future();
        auto res = p.res;
        p.completions = std::make_shared<std::atomic<int>>(0);
        auto completions = p.completions;
        p.tag = m_session->executeScsiCommand(
            ByteArray(cdb.begin(), cdb.end()),
            dir == Dir::Out ? out : nullptr, dir == Dir::Out ? outLen : 0,
            edtl, dir == Dir::In, dir == Dir::Out, m_lun,
            [res, done, completions](ScsiTaskResult r) {
                if (completions->fetch_add(1) != 0) return;   // counted; a second completion is a bug
                res->r = std::move(r); res->completed = true; done->set_value();
            },
            dir == Dir::In ? p.buf->data() : nullptr, dir == Dir::In ? edtl : 0, timeoutMs);
        return p;
    }
    Result wait(Pending& p) {
        if (p.fut.wait_for(std::chrono::seconds(70)) != std::future_status::ready) return Result{};
        p.res->data = *p.buf;
        p.res->sense = parseSense(p.res->r.senseData);
        return *p.res;
    }

    // Sends a task management function and waits for its response code.
    int taskMgmt(uint8_t function, uint32_t refTag = 0, int timeoutMs = 15000) {
        auto done = std::make_shared<std::promise<int>>();
        auto fut = done->get_future();
        auto fired = std::make_shared<std::atomic<bool>>(false);
        m_session->requestTaskManagement(function, m_lun, refTag, [done, fired](uint8_t resp) {
            if (!fired->exchange(true)) done->set_value(resp);
        }, timeoutMs);
        if (fut.wait_for(std::chrono::milliseconds(timeoutMs + 5000)) != std::future_status::ready) return -1;
        return fut.get();
    }

    IscsiSession* session() const { return m_session; }
    uint64_t lun() const { return m_lun; }

private:
    IscsiSession* m_session;
    uint64_t m_lun;
    int m_verbose;
};

// ---------------------------------------------------------------- CDB builders

void put16(std::vector<uint8_t>& c, size_t at, uint32_t v) { c[at] = (uint8_t)(v >> 8); c[at + 1] = (uint8_t)v; }
void put32(std::vector<uint8_t>& c, size_t at, uint32_t v) { for (int i = 0; i < 4; i++) c[at + i] = (uint8_t)(v >> (24 - 8 * i)); }
void put64(std::vector<uint8_t>& c, size_t at, uint64_t v) { for (int i = 0; i < 8; i++) c[at + i] = (uint8_t)(v >> (56 - 8 * i)); }
uint32_t get32(const std::vector<uint8_t>& d, size_t at) { return (uint32_t)d[at] << 24 | (uint32_t)d[at + 1] << 16 | (uint32_t)d[at + 2] << 8 | d[at + 3]; }
uint64_t get64(const std::vector<uint8_t>& d, size_t at) { return (uint64_t)get32(d, at) << 32 | get32(d, at + 4); }
uint16_t get16(const std::vector<uint8_t>& d, size_t at) { return (uint16_t)(d[at] << 8 | d[at + 1]); }

std::vector<uint8_t> inquiry(uint16_t alloc, bool evpd = false, uint8_t page = 0) {
    std::vector<uint8_t> c(6, 0); c[0] = 0x12; c[1] = evpd ? 1 : 0; c[2] = page; put16(c, 3, alloc); return c;
}
std::vector<uint8_t> rw10(uint8_t op, uint32_t lba, uint16_t blocks) {
    std::vector<uint8_t> c(10, 0); c[0] = op; put32(c, 2, lba); put16(c, 7, blocks); return c;
}
std::vector<uint8_t> rw16(uint8_t op, uint64_t lba, uint32_t blocks) {
    std::vector<uint8_t> c(16, 0); c[0] = op; put64(c, 2, lba); put32(c, 10, blocks); return c;
}
std::vector<uint8_t> rw12(uint8_t op, uint32_t lba, uint32_t blocks) {
    std::vector<uint8_t> c(12, 0); c[0] = op; put32(c, 2, lba); put32(c, 6, blocks); return c;
}
std::vector<uint8_t> rw6(uint8_t op, uint32_t lba, uint8_t blocks) {
    std::vector<uint8_t> c(6, 0); c[0] = op; c[1] = (uint8_t)((lba >> 16) & 0x1F); c[2] = (uint8_t)(lba >> 8); c[3] = (uint8_t)lba; c[4] = blocks; return c;
}

// ---------------------------------------------------------------- test framework

enum class Outcome { Pass, Fail, Unsupported, Skipped };

struct Report {
    int pass = 0, fail = 0, unsupported = 0, skipped = 0;
    std::vector<std::string> failures;
};

struct Ctx {
    Lun* lun = nullptr;
    const Options* opt = nullptr;
    uint32_t blockSize = 0;
    uint64_t blocks = 0;        // number of LBAs
    uint64_t scratch = 0;       // first LBA of the area the write tests may use
    uint64_t scratchBlocks = 0;
    uint32_t maxXfer = 0;       // bytes, from the Block Limits VPD page (0 = unknown)
    std::string why;            // failure detail
    std::mt19937 rng{12345};
};

bool isUnsupported(const Result& r) {
    return r.completed && r.r.status == 0x02 && r.sense.valid && r.sense.key == 0x05 &&
           (r.sense.asc == 0x20 || (r.sense.asc == 0x24 && r.sense.ascq == 0x00));
}
bool good(const Result& r) { return r.completed && r.r.response == 0 && r.r.status == 0x00 && !r.overrun; }

std::string describe(const Result& r) {
    char b[200];
    if (!r.completed) return "no completion (timed out or lost)";
    std::snprintf(b, sizeof b, "status 0x%02x response %u sense %x/%02x/%02x read %u resid %u%s%s%s%s",
        r.r.status, r.r.response, r.sense.key, r.sense.asc, r.sense.ascq, r.r.readBytesReceived,
        r.r.residualCount, r.r.underflow ? " underflow" : "", r.r.overflow ? " overflow" : "",
        r.overrun ? " BUFFER-OVERRUN" : "", r.r.errorMessage.empty() ? "" : (" (" + r.r.errorMessage + ")").c_str());
    return b;
}

#define REQUIRE(cond, msg) do { if (!(cond)) { ctx.why = (msg); return Outcome::Fail; } } while (0)
// Both evaluate their argument once (it may be a command that runs).
#define REQUIRE_GOOD(res) do { const Result rg_ = (res); if (isUnsupported(rg_)) return Outcome::Unsupported; \
    if (!good(rg_)) { ctx.why = describe(rg_); return Outcome::Fail; } } while (0)
#define REQUIRE_CHECK(res, k, a) do { const Result rc_ = (res); \
    if (!rc_.completed || rc_.r.status != 0x02 || !rc_.sense.valid || rc_.sense.key != (k) || rc_.sense.asc != (a)) { \
        char m_[64]; std::snprintf(m_, sizeof m_, "expected CHECK CONDITION %x/%02x; got ", (k), (a)); \
        ctx.why = m_ + describe(rc_); return Outcome::Fail; } } while (0)

// Deterministic block contents: every block names its LBA and the run.
void fillBlocks(std::vector<uint8_t>& buf, uint64_t lba, uint32_t bs, uint32_t seed) {
    for (size_t off = 0; off < buf.size(); off += bs) {
        uint64_t l = lba + off / bs;
        uint64_t x = l * 0x9E3779B97F4A7C15ULL ^ ((uint64_t)seed << 32);
        for (uint32_t i = 0; i < bs && off + i < buf.size(); i += 8) {
            x ^= x << 13; x ^= x >> 7; x ^= x << 17;
            uint64_t v = x;
            for (int k = 0; k < 8 && off + i + k < buf.size(); k++) buf[off + i + k] = (uint8_t)(v >> (8 * k));
        }
        std::memcpy(&buf[off], &l, std::min<size_t>(8, buf.size() - off));
    }
}

// ---------------------------------------------------------------- tests: SPC

Outcome tTestUnitReady(Ctx& ctx) {
    // A first TUR may report a pending UNIT ATTENTION; the next must be GOOD.
    for (int i = 0; i < 4; i++) {
        Result r = ctx.lun->run({0x00, 0, 0, 0, 0, 0}, Dir::None, 0);
        if (good(r)) return Outcome::Pass;
        REQUIRE(r.completed && r.r.status == 0x02 && r.sense.valid && r.sense.key == 0x06,
                "TEST UNIT READY: " + describe(r));
    }
    ctx.why = "UNIT ATTENTION never cleared";
    return Outcome::Fail;
}

Outcome tInquiryStandard(Ctx& ctx) {
    Result r = ctx.lun->run(inquiry(255), Dir::In, 255);
    REQUIRE_GOOD(r);
    uint32_t n = r.r.readBytesReceived;
    REQUIRE(n >= 36, "standard INQUIRY returned " + std::to_string(n) + " bytes, need at least 36");
    REQUIRE(n == std::min<uint32_t>(255, r.data[4] + 5u), "received length does not match ADDITIONAL LENGTH");
    if (n < 255) {
        REQUIRE(r.r.underflow && r.r.residualCount == 255 - n,
                "short Data-In must be reported as residual underflow of " + std::to_string(255 - n) + "; got " + describe(r));
    }
    return Outcome::Pass;
}

Outcome tInquiryShortAlloc(Ctx& ctx) {
    // ALLOCATION LENGTH smaller than the data: the target truncates; the
    // initiator must deliver exactly that many bytes and nothing beyond.
    Result r = ctx.lun->run(inquiry(5), Dir::In, 5);
    REQUIRE_GOOD(r);
    REQUIRE(r.r.readBytesReceived == 5, "expected 5 bytes; got " + std::to_string(r.r.readBytesReceived));
    REQUIRE(!r.overrun, "data written past the 5-byte buffer");
    return Outcome::Pass;
}

Outcome tInquiryOddLengths(Ctx& ctx) {
    // Data-In segments of every length modulo 4 (padding and digest paths).
    for (uint16_t n = 1; n <= 9; n++) {
        Result r = ctx.lun->run(inquiry(n), Dir::In, n);
        REQUIRE(good(r), "INQUIRY allocation " + std::to_string(n) + ": " + describe(r));
        REQUIRE(r.r.readBytesReceived == n, "INQUIRY allocation " + std::to_string(n) + " returned " + std::to_string(r.r.readBytesReceived) + " bytes");
    }
    return Outcome::Pass;
}

Outcome tInquiryVpdList(Ctx& ctx) {
    Result r = ctx.lun->run(inquiry(255, true, 0x00), Dir::In, 255);
    REQUIRE_GOOD(r);
    REQUIRE(r.r.readBytesReceived >= 4 && r.data[1] == 0x00, "Supported VPD Pages header wrong");
    return Outcome::Pass;
}

Outcome tInquiryVpdPage(Ctx& ctx, uint8_t page) {
    Result r = ctx.lun->run(inquiry(512, true, page), Dir::In, 512);
    REQUIRE_GOOD(r);
    REQUIRE(r.r.readBytesReceived >= 4 && r.data[1] == page, "VPD page code not echoed");
    uint32_t len = get16(r.data, 2) + 4u;
    REQUIRE(r.r.readBytesReceived == std::min<uint32_t>(512, len), "received length does not match PAGE LENGTH");
    if (page == 0xB0 && r.r.readBytesReceived >= 16) {
        uint32_t maxBlocks = get32(r.data, 8);
        if (maxBlocks && ctx.blockSize) ctx.maxXfer = (uint32_t)std::min<uint64_t>((uint64_t)maxBlocks * ctx.blockSize, 64u << 20);
    }
    return Outcome::Pass;
}

Outcome tInquiryBadPage(Ctx& ctx) {
    Result r = ctx.lun->run(inquiry(255, true, 0xFE), Dir::In, 255);
    REQUIRE_CHECK(r, 0x05, 0x24);
    return Outcome::Pass;
}

Outcome tReportLuns(Ctx& ctx) {
    std::vector<uint8_t> c(12, 0); c[0] = 0xA0; put32(c, 6, 4096);
    Result r = ctx.lun->run(c, Dir::In, 4096);
    REQUIRE_GOOD(r);
    REQUIRE(r.r.readBytesReceived >= 16, "REPORT LUNS returned less than one entry");
    uint32_t listLen = get32(r.data, 0);
    REQUIRE(listLen % 8 == 0 && listLen >= 8, "LUN LIST LENGTH is not a multiple of 8");
    REQUIRE(r.r.readBytesReceived == std::min<uint32_t>(4096, listLen + 8), "received length does not match LUN LIST LENGTH");
    return Outcome::Pass;
}

Outcome tRequestSense(Ctx& ctx) {
    Result r = ctx.lun->run({0x03, 0, 0, 0, 252, 0}, Dir::In, 252);
    REQUIRE_GOOD(r);
    REQUIRE(r.r.readBytesReceived >= 8, "REQUEST SENSE returned " + std::to_string(r.r.readBytesReceived) + " bytes");
    uint8_t code = r.data[0] & 0x7F;
    REQUIRE(code >= 0x70 && code <= 0x73, "REQUEST SENSE data has no valid response code");
    return Outcome::Pass;
}

Outcome tInvalidOpcode(Ctx& ctx) {
    // 0x02 is not assigned for direct-access devices.
    Result r = ctx.lun->run({0x02, 0, 0, 0, 0, 0}, Dir::None, 0);
    REQUIRE_CHECK(r, 0x05, 0x20);
    return Outcome::Pass;
}

Outcome tModeSense(Ctx& ctx, bool ten, uint8_t page, uint16_t alloc) {
    std::vector<uint8_t> c;
    if (ten) { c.assign(10, 0); c[0] = 0x5A; c[2] = page; put16(c, 7, alloc); }
    else { c.assign(6, 0); c[0] = 0x1A; c[2] = page; c[4] = (uint8_t)alloc; }
    Result r = ctx.lun->run(c, Dir::In, alloc);
    REQUIRE_GOOD(r);
    uint32_t hdr = ten ? 8 : 4;
    REQUIRE(r.r.readBytesReceived >= std::min<uint32_t>(alloc, hdr), "MODE SENSE returned less than the header");
    if (alloc >= hdr) {
        uint32_t total = ten ? get16(r.data, 0) + 2u : r.data[0] + 1u;
        REQUIRE(r.r.readBytesReceived == std::min<uint32_t>(alloc, total), "received length does not match MODE DATA LENGTH");
    }
    return Outcome::Pass;
}

Outcome tModeSelectRoundTrip(Ctx& ctx) {
    // Read the caching page and write it back unchanged.
    std::vector<uint8_t> c(10, 0); c[0] = 0x5A; c[1] = 0x08; c[2] = 0x08; put16(c, 7, 255);
    Result r = ctx.lun->run(c, Dir::In, 255);
    if (isUnsupported(r)) return Outcome::Unsupported;
    REQUIRE_GOOD(r);
    uint32_t n = std::min<uint32_t>(r.r.readBytesReceived, get16(r.data, 0) + 2u);
    REQUIRE(n >= 8 + 2, "no caching page returned");
    std::vector<uint8_t> data(r.data.begin(), r.data.begin() + n);
    data[0] = data[1] = 0;            // MODE DATA LENGTH is reserved in MODE SELECT
    data[8] &= 0x7F;                  // PS bit is reserved in MODE SELECT
    std::vector<uint8_t> s(10, 0); s[0] = 0x55; s[1] = 0x10; put16(s, 7, (uint16_t)n);
    Result w = ctx.lun->run(s, Dir::Out, n, data.data(), n);
    REQUIRE_GOOD(w);
    return Outcome::Pass;
}

Outcome tStartStop(Ctx& ctx) {
    Result r = ctx.lun->run({0x1B, 0, 0, 0, 0x01, 0}, Dir::None, 0);   // START
    REQUIRE_GOOD(r);
    return Outcome::Pass;
}

Outcome tPreventAllow(Ctx& ctx) {
    Result p = ctx.lun->run({0x1E, 0, 0, 0, 0x01, 0}, Dir::None, 0);
    REQUIRE_GOOD(p);
    Result a = ctx.lun->run({0x1E, 0, 0, 0, 0x00, 0}, Dir::None, 0);
    REQUIRE_GOOD(a);
    return Outcome::Pass;
}

Outcome tReserveRelease6(Ctx& ctx) {
    Result r = ctx.lun->run({0x16, 0, 0, 0, 0, 0}, Dir::None, 0);
    REQUIRE_GOOD(r);
    Result l = ctx.lun->run({0x17, 0, 0, 0, 0, 0}, Dir::None, 0);
    REQUIRE_GOOD(l);
    return Outcome::Pass;
}

Outcome tPersistentReserve(Ctx& ctx) {
    auto prIn = [&](uint8_t sa) {
        std::vector<uint8_t> c(10, 0); c[0] = 0x5E; c[1] = sa; put16(c, 7, 1024);
        return ctx.lun->run(c, Dir::In, 1024);
    };
    auto prOut = [&](uint8_t sa, uint8_t type, uint64_t key, uint64_t sakey) {
        std::vector<uint8_t> p(24, 0); put64(p, 0, key); put64(p, 8, sakey);
        std::vector<uint8_t> c(10, 0); c[0] = 0x5F; c[1] = sa; c[2] = type; put32(c, 5, 24);
        return ctx.lun->run(c, Dir::Out, 24, p.data(), 24);
    };
    Result k = prIn(0x00);                          // READ KEYS
    REQUIRE_GOOD(k);
    REQUIRE(k.r.readBytesReceived >= 8, "READ KEYS returned less than its header");
    const uint64_t key = 0x5357495343534931ULL;     // "SWISCSI1"
    REQUIRE_GOOD(prOut(0x06, 0, 0, key));           // REGISTER AND IGNORE EXISTING KEY
    Result k2 = prIn(0x00);
    REQUIRE_GOOD(k2);
    bool found = false;
    for (uint32_t off = 8; off + 8 <= std::min<uint32_t>(k2.r.readBytesReceived, get32(k2.data, 4) + 8); off += 8)
        if (get64(k2.data, off) == key) found = true;
    REQUIRE(found, "registered key not listed by READ KEYS");
    REQUIRE_GOOD(prOut(0x01, 0x01, key, 0));        // RESERVE, Write Exclusive
    Result rr = prIn(0x01);                         // READ RESERVATION
    REQUIRE_GOOD(rr);
    REQUIRE(rr.r.readBytesReceived >= 24 && get32(rr.data, 4) >= 16 && get64(rr.data, 8) == key,
            "READ RESERVATION does not show our reservation");
    REQUIRE_GOOD(prOut(0x02, 0x01, key, 0));        // RELEASE
    REQUIRE_GOOD(prOut(0x00, 0, key, 0));           // REGISTER with SA key 0 = unregister
    return Outcome::Pass;
}

// ---------------------------------------------------------------- tests: SBC

Outcome tReadCapacity(Ctx& ctx) {
    Result r10 = ctx.lun->run({0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0}, Dir::In, 8);
    REQUIRE_GOOD(r10);
    REQUIRE(r10.r.readBytesReceived == 8, "READ CAPACITY(10) returned " + std::to_string(r10.r.readBytesReceived) + " bytes");
    uint32_t last10 = get32(r10.data, 0), bs10 = get32(r10.data, 4);
    std::vector<uint8_t> c(16, 0); c[0] = 0x9E; c[1] = 0x10; put32(c, 10, 32);
    Result r16 = ctx.lun->run(c, Dir::In, 32);
    if (good(r16)) {
        REQUIRE(r16.r.readBytesReceived == 32, "READ CAPACITY(16) returned " + std::to_string(r16.r.readBytesReceived) + " bytes");
        ctx.blocks = get64(r16.data, 0) + 1;
        ctx.blockSize = get32(r16.data, 8);
        REQUIRE(ctx.blockSize == bs10, "READ CAPACITY(10) and (16) disagree on the block size");
        REQUIRE(last10 == 0xFFFFFFFFu || last10 + 1ULL == ctx.blocks, "READ CAPACITY(10) and (16) disagree on the capacity");
    } else {
        REQUIRE(isUnsupported(r16), "READ CAPACITY(16): " + describe(r16));
        ctx.blocks = last10 + 1ULL;
        ctx.blockSize = bs10;
    }
    REQUIRE(ctx.blockSize >= 512 && (ctx.blockSize & (ctx.blockSize - 1)) == 0, "odd block size " + std::to_string(ctx.blockSize));
    uint64_t mib = 1048576 / ctx.blockSize;
    REQUIRE(ctx.blocks >= 96 * mib, "LUN smaller than 96 MiB; the write tests need room");
    ctx.scratch = 16 * mib;
    ctx.scratchBlocks = 64 * mib;
    return Outcome::Pass;
}

Outcome tReadLastLba(Ctx& ctx) {
    Result r = ctx.lun->run(rw16(0x88, ctx.blocks - 1, 1), Dir::In, ctx.blockSize);
    REQUIRE_GOOD(r);
    REQUIRE(r.r.readBytesReceived == ctx.blockSize, "short read of the last LBA");
    return Outcome::Pass;
}

Outcome tReadBeyondEnd(Ctx& ctx) {
    Result r = ctx.lun->run(rw16(0x88, ctx.blocks, 1), Dir::In, ctx.blockSize);
    REQUIRE_CHECK(r, 0x05, 0x21);
    Result s = ctx.lun->run(rw16(0x88, ctx.blocks - 1, 2), Dir::In, 2 * ctx.blockSize);
    REQUIRE_CHECK(s, 0x05, 0x21);
    return Outcome::Pass;
}

Outcome tReadZeroLength(Ctx& ctx) {
    // TRANSFER LENGTH 0 in READ(10) means no data.
    Result r = ctx.lun->run(rw10(0x28, (uint32_t)ctx.scratch, 0), Dir::None, 0);
    REQUIRE_GOOD(r);
    return Outcome::Pass;
}

Outcome tUnderflowReported(Ctx& ctx) {
    // EDTL two blocks, command asks for one: residual underflow of one block.
    Result r = ctx.lun->run(rw10(0x28, (uint32_t)ctx.scratch, 1), Dir::In, 2 * ctx.blockSize);
    REQUIRE(r.completed && r.r.response == 0 && r.r.status == 0, "READ: " + describe(r));
    REQUIRE(r.r.readBytesReceived == ctx.blockSize, "expected one block of data; got " + std::to_string(r.r.readBytesReceived));
    REQUIRE(r.r.underflow && r.r.residualCount == ctx.blockSize, "expected residual underflow of one block; got " + describe(r));
    return Outcome::Pass;
}

Outcome tOverflowContained(Ctx& ctx) {
    // EDTL one block, command asks for two: the initiator must not write past
    // its buffer, and must report the overflow or a failure, never success
    // with silently missing data.
    Result r = ctx.lun->run(rw10(0x28, (uint32_t)ctx.scratch, 2), Dir::In, ctx.blockSize);
    REQUIRE(r.completed, "READ with EDTL < transfer length: no completion");
    REQUIRE(!r.overrun, "Data-In written past the end of the buffer");
    REQUIRE(r.r.readBytesReceived <= ctx.blockSize, "more bytes received than EDTL");
    REQUIRE(!r.r.success || r.r.overflow, "overflow not reported: " + describe(r));
    return Outcome::Pass;
}

Outcome tWriteReadVariants(Ctx& ctx) {
    const uint32_t bs = ctx.blockSize;
    struct V { const char* name; uint8_t w, r; int len; };
    const V vs[] = {{"6", 0x0A, 0x08, 6}, {"10", 0x2A, 0x28, 10}, {"12", 0xAA, 0xA8, 12}, {"16", 0x8A, 0x88, 16}};
    uint64_t lba = ctx.scratch;
    for (const V& v : vs) {
        for (uint32_t n : {1u, 8u}) {
            std::vector<uint8_t> out(n * bs);
            fillBlocks(out, lba, bs, 0x100 + v.len);
            auto cdb = [&](uint8_t op) {
                switch (v.len) {
                case 6: return rw6(op, (uint32_t)lba, (uint8_t)n);
                case 10: return rw10(op, (uint32_t)lba, (uint16_t)n);
                case 12: return rw12(op, (uint32_t)lba, n);
                default: return rw16(op, lba, n);
                }
            };
            Result w = ctx.lun->run(cdb(v.w), Dir::Out, n * bs, out.data(), n * bs);
            if (isUnsupported(w) && v.len == 6) { lba += n; continue; }   // READ/WRITE(6) are optional in SBC-3
            REQUIRE(good(w), std::string("WRITE(") + v.name + "): " + describe(w));
            Result r = ctx.lun->run(cdb(v.r), Dir::In, n * bs);
            REQUIRE(good(r), std::string("READ(") + v.name + "): " + describe(r));
            REQUIRE(r.r.readBytesReceived == n * bs, std::string("READ(") + v.name + ") short");
            REQUIRE(std::memcmp(r.data.data(), out.data(), n * bs) == 0, std::string("READ(") + v.name + ") data differs from what was written");
            lba += n;
        }
    }
    return Outcome::Pass;
}

Outcome tRead6Zero(Ctx& ctx) {
    // READ(6) with TRANSFER LENGTH 0 transfers 256 blocks.
    uint32_t n = 256 * ctx.blockSize;
    if (ctx.scratch + 256 > 0x1FFFFF) return Outcome::Skipped;
    Result r = ctx.lun->run(rw6(0x08, (uint32_t)ctx.scratch, 0), Dir::In, n);
    if (isUnsupported(r)) return Outcome::Unsupported;
    REQUIRE_GOOD(r);
    REQUIRE(r.r.readBytesReceived == n, "READ(6) length 0 must transfer 256 blocks; got " + std::to_string(r.r.readBytesReceived) + " bytes");
    return Outcome::Pass;
}

Outcome tTransferSizes(Ctx& ctx) {
    // Write and read back many sizes, including ones that cross the
    // negotiated segment and burst lengths and need several R2Ts.
    const uint32_t bs = ctx.blockSize;
    uint32_t cap = ctx.maxXfer ? ctx.maxXfer : (8u << 20);
    std::vector<uint32_t> sizes;
    for (uint32_t kib : {1u, 2u, 3u, 4u, 7u, 8u, 15u, 16u, 17u, 31u, 32u, 33u, 63u, 64u, 65u, 127u, 128u, 129u,
                         255u, 256u, 257u, 511u, 512u, 513u, 1023u, 1024u, 1025u, 2047u, 2048u, 4096u, 8192u}) {
        uint32_t bytes = std::max(bs, (kib * 1024 / bs) * bs);
        if (bytes <= cap && (sizes.empty() || sizes.back() != bytes)) sizes.push_back(bytes);
    }
    uint64_t lba = ctx.scratch + 1024;
    for (uint32_t bytes : sizes) {
        uint32_t n = bytes / bs;
        if (lba + n > ctx.scratch + ctx.scratchBlocks) lba = ctx.scratch + 1024;
        std::vector<uint8_t> out(bytes);
        fillBlocks(out, lba, bs, bytes);
        Result w = ctx.lun->run(rw16(0x8A, lba, n), Dir::Out, bytes, out.data(), bytes, 60000);
        REQUIRE(good(w), "WRITE " + std::to_string(bytes) + " bytes: " + describe(w));
        Result r = ctx.lun->run(rw16(0x88, lba, n), Dir::In, bytes, nullptr, 0, 60000);
        REQUIRE(good(r), "READ " + std::to_string(bytes) + " bytes: " + describe(r));
        REQUIRE(r.r.readBytesReceived == bytes, "READ " + std::to_string(bytes) + " bytes got " + std::to_string(r.r.readBytesReceived));
        REQUIRE(std::memcmp(r.data.data(), out.data(), bytes) == 0, "data mismatch at " + std::to_string(bytes) + " bytes");
        lba += n;
    }
    return Outcome::Pass;
}

Outcome tWriteZeroLength(Ctx& ctx) {
    Result r = ctx.lun->run(rw10(0x2A, (uint32_t)ctx.scratch, 0), Dir::None, 0);
    REQUIRE_GOOD(r);
    return Outcome::Pass;
}

Outcome tWriteUnderflow(Ctx& ctx) {
    // WRITE of one block with two blocks of data offered: the target takes
    // one block and reports residual underflow; the block must be the first.
    const uint32_t bs = ctx.blockSize;
    uint64_t lba = ctx.scratch + 200;
    std::vector<uint8_t> out(2 * bs);
    fillBlocks(out, lba, bs, 0x777);
    Result w = ctx.lun->run(rw10(0x2A, (uint32_t)lba, 1), Dir::Out, 2 * bs, out.data(), 2 * bs);
    REQUIRE(w.completed && w.r.response == 0 && w.r.status == 0, "WRITE: " + describe(w));
    REQUIRE(w.r.underflow && w.r.residualCount == bs, "expected residual underflow of one block; got " + describe(w));
    Result r = ctx.lun->run(rw10(0x28, (uint32_t)lba, 1), Dir::In, bs);
    REQUIRE(good(r) && std::memcmp(r.data.data(), out.data(), bs) == 0, "block written with residual does not read back");
    return Outcome::Pass;
}

Outcome tWriteBeyondEnd(Ctx& ctx) {
    std::vector<uint8_t> out(ctx.blockSize, 0x5A);
    Result r = ctx.lun->run(rw16(0x8A, ctx.blocks, 1), Dir::Out, ctx.blockSize, out.data(), ctx.blockSize);
    REQUIRE_CHECK(r, 0x05, 0x21);
    return Outcome::Pass;
}

Outcome tVerify(Ctx& ctx) {
    std::vector<uint8_t> c(10, 0); c[0] = 0x2F; put32(c, 2, (uint32_t)ctx.scratch); put16(c, 7, 8);
    Result r = ctx.lun->run(c, Dir::None, 0);
    REQUIRE_GOOD(r);
    return Outcome::Pass;
}

Outcome tVerifyByteCheck(Ctx& ctx) {
    const uint32_t bs = ctx.blockSize;
    uint64_t lba = ctx.scratch + 300;
    std::vector<uint8_t> out(bs);
    fillBlocks(out, lba, bs, 0x88);
    Result w = ctx.lun->run(rw10(0x2A, (uint32_t)lba, 1), Dir::Out, bs, out.data(), bs);
    REQUIRE(good(w), "WRITE: " + describe(w));
    std::vector<uint8_t> c(10, 0); c[0] = 0x2F; c[1] = 0x02; put32(c, 2, (uint32_t)lba); put16(c, 7, 1);
    Result same = ctx.lun->run(c, Dir::Out, bs, out.data(), bs);
    if (isUnsupported(same)) return Outcome::Unsupported;
    REQUIRE_GOOD(same);
    // A target that ignores BYTCHK takes no data: GOOD with the whole
    // transfer as residual.  The initiator reported that correctly.
    if (same.r.underflow && same.r.residualCount == bs) return Outcome::Unsupported;
    out[17] ^= 0xFF;
    Result diff = ctx.lun->run(c, Dir::Out, bs, out.data(), bs);
    REQUIRE_CHECK(diff, 0x0E, 0x1D);
    return Outcome::Pass;
}

Outcome tWriteAndVerify(Ctx& ctx) {
    const uint32_t bs = ctx.blockSize;
    uint64_t lba = ctx.scratch + 400;
    std::vector<uint8_t> out(4 * bs);
    fillBlocks(out, lba, bs, 0x99);
    std::vector<uint8_t> c(10, 0); c[0] = 0x2E; c[1] = 0x02; put32(c, 2, (uint32_t)lba); put16(c, 7, 4);
    Result w = ctx.lun->run(c, Dir::Out, 4 * bs, out.data(), 4 * bs);
    REQUIRE_GOOD(w);
    Result r = ctx.lun->run(rw10(0x28, (uint32_t)lba, 4), Dir::In, 4 * bs);
    REQUIRE(good(r) && std::memcmp(r.data.data(), out.data(), 4 * bs) == 0, "WRITE AND VERIFY data does not read back");
    return Outcome::Pass;
}

Outcome tSyncCache(Ctx& ctx) {
    Result a = ctx.lun->run({0x35, 0, 0, 0, 0, 0, 0, 0, 0, 0}, Dir::None, 0);
    REQUIRE_GOOD(a);
    std::vector<uint8_t> c(16, 0); c[0] = 0x91;
    Result b = ctx.lun->run(c, Dir::None, 0);
    if (isUnsupported(b)) return Outcome::Pass;   // SYNCHRONIZE CACHE(16) is optional
    REQUIRE_GOOD(b);
    return Outcome::Pass;
}

Outcome tWriteSame(Ctx& ctx, bool sixteen) {
    const uint32_t bs = ctx.blockSize;
    uint64_t lba = ctx.scratch + 500;
    const uint32_t n = 16;
    std::vector<uint8_t> blk(bs);
    fillBlocks(blk, 0xABCD, bs, sixteen ? 16 : 10);
    std::vector<uint8_t> c;
    if (sixteen) { c = rw16(0x93, lba, n); } else { c = rw10(0x41, (uint32_t)lba, (uint16_t)n); }
    Result w = ctx.lun->run(c, Dir::Out, bs, blk.data(), bs);
    if (isUnsupported(w)) return Outcome::Unsupported;
    REQUIRE_GOOD(w);
    Result r = ctx.lun->run(rw10(0x28, (uint32_t)lba, n), Dir::In, n * bs);
    REQUIRE(good(r), "READ: " + describe(r));
    for (uint32_t i = 0; i < n; i++)
        REQUIRE(std::memcmp(&r.data[i * bs], blk.data(), bs) == 0, "block " + std::to_string(i) + " not written by WRITE SAME");
    return Outcome::Pass;
}

Outcome tUnmap(Ctx& ctx) {
    std::vector<uint8_t> p(24, 0); put16(p, 0, 22); put16(p, 2, 16);
    put64(p, 8, ctx.scratch + 600); put32(p, 16, 8);
    std::vector<uint8_t> c(10, 0); c[0] = 0x42; put16(c, 7, 24);
    Result r = ctx.lun->run(c, Dir::Out, 24, p.data(), 24);
    if (isUnsupported(r)) return Outcome::Unsupported;
    REQUIRE_GOOD(r);
    return Outcome::Pass;
}

Outcome tCompareAndWrite(Ctx& ctx) {
    const uint32_t bs = ctx.blockSize;
    uint64_t lba = ctx.scratch + 700;
    std::vector<uint8_t> a(bs), b(bs);
    fillBlocks(a, lba, bs, 0xA1); fillBlocks(b, lba, bs, 0xB2);
    Result w = ctx.lun->run(rw10(0x2A, (uint32_t)lba, 1), Dir::Out, bs, a.data(), bs);
    REQUIRE(good(w), "WRITE: " + describe(w));
    std::vector<uint8_t> payload(a); payload.insert(payload.end(), b.begin(), b.end());
    std::vector<uint8_t> c(16, 0); c[0] = 0x89; put64(c, 2, lba); c[13] = 1;
    Result ok = ctx.lun->run(c, Dir::Out, 2 * bs, payload.data(), 2 * bs);
    if (isUnsupported(ok)) return Outcome::Unsupported;
    REQUIRE_GOOD(ok);
    Result r = ctx.lun->run(rw10(0x28, (uint32_t)lba, 1), Dir::In, bs);
    REQUIRE(good(r) && std::memcmp(r.data.data(), b.data(), bs) == 0, "COMPARE AND WRITE did not write");
    Result miss = ctx.lun->run(c, Dir::Out, 2 * bs, payload.data(), 2 * bs);   // compares a, disk holds b
    REQUIRE_CHECK(miss, 0x0E, 0x1D);
    return Outcome::Pass;
}

Outcome tQueueDepth(Ctx& ctx, unsigned depth) {
    // Many commands in flight at once: writes, then reads of the same
    // blocks, all compared.  More than the target's CmdSN window, so some
    // commands wait for MaxCmdSN to advance.
    const uint32_t bs = ctx.blockSize;
    const uint32_t n = std::max(1u, 16384u / bs);
    uint64_t base = ctx.scratch + 4096;
    std::vector<std::vector<uint8_t>> outs(depth);
    std::vector<Lun::Pending> ps;
    for (unsigned i = 0; i < depth; i++) {
        outs[i].resize(n * bs);
        fillBlocks(outs[i], base + i * n, bs, 0xC000 + depth);
        ps.push_back(ctx.lun->start(rw16(0x8A, base + i * n, n), Dir::Out, n * bs, outs[i].data(), n * bs));
    }
    for (unsigned i = 0; i < depth; i++) {
        Result w = ctx.lun->wait(ps[i]);
        REQUIRE(good(w), "concurrent WRITE " + std::to_string(i) + ": " + describe(w));
    }
    ps.clear();
    for (unsigned i = 0; i < depth; i++) ps.push_back(ctx.lun->start(rw16(0x88, base + i * n, n), Dir::In, n * bs));
    for (unsigned i = 0; i < depth; i++) {
        Result r = ctx.lun->wait(ps[i]);
        REQUIRE(good(r), "concurrent READ " + std::to_string(i) + ": " + describe(r));
        REQUIRE(r.r.readBytesReceived == n * bs && std::memcmp(r.data.data(), outs[i].data(), n * bs) == 0,
                "concurrent READ " + std::to_string(i) + " data mismatch");
    }
    return Outcome::Pass;
}

Outcome tMixedConcurrent(Ctx& ctx) {
    // Interleaved reads and writes of random sizes, verified at the end.
    const uint32_t bs = ctx.blockSize;
    uint64_t base = ctx.scratch + 16384;
    const unsigned slots = 64;
    std::vector<std::vector<uint8_t>> outs(slots);
    std::vector<Lun::Pending> ps;
    std::uniform_int_distribution<uint32_t> dist(1, std::max(1u, 262144u / bs));
    const uint32_t slotBlocks = std::max(1u, 262144u / bs);
    for (unsigned i = 0; i < slots; i++) {
        uint32_t n = dist(ctx.rng);
        outs[i].resize(n * bs);
        fillBlocks(outs[i], base + i * slotBlocks, bs, 0xD000 + i);
        ps.push_back(ctx.lun->start(rw16(0x8A, base + i * slotBlocks, n), Dir::Out, n * bs, outs[i].data(), n * bs));
        if (i % 3 == 2) ps.push_back(ctx.lun->start(inquiry(96), Dir::In, 96));
        if (i % 5 == 4) ps.push_back(ctx.lun->start({0x00, 0, 0, 0, 0, 0}, Dir::None, 0));
    }
    for (auto& p : ps) {
        Result r = ctx.lun->wait(p);
        REQUIRE(good(r), "mixed concurrent command: " + describe(r));
    }
    for (unsigned i = 0; i < slots; i++) {
        uint32_t n = (uint32_t)(outs[i].size() / bs);
        Result r = ctx.lun->run(rw16(0x88, base + i * slotBlocks, n), Dir::In, n * bs);
        REQUIRE(good(r) && std::memcmp(r.data.data(), outs[i].data(), n * bs) == 0, "slot " + std::to_string(i) + " data mismatch");
    }
    return Outcome::Pass;
}

Outcome tErrorsDoNotBreakSession(Ctx& ctx) {
    // A burst of failing commands interleaved with good ones.
    for (int i = 0; i < 20; i++) {
        Result bad = ctx.lun->run(rw16(0x88, ctx.blocks + (uint64_t)i, 1), Dir::In, ctx.blockSize);
        REQUIRE_CHECK(bad, 0x05, 0x21);
        Result ok = ctx.lun->run(rw10(0x28, (uint32_t)ctx.scratch, 1), Dir::In, ctx.blockSize);
        REQUIRE(good(ok), "good READ after a failed one: " + describe(ok));
    }
    return Outcome::Pass;
}

Outcome tLunReset(Ctx& ctx) {
    ctx.lun->session()->resetLun(ctx.lun->lun());
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    // After a LOGICAL UNIT RESET the next command may report UNIT ATTENTION
    // (POWER ON, RESET, OR BUS DEVICE RESET OCCURRED); the one after must work.
    for (int i = 0; i < 4; i++) {
        Result r = ctx.lun->run({0x00, 0, 0, 0, 0, 0}, Dir::None, 0);
        if (good(r)) return Outcome::Pass;
        REQUIRE(r.completed && r.r.status == 0x02 && r.sense.valid && r.sense.key == 0x06,
                "TEST UNIT READY after LUN RESET: " + describe(r));
    }
    ctx.why = "UNIT ATTENTION after LUN RESET never cleared";
    return Outcome::Fail;
}


// ---------------------------------------------------------------- tests: task management

// After a reset the next command may report UNIT ATTENTION; the one after must work.
Outcome expectUsableAfterReset(Ctx& ctx, const char* what) {
    for (int i = 0; i < 4; i++) {
        Result r = ctx.lun->run({0x00, 0, 0, 0, 0, 0}, Dir::None, 0);
        if (good(r)) {
            Result rd = ctx.lun->run(rw10(0x28, (uint32_t)ctx.scratch, 8), Dir::In, 8 * ctx.blockSize);
            REQUIRE(good(rd), std::string("READ after ") + what + ": " + describe(rd));
            return Outcome::Pass;
        }
        REQUIRE(r.completed && r.r.status == 0x02 && r.sense.valid && r.sense.key == 0x06,
                std::string("TEST UNIT READY after ") + what + ": " + describe(r));
    }
    ctx.why = std::string("UNIT ATTENTION after ") + what + " never cleared";
    return Outcome::Fail;
}

// Every started command must complete exactly once, as GOOD or TASK ABORTED.
Outcome collectAfterTaskMgmt(Ctx& ctx, std::vector<Lun::Pending>& ps, int& aborted) {
    aborted = 0;
    for (size_t i = 0; i < ps.size(); i++) {
        Result r = ctx.lun->wait(ps[i]);
        REQUIRE(r.completed, "command " + std::to_string(i) + " never completed");
        REQUIRE(ps[i].completions->load() == 1, "command " + std::to_string(i) + " completed "
                + std::to_string(ps[i].completions->load()) + " times");
        if (r.r.status == 0x40) { aborted++; continue; }
        REQUIRE(good(r), "command " + std::to_string(i) + ": " + describe(r));
    }
    return Outcome::Pass;
}

std::vector<Lun::Pending> startLoad(Ctx& ctx, unsigned n, bool write, std::vector<std::vector<uint8_t>>& bufs, int timeoutMs = 60000) {
    const uint32_t bs = ctx.blockSize;
    const uint32_t bytes = std::min<uint32_t>(ctx.maxXfer ? ctx.maxXfer : (4u << 20), 4u << 20);
    const uint32_t nb = bytes / bs;
    std::vector<Lun::Pending> ps;
    bufs.assign(n, {});
    for (unsigned i = 0; i < n; i++) {
        uint64_t lba = ctx.scratch + 2048 + (uint64_t)(i % 12) * nb;
        if (write) {
            bufs[i].resize(bytes);
            fillBlocks(bufs[i], lba, bs, 0xE000 + i);
            ps.push_back(ctx.lun->start(rw16(0x8A, lba, nb), Dir::Out, bytes, bufs[i].data(), bytes, timeoutMs));
        } else {
            ps.push_back(ctx.lun->start(rw16(0x88, lba, nb), Dir::In, bytes, nullptr, 0, timeoutMs));
        }
    }
    return ps;
}

Outcome tAbortTask(Ctx& ctx) {
    std::vector<std::vector<uint8_t>> bufs;
    auto ps = startLoad(ctx, 48, false, bufs);
    // Abort the last few commands while the earlier ones keep the target busy.
    int responses[4];
    for (int k = 0; k < 4; k++) {
        responses[k] = ctx.lun->taskMgmt(TaskManagementFunction::AbortTask, ps[ps.size() - 1 - k].tag);
        REQUIRE(responses[k] == 0 || responses[k] == 1,
                "ABORT TASK response " + std::to_string(responses[k]) + " (expected FUNCTION COMPLETE or TASK DOES NOT EXIST)");
    }
    int aborted = 0;
    Outcome o = collectAfterTaskMgmt(ctx, ps, aborted);
    if (o != Outcome::Pass) return o;
    // FUNCTION COMPLETE does not mean the command was stopped: RFC 7143
    // has the target answer it for a task that already finished, whose
    // SCSI response then arrives first.  Either way each command must
    // complete once, with its data or with TASK ABORTED.
    for (int k = 0; k < 4; k++) {
        const Result& r = *ps[ps.size() - 1 - k].res;
        REQUIRE(r.r.status == 0x40 || (good(r) && r.r.readBytesReceived == ps[ps.size() - 1 - k].edtl),
                "aborted command: " + describe(r));
    }
    ctx.why = std::to_string(aborted) + " of 4 stopped before completing";
    return Outcome::Pass;
}

Outcome tAbortCompletedTask(Ctx& ctx) {
    // A task that already completed: answered locally, nothing sent.
    Lun::Pending p = ctx.lun->start({0x00, 0, 0, 0, 0, 0}, Dir::None, 0);
    Result r = ctx.lun->wait(p);
    REQUIRE(good(r), "TEST UNIT READY: " + describe(r));
    int resp = ctx.lun->taskMgmt(TaskManagementFunction::AbortTask, p.tag);
    REQUIRE(resp == 1, "ABORT TASK of a completed task: response " + std::to_string(resp) + ", expected TASK DOES NOT EXIST");
    return Outcome::Pass;
}

Outcome tLunResetUnderLoad(Ctx& ctx) {
    // Reads: some targets (istgt) keep requesting Data-Out for writes the
    // reset aborted, which no initiator can satisfy safely.
    std::vector<std::vector<uint8_t>> bufs;
    auto ps = startLoad(ctx, 64, false, bufs);
    int resp = ctx.lun->taskMgmt(TaskManagementFunction::LogicalUnitReset);
    REQUIRE(resp == 0, "LOGICAL UNIT RESET response " + std::to_string(resp));
    int aborted = 0;
    Outcome o = collectAfterTaskMgmt(ctx, ps, aborted);
    if (o != Outcome::Pass) return o;
    o = expectUsableAfterReset(ctx, "LUN RESET");
    if (o == Outcome::Pass) ctx.why = std::to_string(aborted) + " of 64 reads aborted";
    return o;
}

Outcome tTaskSetFunction(Ctx& ctx, uint8_t function, const char* name) {
    std::vector<std::vector<uint8_t>> bufs;
    auto ps = startLoad(ctx, 32, false, bufs);
    int resp = ctx.lun->taskMgmt(function);
    REQUIRE(resp >= 0 && resp != IscsiSession::kTaskMgmtNoResponse, std::string(name) + ": no response");
    int aborted = 0;
    Outcome o = collectAfterTaskMgmt(ctx, ps, aborted);
    if (o != Outcome::Pass) return o;
    if (resp == 5 || resp == 255) return Outcome::Unsupported;   // FUNCTION NOT SUPPORTED / REJECTED
    REQUIRE(resp == 0, std::string(name) + " response " + std::to_string(resp));
    o = expectUsableAfterReset(ctx, name);
    if (o == Outcome::Pass) ctx.why = std::to_string(aborted) + " of 32 reads aborted";
    return o;
}

Outcome tTimeoutAborts(Ctx& ctx) {
    // Commands that time out locally are aborted at the target first; each
    // still completes exactly once (GOOD, or timed out) and nothing hangs.
    // 512 x 4 MiB keeps the target busy for well over one 200 ms sweep.
    std::vector<std::vector<uint8_t>> bufs;
    auto ps = startLoad(ctx, 512, false, bufs, 1);
    int timedOut = 0;
    for (size_t i = 0; i < ps.size(); i++) {
        Result r = ctx.lun->wait(ps[i]);
        REQUIRE(r.completed, "command " + std::to_string(i) + " never completed");
        REQUIRE(ps[i].completions->load() == 1, "command " + std::to_string(i) + " completed more than once");
        if (good(r)) continue;
        REQUIRE(r.r.response != 0 || r.r.status == 0x40, "unexpected result: " + describe(r));
        timedOut++;
    }
    Outcome o = expectUsableAfterReset(ctx, "timed-out commands");
    if (o == Outcome::Pass) ctx.why = std::to_string(timedOut) + " of 512 timed out";
    return o;
}

Outcome tTargetWarmReset(Ctx& ctx) {
    std::vector<std::vector<uint8_t>> bufs;
    auto ps = startLoad(ctx, 16, false, bufs);
    int resp = ctx.lun->taskMgmt(TaskManagementFunction::TargetWarmReset);
    int aborted = 0;
    Outcome o = collectAfterTaskMgmt(ctx, ps, aborted);
    if (o != Outcome::Pass) return o;
    if (resp == 5 || resp == 255) return Outcome::Unsupported;
    REQUIRE(resp == 0, "TARGET WARM RESET response " + std::to_string(resp));
    return expectUsableAfterReset(ctx, "TARGET WARM RESET");
}

// ---------------------------------------------------------------- runner

struct Test {
    const char* name;
    bool writes;
    std::function<Outcome(Ctx&)> fn;
};

} // namespace

int main(int argc, char** argv) {
    Options opt;
    if (!parseArgs(argc, argv, opt)) return 2;
    IscsiLogger::instance()->setMinLevel(opt.verbose > 1 ? LogInfo : LogError);

    IscsiInitiator initiator;
    initiator.setInitiatorName(opt.initiator);
    std::mutex m;
    std::condition_variable cv;
    SessionState state = SessionState::Free;
    initiator.setSessionStateChangedCallback([&](IscsiSession*, SessionState s) {
        std::lock_guard<std::mutex> lock(m);
        state = s;
        cv.notify_all();
    });

    IscsiTargetInfo info;
    info.targetName = opt.target;
    info.portalAddress = opt.host;
    info.portalPort = opt.port;
    AuthCredentials creds;
    if (!opt.chapUser.empty()) {
        creds.chapEnabled = true;
        creds.chapUsername = opt.chapUser;
        creds.chapSecret = opt.chapSecret;
        if (!opt.mutualUser.empty()) {
            creds.mutualChapEnabled = true;
            creds.mutualChapUsername = opt.mutualUser;
            creds.mutualChapSecret = opt.mutualSecret;
        }
    }
    IscsiSession* session = initiator.createSession(info, creds);
    if (!session) { std::fprintf(stderr, "could not create a session\n"); return 2; }
    if (opt.mrdsl) session->setMaxRecvDataSegmentLength(opt.mrdsl);
    if (opt.firstBurst) session->setFirstBurstLength(opt.firstBurst);
    if (opt.maxBurst) session->setMaxBurstLength(opt.maxBurst);
    if (opt.initialR2T >= 0) session->setInitialR2T(opt.initialR2T != 0);
    if (opt.immediateData >= 0) session->setImmediateData(opt.immediateData != 0);
    if (opt.digest >= 0) { session->setHeaderDigest(opt.digest != 0); session->setDataDigest(opt.digest != 0); }
    initiator.loginSession(session);
    {
        std::unique_lock<std::mutex> lock(m);
        cv.wait_for(lock, std::chrono::seconds(20), [&] {
            return state == SessionState::LoggedIn || state == SessionState::Failed || state == SessionState::LoggedOut;
        });
        if (state != SessionState::LoggedIn) {
            std::fprintf(stderr, "login to %s at %s:%u failed (state %d)\n", opt.target.c_str(), opt.host.c_str(), opt.port, (int)state);
            return 2;
        }
    }
    std::printf("logged in to %s at %s:%u, LUN %llu%s\n", opt.target.c_str(), opt.host.c_str(), opt.port,
                (unsigned long long)opt.lun, opt.chapUser.empty() ? "" : opt.mutualUser.empty() ? " (CHAP)" : " (mutual CHAP)");

    Lun lun(session, opt.lun, opt.verbose);
    Ctx ctx;
    ctx.lun = &lun;
    ctx.opt = &opt;

    const std::vector<Test> tests = {
        {"spc.test-unit-ready", false, tTestUnitReady},
        {"sbc.read-capacity", false, tReadCapacity},
        {"spc.inquiry.standard", false, tInquiryStandard},
        {"spc.inquiry.short-allocation", false, tInquiryShortAlloc},
        {"spc.inquiry.odd-lengths", false, tInquiryOddLengths},
        {"spc.inquiry.vpd-supported-pages", false, tInquiryVpdList},
        {"spc.inquiry.vpd-80-unit-serial", false, [](Ctx& c) { return tInquiryVpdPage(c, 0x80); }},
        {"spc.inquiry.vpd-83-device-id", false, [](Ctx& c) { return tInquiryVpdPage(c, 0x83); }},
        {"sbc.inquiry.vpd-b0-block-limits", false, [](Ctx& c) { return tInquiryVpdPage(c, 0xB0); }},
        {"sbc.inquiry.vpd-b1-characteristics", false, [](Ctx& c) { return tInquiryVpdPage(c, 0xB1); }},
        {"sbc.inquiry.vpd-b2-provisioning", false, [](Ctx& c) { return tInquiryVpdPage(c, 0xB2); }},
        {"spc.inquiry.bad-vpd-page", false, tInquiryBadPage},
        {"spc.report-luns", false, tReportLuns},
        {"spc.request-sense", false, tRequestSense},
        {"spc.invalid-opcode", false, tInvalidOpcode},
        {"spc.mode-sense6.all-pages", false, [](Ctx& c) { return tModeSense(c, false, 0x3F, 255); }},
        {"spc.mode-sense10.all-pages", false, [](Ctx& c) { return tModeSense(c, true, 0x3F, 1024); }},
        {"spc.mode-sense6.short-allocation", false, [](Ctx& c) { return tModeSense(c, false, 0x3F, 4); }},
        {"spc.mode-sense10.caching-page", false, [](Ctx& c) { return tModeSense(c, true, 0x08, 255); }},
        {"spc.mode-sense10.control-page", false, [](Ctx& c) { return tModeSense(c, true, 0x0A, 255); }},
        {"sbc.start-stop-unit", false, tStartStop},
        {"spc.prevent-allow-removal", false, tPreventAllow},
        {"sbc.read.last-lba", false, tReadLastLba},
        {"sbc.read.beyond-end", false, tReadBeyondEnd},
        {"sbc.read.zero-length", false, tReadZeroLength},
        {"sbc.read6.length-zero-is-256", false, tRead6Zero},
        {"iscsi.residual.underflow", false, tUnderflowReported},
        {"iscsi.residual.overflow-contained", false, tOverflowContained},
        {"sbc.verify", false, tVerify},
        {"sbc.synchronize-cache", false, tSyncCache},
        {"spc.reserve-release6", false, tReserveRelease6},
        {"spc.persistent-reserve", false, tPersistentReserve},
        {"sbc.write-read.6-10-12-16", true, tWriteReadVariants},
        {"sbc.write-read.transfer-sizes", true, tTransferSizes},
        {"sbc.write.zero-length", true, tWriteZeroLength},
        {"iscsi.residual.write-underflow", true, tWriteUnderflow},
        {"sbc.write.beyond-end", true, tWriteBeyondEnd},
        {"sbc.verify.byte-check", true, tVerifyByteCheck},
        {"sbc.write-and-verify", true, tWriteAndVerify},
        {"sbc.write-same10", true, [](Ctx& c) { return tWriteSame(c, false); }},
        {"sbc.write-same16", true, [](Ctx& c) { return tWriteSame(c, true); }},
        {"sbc.unmap", true, tUnmap},
        {"sbc.compare-and-write", true, tCompareAndWrite},
        {"iscsi.queue.depth-32", true, [](Ctx& c) { return tQueueDepth(c, 32); }},
        {"iscsi.queue.depth-256", true, [](Ctx& c) { return tQueueDepth(c, 256); }},
        {"iscsi.queue.mixed", true, tMixedConcurrent},
        {"iscsi.errors-keep-session", false, tErrorsDoNotBreakSession},
        {"spc.task-management.lun-reset", false, tLunReset},
        {"tmf.abort-completed-task", false, tAbortCompletedTask},
        {"tmf.abort-task", false, tAbortTask},
        {"tmf.lun-reset-under-load", false, tLunResetUnderLoad},
        {"tmf.abort-task-set", false, [](Ctx& c) { return tTaskSetFunction(c, TaskManagementFunction::AbortTaskSet, "ABORT TASK SET"); }},
        {"tmf.clear-task-set", false, [](Ctx& c) { return tTaskSetFunction(c, TaskManagementFunction::ClearTaskSet, "CLEAR TASK SET"); }},
        {"tmf.timeout-aborts", false, tTimeoutAborts},
        {"tmf.target-warm-reset", false, tTargetWarmReset},
    };

    Report rep;
    for (const Test& t : tests) {
        if (!opt.only.empty() && std::string(t.name).find(opt.only) == std::string::npos
            && std::string(t.name) != "sbc.read-capacity") continue;
        Outcome o;
        ctx.why.clear();
        if (t.writes && !opt.write) o = Outcome::Skipped, ctx.why = "needs --write";
        else if (ctx.blockSize == 0 && std::string(t.name) != "spc.test-unit-ready" && std::string(t.name) != "sbc.read-capacity")
            o = Outcome::Skipped, ctx.why = "capacity unknown";
        else o = t.fn(ctx);
        const char* tag = o == Outcome::Pass ? "PASS" : o == Outcome::Fail ? "FAIL" : o == Outcome::Unsupported ? "n/a " : "skip";
        std::printf("%s  %-40s %s\n", tag, t.name, ctx.why.c_str());
        std::fflush(stdout);
        switch (o) {
        case Outcome::Pass: rep.pass++; break;
        case Outcome::Fail: rep.fail++; rep.failures.push_back(std::string(t.name) + ": " + ctx.why); break;
        case Outcome::Unsupported: rep.unsupported++; break;
        case Outcome::Skipped: rep.skipped++; break;
        }
        if (session->state() != SessionState::LoggedIn) {
            std::printf("FAIL  session is no longer logged in (state %d); stopping\n", (int)session->state());
            rep.fail++;
            break;
        }
    }
    std::printf("\n%d passed, %d failed, %d not supported by the target, %d skipped\n",
        rep.pass, rep.fail, rep.unsupported, rep.skipped);
    for (auto& f : rep.failures) std::printf("  FAIL %s\n", f.c_str());

    initiator.logoutSession(session);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    initiator.removeSession(session);
    return rep.fail ? 1 : 0;
}
