// scsi_cdb_decoder.cpp
//
// Implementation of the initiator-side SCSI CDB decoder.  Mirrors the
// per-opcode logging format used by the target side so initiator and
// target logs can be paired by eye.  See scsi_cdb_decoder.h.

#include "scsi_cdb_decoder.h"

#include <cstdarg>
#include <cstdio>

namespace scsi_decoder {

namespace {

// Big-endian decoding helpers — SCSI CDBs are big-endian.
uint16_t be16(const uint8_t* p) {
    return (static_cast<uint16_t>(p[0]) << 8) | p[1];
}
uint32_t be24(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 16) |
           (static_cast<uint32_t>(p[1]) <<  8) |
            static_cast<uint32_t>(p[2]);
}
uint32_t be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) <<  8) |
            static_cast<uint32_t>(p[3]);
}
uint64_t be64(const uint8_t* p) {
    return (static_cast<uint64_t>(p[0]) << 56) |
           (static_cast<uint64_t>(p[1]) << 48) |
           (static_cast<uint64_t>(p[2]) << 40) |
           (static_cast<uint64_t>(p[3]) << 32) |
           (static_cast<uint64_t>(p[4]) << 24) |
           (static_cast<uint64_t>(p[5]) << 16) |
           (static_cast<uint64_t>(p[6]) <<  8) |
            static_cast<uint64_t>(p[7]);
}

std::string hexDump(const uint8_t* cdb, std::size_t n) {
    std::string out;
    out.reserve(n * 3);
    char buf[4];
    for (std::size_t i = 0; i < n; ++i) {
        if (i > 0) out.push_back(' ');
        std::snprintf(buf, sizeof(buf), "%02x", cdb[i]);
        out.append(buf);
    }
    return out;
}

void appendf(std::string& out, const char* fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    out.append(buf);
}

} // namespace

const char* opcodeName(uint8_t op) {
    switch (op) {
    // 6-byte
    case 0x00: return "TEST_UNIT_READY";
    case 0x03: return "REQUEST_SENSE";
    case 0x04: return "FORMAT_UNIT";
    case 0x07: return "REASSIGN_BLOCKS";
    case 0x08: return "READ_6";
    case 0x0A: return "WRITE_6";
    case 0x0B: return "SEEK_6";
    case 0x12: return "INQUIRY";
    case 0x15: return "MODE_SELECT_6";
    case 0x16: return "RESERVE_6";
    case 0x17: return "RELEASE_6";
    case 0x1A: return "MODE_SENSE_6";
    case 0x1B: return "START_STOP_UNIT";
    case 0x1C: return "RECEIVE_DIAGNOSTIC";
    case 0x1D: return "SEND_DIAGNOSTIC";
    case 0x1E: return "PREVENT_ALLOW_MEDIUM_REMOVAL";
    // 10-byte
    case 0x25: return "READ_CAPACITY_10";
    case 0x28: return "READ_10";
    case 0x2A: return "WRITE_10";
    case 0x2B: return "SEEK_10";
    case 0x2E: return "WRITE_VERIFY_10";
    case 0x2F: return "VERIFY_10";
    case 0x34: return "PRE_FETCH_10";
    case 0x35: return "SYNCHRONIZE_CACHE_10";
    case 0x37: return "READ_DEFECT_DATA_10";
    case 0x3B: return "WRITE_BUFFER";
    case 0x3C: return "READ_BUFFER";
    case 0x41: return "WRITE_SAME_10";
    case 0x42: return "UNMAP";
    case 0x43: return "READ_TOC";
    case 0x46: return "GET_CONFIGURATION";
    case 0x4A: return "GET_EVENT_STATUS_NOTIFICATION";
    case 0x4C: return "LOG_SELECT";
    case 0x4D: return "LOG_SENSE";
    case 0x51: return "READ_DISC_INFORMATION";
    case 0x55: return "MODE_SELECT_10";
    case 0x56: return "RESERVE_10";
    case 0x57: return "RELEASE_10";
    case 0x5A: return "MODE_SENSE_10";
    case 0x5E: return "PERSISTENT_RESERVE_IN";
    case 0x5F: return "PERSISTENT_RESERVE_OUT";
    // 16-byte
    case 0x88: return "READ_16";
    case 0x8A: return "WRITE_16";
    case 0x8E: return "WRITE_VERIFY_16";
    case 0x8F: return "VERIFY_16";
    case 0x90: return "PRE_FETCH_16";
    case 0x91: return "SYNCHRONIZE_CACHE_16";
    case 0x93: return "WRITE_SAME_16";
    case 0x9E: return "SERVICE_ACTION_IN_16"; // includes READ_CAPACITY_16 (SA=0x10)
    case 0x9F: return "SERVICE_ACTION_OUT_16";
    // 12-byte
    case 0xA0: return "REPORT_LUNS";
    case 0xA3: return "MAINTENANCE_IN";
    case 0xA4: return "MAINTENANCE_OUT";
    case 0xA8: return "READ_12";
    case 0xAA: return "WRITE_12";
    case 0xAE: return "WRITE_VERIFY_12";
    case 0xAF: return "VERIFY_12";
    case 0xB7: return "READ_DEFECT_DATA_12";
    default:   return nullptr;
    }
}

std::string decodeCdb(const uint8_t* cdb, std::size_t cdbLen) {
    if (!cdb || cdbLen == 0) {
        return "<empty CDB>";
    }

    uint8_t op = cdb[0];
    const char* name = opcodeName(op);

    std::string out;
    if (name) {
        out = name;
    } else {
        char tmp[16];
        std::snprintf(tmp, sizeof(tmp), "OP_0x%02x", op);
        out = tmp;
    }

    switch (op) {
    case 0x00: // TEST_UNIT_READY — no useful CDB fields beyond opcode
        break;

    case 0x03: // REQUEST_SENSE
        if (cdbLen >= 5) {
            uint8_t desc = cdb[1] & 0x01;
            uint8_t allocLen = cdb[4];
            appendf(out, " DESC=%u allocLen=%u", desc, allocLen);
        }
        break;

    case 0x08: // READ_6
    case 0x0A: { // WRITE_6
        if (cdbLen >= 5) {
            uint32_t lba = ((static_cast<uint32_t>(cdb[1]) & 0x1F) << 16)
                         | (static_cast<uint32_t>(cdb[2]) <<  8)
                         |  static_cast<uint32_t>(cdb[3]);
            uint8_t blocks = cdb[4]; // 0 means 256 by SAM legacy
            appendf(out, " LBA=%u blocks=%u",
                    lba, blocks == 0 ? 256u : static_cast<unsigned>(blocks));
        }
        break;
    }

    case 0x12: { // INQUIRY
        if (cdbLen >= 5) {
            uint8_t evpd = cdb[1] & 0x01;
            uint8_t pageCode = cdb[2];
            uint16_t allocLen = be16(cdb + 3);
            if (evpd) {
                appendf(out, " EVPD=1 page=0x%02x allocLen=%u", pageCode, allocLen);
            } else {
                appendf(out, " EVPD=0 allocLen=%u", allocLen);
            }
        }
        break;
    }

    case 0x15: { // MODE_SELECT_6
        if (cdbLen >= 5) {
            uint8_t pf = (cdb[1] >> 4) & 0x01;
            uint8_t sp = cdb[1] & 0x01;
            uint8_t paramLen = cdb[4];
            appendf(out, " PF=%u SP=%u paramLen=%u", pf, sp, paramLen);
        }
        break;
    }

    case 0x1A: { // MODE_SENSE_6
        if (cdbLen >= 5) {
            uint8_t dbd = (cdb[1] >> 3) & 0x01;
            uint8_t pc = (cdb[2] >> 6) & 0x03;
            uint8_t pageCode = cdb[2] & 0x3F;
            uint8_t subpage = cdb[3];
            uint8_t allocLen = cdb[4];
            appendf(out, " DBD=%u PC=%u page=0x%02x subpage=0x%02x allocLen=%u",
                    dbd, pc, pageCode, subpage, allocLen);
        }
        break;
    }

    case 0x1B: { // START_STOP_UNIT
        if (cdbLen >= 5) {
            uint8_t immed = cdb[1] & 0x01;
            uint8_t pc = (cdb[4] >> 4) & 0x0F;
            uint8_t loej = (cdb[4] >> 1) & 0x01;
            uint8_t start = cdb[4] & 0x01;
            appendf(out, " IMMED=%u PC=%u LOEJ=%u START=%u",
                    immed, pc, loej, start);
        }
        break;
    }

    case 0x1E: { // PREVENT_ALLOW_MEDIUM_REMOVAL
        if (cdbLen >= 5) {
            uint8_t prevent = cdb[4] & 0x03;
            appendf(out, " prevent=%u", prevent);
        }
        break;
    }

    case 0x25: { // READ_CAPACITY_10
        if (cdbLen >= 9) {
            uint32_t lba = be32(cdb + 2);
            uint8_t pmi = cdb[8] & 0x01;
            appendf(out, " LBA=%u PMI=%u", lba, pmi);
        }
        break;
    }

    case 0x28:   // READ_10
    case 0x2A: { // WRITE_10
        if (cdbLen >= 9) {
            uint8_t flags = cdb[1];
            uint8_t fua = (flags >> 3) & 0x01;
            uint8_t dpo = (flags >> 4) & 0x01;
            uint32_t lba = be32(cdb + 2);
            uint16_t blocks = be16(cdb + 7);
            appendf(out, " LBA=%u blocks=%u FUA=%u DPO=%u",
                    lba, blocks, fua, dpo);
        }
        break;
    }

    case 0x2E:   // WRITE_VERIFY_10
    case 0x2F: { // VERIFY_10
        if (cdbLen >= 9) {
            uint32_t lba = be32(cdb + 2);
            uint16_t blocks = be16(cdb + 7);
            appendf(out, " LBA=%u blocks=%u", lba, blocks);
        }
        break;
    }

    case 0x35: { // SYNCHRONIZE_CACHE_10
        if (cdbLen >= 9) {
            uint8_t immed = (cdb[1] >> 1) & 0x01;
            uint32_t lba = be32(cdb + 2);
            uint16_t blocks = be16(cdb + 7);
            appendf(out, " IMMED=%u LBA=%u numBlocks=%u",
                    immed, lba, blocks);
        }
        break;
    }

    case 0x55: { // MODE_SELECT_10
        if (cdbLen >= 9) {
            uint8_t pf = (cdb[1] >> 4) & 0x01;
            uint8_t sp = cdb[1] & 0x01;
            uint16_t paramLen = be16(cdb + 7);
            appendf(out, " PF=%u SP=%u paramLen=%u", pf, sp, paramLen);
        }
        break;
    }

    case 0x5A: { // MODE_SENSE_10
        if (cdbLen >= 9) {
            uint8_t dbd = (cdb[1] >> 3) & 0x01;
            uint8_t pc = (cdb[2] >> 6) & 0x03;
            uint8_t pageCode = cdb[2] & 0x3F;
            uint8_t subpage = cdb[3];
            uint16_t allocLen = be16(cdb + 7);
            appendf(out, " DBD=%u PC=%u page=0x%02x subpage=0x%02x allocLen=%u",
                    dbd, pc, pageCode, subpage, allocLen);
        }
        break;
    }

    case 0x88:   // READ_16
    case 0x8A: { // WRITE_16
        if (cdbLen >= 14) {
            uint8_t flags = cdb[1];
            uint8_t fua = (flags >> 3) & 0x01;
            uint8_t dpo = (flags >> 4) & 0x01;
            uint64_t lba = be64(cdb + 2);
            uint32_t blocks = be32(cdb + 10);
            appendf(out, " LBA=%llu blocks=%u FUA=%u DPO=%u",
                    static_cast<unsigned long long>(lba),
                    blocks, fua, dpo);
        }
        break;
    }

    case 0x8E:   // WRITE_VERIFY_16
    case 0x8F: { // VERIFY_16
        if (cdbLen >= 14) {
            uint64_t lba = be64(cdb + 2);
            uint32_t blocks = be32(cdb + 10);
            appendf(out, " LBA=%llu blocks=%u",
                    static_cast<unsigned long long>(lba), blocks);
        }
        break;
    }

    case 0x91: { // SYNCHRONIZE_CACHE_16
        if (cdbLen >= 14) {
            uint8_t immed = (cdb[1] >> 1) & 0x01;
            uint64_t lba = be64(cdb + 2);
            uint32_t blocks = be32(cdb + 10);
            appendf(out, " IMMED=%u LBA=%llu numBlocks=%u",
                    immed,
                    static_cast<unsigned long long>(lba), blocks);
        }
        break;
    }

    case 0x9E: { // SERVICE_ACTION_IN_16 (READ_CAPACITY_16 has SA=0x10)
        if (cdbLen >= 14) {
            uint8_t sa = cdb[1] & 0x1F;
            uint64_t lba = be64(cdb + 2);
            uint32_t allocLen = be32(cdb + 10);
            appendf(out, " SA=0x%02x LBA=%llu allocLen=%u",
                    sa,
                    static_cast<unsigned long long>(lba), allocLen);
        }
        break;
    }

    case 0xA0: { // REPORT_LUNS
        if (cdbLen >= 12) {
            uint8_t selectReport = cdb[2];
            uint32_t allocLen = be32(cdb + 6);
            appendf(out, " selectReport=0x%02x allocLen=%u",
                    selectReport, allocLen);
        }
        break;
    }

    case 0xA3: { // MAINTENANCE_IN
        if (cdbLen >= 10) {
            uint8_t sa = cdb[1] & 0x1F;
            uint8_t reportingOpts = (cdb[2] >> 5) & 0x07;
            uint8_t reqOpcode = cdb[3];
            uint32_t allocLen = be32(cdb + 6);
            appendf(out, " SA=0x%02x reportingOpts=%u reqOpcode=0x%02x allocLen=%u",
                    sa, reportingOpts, reqOpcode, allocLen);
        }
        break;
    }

    case 0xA8:   // READ_12
    case 0xAA: { // WRITE_12
        if (cdbLen >= 12) {
            uint8_t flags = cdb[1];
            uint8_t fua = (flags >> 3) & 0x01;
            uint8_t dpo = (flags >> 4) & 0x01;
            uint32_t lba = be32(cdb + 2);
            uint32_t blocks = be32(cdb + 6);
            appendf(out, " LBA=%u blocks=%u FUA=%u DPO=%u",
                    lba, blocks, fua, dpo);
        }
        break;
    }

    default:
        // Unknown opcode — append raw CDB hex so logs always identify it.
        appendf(out, " cdb=%s", hexDump(cdb, cdbLen).c_str());
        break;
    }

    return out;
}

} // namespace scsi_decoder
