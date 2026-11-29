#include "iscsi_session_context.h"

#include "../../shared/iscsi/iscsi_logger.h"
#include "../../shared/scsi/scsi_command.h"

#include <chrono>
#include <cstdio>
#include <exception>
#include <thread>
#include <utility>

namespace {

constexpr size_t kMaxCmdLowQueueDepth = 4096;

} // namespace

#ifdef __APPLE__
#include "../driver_loader/macos/dext_bridge.h"
#include "../../shared/scsi/scsi_opcode_names.h"
#include "scsi_cdb_decoder.h"

// ─── Page-code name tables ─────────────────────────────────────────────
// Used to print both the numeric page code AND a human-readable page
// name whenever we log VPD pages, MODE SENSE/MODE SELECT pages, or the
// "supported pages" list reported by VPD 0x00.
static const char* vpdPageName(uint8_t page) {
    switch (page) {
    case 0x00: return "Supported VPD Pages";
    case 0x80: return "Unit Serial Number";
    case 0x83: return "Device Identification";
    case 0x84: return "Software Interface Identification";
    case 0x85: return "Management Network Addresses";
    case 0x86: return "Extended INQUIRY Data";
    case 0x87: return "Mode Page Policy";
    case 0x88: return "SCSI Ports";
    case 0x89: return "ATA Information";
    case 0x8A: return "Power Condition";
    case 0x8B: return "Device Constituents";
    case 0x8C: return "CFA Profile Information";
    case 0x8D: return "Power Consumption";
    case 0x8F: return "Third-Party Copy";
    case 0x90: return "Protocol-Specific Logical Unit Information";
    case 0x91: return "Protocol-Specific Port Information";
    case 0xB0: return "Block Limits";
    case 0xB1: return "Block Device Characteristics";
    case 0xB2: return "Logical Block Provisioning";
    case 0xB3: return "Referrals";
    case 0xB4: return "Supported Block Lengths & Protection Types";
    case 0xB5: return "Block Device Characteristics Extension";
    case 0xB6: return "Zoned Block Device Characteristics";
    case 0xB7: return "Block Limits Extension";
    case 0xB8: return "Firmware Numbers";
    case 0xB9: return "Date Code";
    default:
        if (page >= 0xC0 && page <= 0xFF) return "VendorSpecific";
        return "Unknown";
    }
}

static const char* modePageName(uint8_t page) {
    switch (page) {
    case 0x00: return "VendorSpecific";
    case 0x01: return "ReadWriteErrorRecovery";
    case 0x02: return "DisconnectReconnect";
    case 0x03: return "FormatDevice";
    case 0x04: return "RigidDiskGeometry";
    case 0x05: return "FlexibleDisk";
    case 0x06: return "OpticalReserved";
    case 0x07: return "VerifyError";
    case 0x08: return "Caching";
    case 0x09: return "PeripheralDevice";
    case 0x0A: return "Control";
    case 0x0B: return "MediumTypesSupported";
    case 0x0C: return "NotchAndPartition";
    case 0x0D: return "CD-ROM";
    case 0x0E: return "CD-ROM Audio Control";
    case 0x0F: return "DataCompression";
    case 0x10: return "DeviceConfiguration";
    case 0x11: return "MediumPartition";
    case 0x1A: return "PowerCondition";
    case 0x1B: return "LUNMapping";
    case 0x1C: return "InformationalExceptions";
    case 0x1D: return "ElementAddressAssignment";
    case 0x1E: return "TransportGeometryParameters";
    case 0x1F: return "DeviceCapabilities";
    case 0x3F: return "AllPages(query)";
    default:   return "Unknown";
    }
}

static const char* modePcName(uint8_t pc) {
    // PC (Page Control) field in MODE SENSE
    switch (pc & 0x03) {
    case 0x00: return "Current";
    case 0x01: return "Changeable";
    case 0x02: return "Default";
    case 0x03: return "Saved";
    }
    return "?";
}

/*
 * Log SCSI CDB details at info level — mirrors target's handleScsiCommand()
 * logging so that initiator and target logs can be compared side-by-side.
 */
static void logScsiCommandDetails(const ByteArray& cdb, uint64_t lun,
                                   uint32_t taskTag, uint32_t xferLen,
                                   bool isRead, bool isWrite)
{
    // [hot-path silenced] This function emits one INFO line per
    // SCSI command. At fio-verify rates (~thousands/sec) those lines pump
    // through the C→Swift log callback to DispatchQueue.main.async and flood
    // the SwiftUI log view, blocking the main thread. Every log emission
    // inside is INFO (no WARN/ERROR), so a single early return silences the
    // entire hot path cleanly. Delete this return to restore CDB decoding
    // during protocol debugging.
    (void)cdb; (void)lun; (void)taskTag; (void)xferLen; (void)isRead; (void)isWrite;
    return;

    if (cdb.empty()) return;
    uint8_t op = static_cast<uint8_t>(cdb[0]);
    // TEST UNIT READY (0x00) is issued so frequently that its request/response
    // logs drown out everything else.  Skip it entirely — callers that really
    // need to see TURs can still find them via the PDU wire trace.
    if (op == 0x00) return;
    const char* name = scsiOpcodeName(op);
    const char* dir = isRead ? "READ" : isWrite ? "WRITE" : "NONE";

    char buf[256];

    switch (op) {
    case 0x12: { // INQUIRY
        uint8_t evpd = static_cast<uint8_t>(cdb[1]) & 0x01;
        uint8_t page = static_cast<uint8_t>(cdb[2]);
        uint16_t allocLen = (static_cast<uint16_t>(static_cast<uint8_t>(cdb[3])) << 8) |
                             static_cast<uint16_t>(static_cast<uint8_t>(cdb[4]));
        if (evpd)
            std::snprintf(buf, sizeof(buf),
                "[tag=%u] INQUIRY EVPD=1 page=0x%02x (%s) allocLen=%u LUN=%llu",
                taskTag, page, vpdPageName(page), allocLen, (unsigned long long)lun);
        else
            std::snprintf(buf, sizeof(buf), "[tag=%u] INQUIRY (standard) allocLen=%u LUN=%llu",
                taskTag, allocLen, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0x25: { // READ_CAPACITY(10)
        uint8_t pmi = static_cast<uint8_t>(cdb[8]) & 0x01;
        std::snprintf(buf, sizeof(buf), "[tag=%u] READ CAPACITY(10) PMI=%u LUN=%llu",
            taskTag, pmi, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0x9E: { // READ_CAPACITY(16)
        uint8_t sa = static_cast<uint8_t>(cdb[1]) & 0x1F;
        uint32_t allocLen16 = (static_cast<uint32_t>(static_cast<uint8_t>(cdb[10])) << 24) |
                              (static_cast<uint32_t>(static_cast<uint8_t>(cdb[11])) << 16) |
                              (static_cast<uint32_t>(static_cast<uint8_t>(cdb[12])) << 8) |
                               static_cast<uint32_t>(static_cast<uint8_t>(cdb[13]));
        std::snprintf(buf, sizeof(buf), "[tag=%u] READ CAPACITY(16) SA=0x%02x allocLen=%u LUN=%llu",
            taskTag, sa, allocLen16, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0x08: case 0x28: case 0x88: { // READ(6/10/16)
        uint64_t lba = 0;
        uint32_t blocks = 0;
        if (op == 0x08) {
            lba = ((static_cast<uint64_t>(static_cast<uint8_t>(cdb[1])) & 0x1F) << 16) |
                   (static_cast<uint64_t>(static_cast<uint8_t>(cdb[2])) << 8) |
                    static_cast<uint64_t>(static_cast<uint8_t>(cdb[3]));
            blocks = static_cast<uint8_t>(cdb[4]);
            if (blocks == 0) blocks = 256;
        } else if (op == 0x28) {
            lba = (static_cast<uint64_t>(static_cast<uint8_t>(cdb[2])) << 24) |
                  (static_cast<uint64_t>(static_cast<uint8_t>(cdb[3])) << 16) |
                  (static_cast<uint64_t>(static_cast<uint8_t>(cdb[4])) << 8) |
                   static_cast<uint64_t>(static_cast<uint8_t>(cdb[5]));
            blocks = (static_cast<uint32_t>(static_cast<uint8_t>(cdb[7])) << 8) |
                      static_cast<uint32_t>(static_cast<uint8_t>(cdb[8]));
        } else {
            for (int i = 2; i <= 9; ++i)
                lba = (lba << 8) | static_cast<uint64_t>(static_cast<uint8_t>(cdb[i]));
            blocks = (static_cast<uint32_t>(static_cast<uint8_t>(cdb[10])) << 24) |
                     (static_cast<uint32_t>(static_cast<uint8_t>(cdb[11])) << 16) |
                     (static_cast<uint32_t>(static_cast<uint8_t>(cdb[12])) << 8) |
                      static_cast<uint32_t>(static_cast<uint8_t>(cdb[13]));
        }
        std::snprintf(buf, sizeof(buf), "[tag=%u] %s LBA=%llu blocks=%u xfer=%u LUN=%llu",
            taskTag, name, (unsigned long long)lba, blocks, xferLen, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0x0A: case 0x2A: case 0x8A: { // WRITE(6/10/16)
        uint64_t lba = 0;
        uint32_t blocks = 0;
        if (op == 0x0A) {
            lba = ((static_cast<uint64_t>(static_cast<uint8_t>(cdb[1])) & 0x1F) << 16) |
                   (static_cast<uint64_t>(static_cast<uint8_t>(cdb[2])) << 8) |
                    static_cast<uint64_t>(static_cast<uint8_t>(cdb[3]));
            blocks = static_cast<uint8_t>(cdb[4]);
            if (blocks == 0) blocks = 256;
        } else if (op == 0x2A) {
            lba = (static_cast<uint64_t>(static_cast<uint8_t>(cdb[2])) << 24) |
                  (static_cast<uint64_t>(static_cast<uint8_t>(cdb[3])) << 16) |
                  (static_cast<uint64_t>(static_cast<uint8_t>(cdb[4])) << 8) |
                   static_cast<uint64_t>(static_cast<uint8_t>(cdb[5]));
            blocks = (static_cast<uint32_t>(static_cast<uint8_t>(cdb[7])) << 8) |
                      static_cast<uint32_t>(static_cast<uint8_t>(cdb[8]));
        } else {
            for (int i = 2; i <= 9; ++i)
                lba = (lba << 8) | static_cast<uint64_t>(static_cast<uint8_t>(cdb[i]));
            blocks = (static_cast<uint32_t>(static_cast<uint8_t>(cdb[10])) << 24) |
                     (static_cast<uint32_t>(static_cast<uint8_t>(cdb[11])) << 16) |
                     (static_cast<uint32_t>(static_cast<uint8_t>(cdb[12])) << 8) |
                      static_cast<uint32_t>(static_cast<uint8_t>(cdb[13]));
        }
        std::snprintf(buf, sizeof(buf), "[tag=%u] %s LBA=%llu blocks=%u xfer=%u LUN=%llu",
            taskTag, name, (unsigned long long)lba, blocks, xferLen, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0x1A: { // MODE_SENSE(6)
        uint8_t dbd = (static_cast<uint8_t>(cdb[1]) >> 3) & 0x01;
        uint8_t pc = (static_cast<uint8_t>(cdb[2]) >> 6) & 0x03;
        uint8_t pageCode = static_cast<uint8_t>(cdb[2]) & 0x3F;
        uint8_t subPage = static_cast<uint8_t>(cdb[3]);
        uint8_t allocLen6 = static_cast<uint8_t>(cdb[4]);
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] MODE SENSE(6) DBD=%u PC=%u(%s) page=0x%02x (%s) subpage=0x%02x allocLen=%u LUN=%llu",
            taskTag, dbd, pc, modePcName(pc), pageCode, modePageName(pageCode),
            subPage, allocLen6, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0x5A: { // MODE_SENSE(10)
        uint8_t dbd = (static_cast<uint8_t>(cdb[1]) >> 3) & 0x01;
        uint8_t pc = (static_cast<uint8_t>(cdb[2]) >> 6) & 0x03;
        uint8_t pageCode = static_cast<uint8_t>(cdb[2]) & 0x3F;
        uint8_t subPage = static_cast<uint8_t>(cdb[3]);
        uint16_t allocLen10 = (static_cast<uint16_t>(static_cast<uint8_t>(cdb[7])) << 8) |
                               static_cast<uint16_t>(static_cast<uint8_t>(cdb[8]));
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] MODE SENSE(10) DBD=%u PC=%u(%s) page=0x%02x (%s) subpage=0x%02x allocLen=%u LUN=%llu",
            taskTag, dbd, pc, modePcName(pc), pageCode, modePageName(pageCode),
            subPage, allocLen10, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0x15: { // MODE_SELECT(6)
        uint8_t pf = (static_cast<uint8_t>(cdb[1]) >> 4) & 0x01;
        uint8_t sp = static_cast<uint8_t>(cdb[1]) & 0x01;
        uint8_t paramLen = static_cast<uint8_t>(cdb[4]);
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] MODE SELECT(6) PF=%u SP=%u paramLen=%u LUN=%llu",
            taskTag, pf, sp, paramLen, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0x55: { // MODE_SELECT(10)
        uint8_t pf = (static_cast<uint8_t>(cdb[1]) >> 4) & 0x01;
        uint8_t sp = static_cast<uint8_t>(cdb[1]) & 0x01;
        uint16_t paramLen10 = (static_cast<uint16_t>(static_cast<uint8_t>(cdb[7])) << 8) |
                               static_cast<uint16_t>(static_cast<uint8_t>(cdb[8]));
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] MODE SELECT(10) PF=%u SP=%u paramLen=%u LUN=%llu",
            taskTag, pf, sp, paramLen10, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0x35: { // SYNCHRONIZE_CACHE(10)
        uint8_t immed = (static_cast<uint8_t>(cdb[1]) >> 1) & 0x01;
        uint32_t lba = (static_cast<uint32_t>(static_cast<uint8_t>(cdb[2])) << 24) |
                       (static_cast<uint32_t>(static_cast<uint8_t>(cdb[3])) << 16) |
                       (static_cast<uint32_t>(static_cast<uint8_t>(cdb[4])) << 8) |
                        static_cast<uint32_t>(static_cast<uint8_t>(cdb[5]));
        uint16_t numBlks = (static_cast<uint16_t>(static_cast<uint8_t>(cdb[7])) << 8) |
                            static_cast<uint16_t>(static_cast<uint8_t>(cdb[8]));
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] SYNCHRONIZE CACHE(10) IMMED=%u LBA=%u numBlocks=%u LUN=%llu",
            taskTag, immed, lba, numBlks, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0xA3: { // MAINTENANCE_IN
        uint8_t sa = static_cast<uint8_t>(cdb[1]) & 0x1F;
        std::snprintf(buf, sizeof(buf), "[tag=%u] MAINTENANCE IN SA=0x%02x LUN=%llu",
            taskTag, sa, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0xA0: { // REPORT_LUNS
        uint8_t selectReport = static_cast<uint8_t>(cdb[2]);
        uint32_t allocLen = (static_cast<uint32_t>(static_cast<uint8_t>(cdb[6])) << 24) |
                            (static_cast<uint32_t>(static_cast<uint8_t>(cdb[7])) << 16) |
                            (static_cast<uint32_t>(static_cast<uint8_t>(cdb[8])) << 8) |
                             static_cast<uint32_t>(static_cast<uint8_t>(cdb[9]));
        std::snprintf(buf, sizeof(buf), "[tag=%u] REPORT LUNS selectReport=0x%02x allocLen=%u",
            taskTag, selectReport, allocLen);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    default:
        std::snprintf(buf, sizeof(buf), "[tag=%u] %s (0x%02x) xfer=%u dir=%s LUN=%llu",
            taskTag, name, op, xferLen, dir, (unsigned long long)lun);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
}

// ─── SCSI response-payload decoders ──────────────────────────────────
// Each decoder takes the raw dataIn payload (as returned by the target)
// and produces human-readable log lines naming the fields.  The goal is
// that the initiator log shows what the target actually reported — num
// sectors, sector size, VPD fields, INQUIRY vendor/product, etc. — not
// just "dataIn=N bytes".
//
// We deliberately do NOT decode user-data payloads of READ(6/10/12/16)
// or WRITE(6/10/12/16); those are opaque storage bytes and dumping them
// would flood the log.

static std::string asciiTrim(const uint8_t* p, size_t n) {
    std::string s(reinterpret_cast<const char*>(p), n);
    // Trim trailing spaces / NULs.
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0'))
        s.pop_back();
    // Replace any non-printable with '.'
    for (auto& c : s) {
        if (c < 0x20 || c > 0x7E) c = '.';
    }
    return s;
}

struct PayloadView {
    const uint8_t* bytes = nullptr;
    size_t length = 0;

    PayloadView() = default;

    explicit PayloadView(const ByteArray& payload)
        : bytes(payload.empty() ? nullptr : payload.data()),
          length(payload.size()) {}

    PayloadView(const uint8_t* p, size_t n)
        : bytes((p && n > 0) ? p : nullptr),
          length((p && n > 0) ? n : 0) {}

    size_t size() const { return length; }
    bool empty() const { return length == 0; }
    const uint8_t* data() const { return bytes; }
    uint8_t operator[](size_t i) const { return bytes[i]; }
};

static const char* pdtName(uint8_t pdt) {
    switch (pdt) {
    case 0x00: return "Direct-Access (disk)";
    case 0x01: return "Sequential-Access (tape)";
    case 0x02: return "Printer";
    case 0x03: return "Processor";
    case 0x04: return "WriteOnce";
    case 0x05: return "CD-ROM/DVD";
    case 0x07: return "Optical memory";
    case 0x08: return "Medium changer";
    case 0x0C: return "Storage array";
    case 0x0D: return "Enclosure services";
    case 0x0E: return "RBC";
    case 0x11: return "Object-based storage";
    case 0x1E: return "Well-known LU";
    case 0x1F: return "Unknown/No device";
    default:   return "Other";
    }
}

static void decodeInquiryStandard(uint32_t taskTag, PayloadView d) {
    if (d.size() < 5) {
        char buf[96]; std::snprintf(buf, sizeof(buf),
            "[tag=%u] INQUIRY response too short (%zu bytes)", taskTag, d.size());
        IscsiLogger::instance()->warn("SCSI", buf); return;
    }
    uint8_t b0 = static_cast<uint8_t>(d[0]);
    uint8_t pq  = (b0 >> 5) & 0x07;
    uint8_t pdt = b0 & 0x1F;
    uint8_t b1 = static_cast<uint8_t>(d[1]);
    uint8_t rmb = (b1 >> 7) & 0x01;
    uint8_t version = static_cast<uint8_t>(d[2]);
    uint8_t rdf = static_cast<uint8_t>(d[3]);
    uint8_t hisup = (rdf >> 4) & 0x01;
    uint8_t normaca = (rdf >> 5) & 0x01;
    uint8_t respFormat = rdf & 0x0F;
    uint8_t addLen = static_cast<uint8_t>(d[4]);
    uint8_t b5 = d.size() > 5 ? static_cast<uint8_t>(d[5]) : 0;
    uint8_t b6 = d.size() > 6 ? static_cast<uint8_t>(d[6]) : 0;
    uint8_t b7 = d.size() > 7 ? static_cast<uint8_t>(d[7]) : 0;
    uint8_t protect = b5 & 0x01;
    uint8_t tpgs = (b5 >> 4) & 0x03;
    uint8_t multip = (b6 >> 4) & 0x01;
    uint8_t cmdque = (b7 >> 1) & 0x01;

    const char* versionStr = "Unknown";
    switch (version) {
    case 0x00: versionStr = "no std"; break;
    case 0x03: versionStr = "SPC"; break;
    case 0x04: versionStr = "SPC-2"; break;
    case 0x05: versionStr = "SPC-3"; break;
    case 0x06: versionStr = "SPC-4"; break;
    case 0x07: versionStr = "SPC-5"; break;
    }

    std::string vendor  = d.size() >= 16 ? asciiTrim(d.data() + 8, 8)  : "";
    std::string product = d.size() >= 32 ? asciiTrim(d.data() + 16, 16) : "";
    std::string rev     = d.size() >= 36 ? asciiTrim(d.data() + 32, 4)  : "";

    char buf[320];
    std::snprintf(buf, sizeof(buf),
        "[tag=%u] INQUIRY(std): PQ=%u PDT=0x%02x (%s) RMB=%u VERSION=0x%02x (%s) "
        "RESP_FMT=0x%x HISUP=%u NORMACA=%u ADD_LEN=%u PROTECT=%u TPGS=%u MULTIP=%u CMDQUE=%u",
        taskTag, pq, pdt, pdtName(pdt), rmb, version, versionStr,
        respFormat, hisup, normaca, addLen, protect, tpgs, multip, cmdque);
    // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
    if (!vendor.empty() || !product.empty() || !rev.empty()) {
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] INQUIRY(std): Vendor='%s' Product='%s' Rev='%s'",
            taskTag, vendor.c_str(), product.c_str(), rev.c_str());
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
    }
}

static void decodeVpd(uint32_t taskTag, uint8_t page, PayloadView d) {
    if (d.size() < 4) {
        char buf[96]; std::snprintf(buf, sizeof(buf),
            "[tag=%u] VPD 0x%02x response too short (%zu bytes)",
            taskTag, page, d.size());
        IscsiLogger::instance()->warn("SCSI", buf); return;
    }
    uint16_t pageLen = (static_cast<uint16_t>(static_cast<uint8_t>(d[2])) << 8)
                     |  static_cast<uint16_t>(static_cast<uint8_t>(d[3]));
    char buf[320];

    switch (page) {
    case 0x00: { // Supported VPD pages
        size_t n = std::min<size_t>(pageLen, d.size() - 4);
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] VPD 0x00 (%s): count=%u",
            taskTag, vpdPageName(0x00), pageLen);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        for (size_t i = 0; i < n; ++i) {
            uint8_t code = static_cast<uint8_t>(d[4 + i]);
            std::snprintf(buf, sizeof(buf),
                "[tag=%u]   [%zu] 0x%02x (%s)",
                taskTag, i, code, vpdPageName(code));
            // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        }
        break;
    }
    case 0x80: { // Unit Serial Number
        size_t n = std::min<size_t>(pageLen, d.size() - 4);
        std::string serial = asciiTrim(d.data() + 4, n);
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] VPD 0x80 (%s): '%s' (len=%u)",
            taskTag, vpdPageName(0x80), serial.c_str(), pageLen);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0x83: { // Device Identification
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] VPD 0x83 (%s): pageLen=%u",
            taskTag, vpdPageName(0x83), pageLen);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        size_t off = 4;
        size_t end = std::min<size_t>(4 + pageLen, d.size());
        int idx = 0;
        while (off + 4 <= end) {
            uint8_t a = static_cast<uint8_t>(d[off + 0]);
            uint8_t b = static_cast<uint8_t>(d[off + 1]);
            uint8_t descLen = static_cast<uint8_t>(d[off + 3]);
            uint8_t codeSet = a & 0x0F;
            uint8_t protoId = (a >> 4) & 0x0F;
            uint8_t piv = (b >> 7) & 0x01;
            uint8_t assoc = (b >> 4) & 0x03;
            uint8_t type  = b & 0x0F;
            const char* codeSetStr = "Unknown";
            switch (codeSet) { case 1: codeSetStr = "Binary"; break;
                               case 2: codeSetStr = "ASCII"; break;
                               case 3: codeSetStr = "UTF-8"; break; }
            const char* assocStr = "LU";
            switch (assoc) { case 1: assocStr = "TargetPort"; break;
                             case 2: assocStr = "TargetDevice"; break; }
            const char* typeStr = "Other";
            switch (type) { case 0: typeStr = "VendorSpecific"; break;
                            case 1: typeStr = "T10VendorID"; break;
                            case 2: typeStr = "EUI-64"; break;
                            case 3: typeStr = "NAA"; break;
                            case 4: typeStr = "RelTargetPort"; break;
                            case 5: typeStr = "TargetPortGroup"; break;
                            case 6: typeStr = "LogicalUnitGroup"; break;
                            case 7: typeStr = "MD5LU"; break;
                            case 8: typeStr = "SCSIName"; break; }
            std::string idStr;
            size_t off2 = off + 4;
            if (off2 + descLen <= end) {
                if (codeSet == 2 || codeSet == 3) {
                    idStr = asciiTrim(d.data() + off2, descLen);
                } else {
                    for (uint8_t k = 0; k < descLen; ++k) {
                        char h[4]; std::snprintf(h, sizeof(h), "%02x", static_cast<uint8_t>(d[off2 + k]));
                        idStr += h;
                    }
                }
            }
            std::snprintf(buf, sizeof(buf),
                "[tag=%u]   desc#%d codeSet=%u(%s) protoId=%u PIV=%u assoc=%u(%s) type=%u(%s) len=%u id=%s",
                taskTag, idx, codeSet, codeSetStr, protoId, piv, assoc, assocStr,
                type, typeStr, descLen, idStr.c_str());
            // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
            off += 4 + descLen;
            ++idx;
        }
        break;
    }
    case 0xB0: { // Block Limits
        auto u16 = [&](size_t o) -> uint32_t {
            if (o + 2 > d.size()) return 0;
            return (static_cast<uint32_t>(static_cast<uint8_t>(d[o])) << 8)
                 |  static_cast<uint32_t>(static_cast<uint8_t>(d[o + 1])); };
        auto u32 = [&](size_t o) -> uint32_t {
            if (o + 4 > d.size()) return 0;
            return (static_cast<uint32_t>(static_cast<uint8_t>(d[o])) << 24)
                 | (static_cast<uint32_t>(static_cast<uint8_t>(d[o + 1])) << 16)
                 | (static_cast<uint32_t>(static_cast<uint8_t>(d[o + 2])) << 8)
                 |  static_cast<uint32_t>(static_cast<uint8_t>(d[o + 3])); };
        auto u64 = [&](size_t o) -> uint64_t {
            if (o + 8 > d.size()) return 0;
            uint64_t v = 0;
            for (int i = 0; i < 8; ++i)
                v = (v << 8) | static_cast<uint8_t>(d[o + i]);
            return v; };
        uint8_t wsnz = d.size() > 4 ? (static_cast<uint8_t>(d[4]) >> 0) & 0x01 : 0;
        uint32_t optGran = u16(6);
        uint32_t maxXfer = u32(8);
        uint32_t optXfer = u32(12);
        uint32_t maxPrefetch = u32(16);
        uint32_t maxUnmapLba = u32(20);
        uint32_t maxUnmapDesc = u32(24);
        uint32_t optUnmapGran = u32(28);
        uint64_t maxWriteSame = u64(36);
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] VPD 0xB0 (%s): WSNZ=%u OptGran=%u MaxXferLen=%u blocks OptXferLen=%u blocks MaxPrefetch=%u",
            taskTag, vpdPageName(0xB0), wsnz, optGran, maxXfer, optXfer, maxPrefetch);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] VPD 0xB0 (%s): MaxUnmapLBA=%u MaxUnmapDesc=%u OptUnmapGran=%u MaxWriteSameLen=%llu",
            taskTag, vpdPageName(0xB0), maxUnmapLba, maxUnmapDesc, optUnmapGran,
            (unsigned long long)maxWriteSame);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0xB1: { // Block Device Characteristics
        uint16_t rpm = 0;
        uint8_t productType = 0;
        uint8_t formFactor = 0;
        if (d.size() >= 7) {
            rpm = (static_cast<uint16_t>(static_cast<uint8_t>(d[4])) << 8)
                |  static_cast<uint16_t>(static_cast<uint8_t>(d[5]));
            productType = static_cast<uint8_t>(d[6]);
        }
        if (d.size() >= 8) {
            formFactor = static_cast<uint8_t>(d[7]) & 0x0F;
        }
        const char* rpmStr = "Reserved";
        if (rpm == 0x0000) rpmStr = "Not reported";
        else if (rpm == 0x0001) rpmStr = "Non-rotating (SSD)";
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] VPD 0xB1 (%s): MediumRotationRate=%u (%s) ProductType=0x%02x FormFactor=0x%x",
            taskTag, vpdPageName(0xB1), rpm, rpmStr, productType, formFactor);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    case 0xB2: { // Logical Block Provisioning
        uint8_t threshExp = d.size() > 4 ? static_cast<uint8_t>(d[4]) : 0;
        uint8_t b5 = d.size() > 5 ? static_cast<uint8_t>(d[5]) : 0;
        uint8_t lbpu = (b5 >> 7) & 0x01;
        uint8_t lbpws = (b5 >> 6) & 0x01;
        uint8_t lbpws10 = (b5 >> 5) & 0x01;
        uint8_t lbprz = (b5 >> 2) & 0x01;
        uint8_t anc_sup = (b5 >> 1) & 0x01;
        uint8_t dp = b5 & 0x01;
        uint8_t provType = d.size() > 6 ? (static_cast<uint8_t>(d[6]) & 0x07) : 0;
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] VPD 0xB2 (%s): ThreshExp=%u LBPU=%u LBPWS=%u LBPWS10=%u LBPRZ=%u ANC_SUP=%u DP=%u ProvType=%u",
            taskTag, vpdPageName(0xB2), threshExp, lbpu, lbpws, lbpws10, lbprz, anc_sup, dp, provType);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    default: {
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] VPD 0x%02x (%s): pageLen=%u (decoder not implemented)",
            taskTag, page, vpdPageName(page), pageLen);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    }
    }
}

static void decodeReadCapacity10(uint32_t taskTag, PayloadView d) {
    if (d.size() < 8) {
        char buf[96]; std::snprintf(buf, sizeof(buf),
            "[tag=%u] READ CAPACITY(10) response too short (%zu bytes)",
            taskTag, d.size());
        IscsiLogger::instance()->warn("SCSI", buf); return;
    }
    uint32_t lastLba = (static_cast<uint32_t>(static_cast<uint8_t>(d[0])) << 24)
                     | (static_cast<uint32_t>(static_cast<uint8_t>(d[1])) << 16)
                     | (static_cast<uint32_t>(static_cast<uint8_t>(d[2])) << 8)
                     |  static_cast<uint32_t>(static_cast<uint8_t>(d[3]));
    uint32_t blockSize = (static_cast<uint32_t>(static_cast<uint8_t>(d[4])) << 24)
                       | (static_cast<uint32_t>(static_cast<uint8_t>(d[5])) << 16)
                       | (static_cast<uint32_t>(static_cast<uint8_t>(d[6])) << 8)
                       |  static_cast<uint32_t>(static_cast<uint8_t>(d[7]));
    uint64_t numBlocks = static_cast<uint64_t>(lastLba) + 1ULL;
    uint64_t capacity = numBlocks * static_cast<uint64_t>(blockSize);
    char buf[256];
    std::snprintf(buf, sizeof(buf),
        "[tag=%u] READ CAPACITY(10): lastLBA=%u numBlocks=%llu blockSize=%u capacity=%llu bytes (%.2f GiB)",
        taskTag, lastLba, (unsigned long long)numBlocks, blockSize,
        (unsigned long long)capacity, (double)capacity / (1024.0 * 1024.0 * 1024.0));
    // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
}

static void decodeReadCapacity16(uint32_t taskTag, PayloadView d) {
    if (d.size() < 16) {
        char buf[96]; std::snprintf(buf, sizeof(buf),
            "[tag=%u] READ CAPACITY(16) response too short (%zu bytes)",
            taskTag, d.size());
        IscsiLogger::instance()->warn("SCSI", buf); return;
    }
    uint64_t lastLba = 0;
    for (int i = 0; i < 8; ++i)
        lastLba = (lastLba << 8) | static_cast<uint8_t>(d[i]);
    uint32_t blockSize = (static_cast<uint32_t>(static_cast<uint8_t>(d[8])) << 24)
                       | (static_cast<uint32_t>(static_cast<uint8_t>(d[9])) << 16)
                       | (static_cast<uint32_t>(static_cast<uint8_t>(d[10])) << 8)
                       |  static_cast<uint32_t>(static_cast<uint8_t>(d[11]));
    uint8_t pTypeProt = static_cast<uint8_t>(d[12]);
    uint8_t prot_en = pTypeProt & 0x01;
    uint8_t pType = (pTypeProt >> 1) & 0x07;
    uint8_t b13 = static_cast<uint8_t>(d[13]);
    uint8_t lbppbe = b13 & 0x0F;
    uint8_t p_i_exp = (b13 >> 4) & 0x0F;
    uint16_t lalba = 0;
    uint8_t lbpme = 0, lbprz = 0;
    if (d.size() >= 16) {
        uint16_t w = (static_cast<uint16_t>(static_cast<uint8_t>(d[14])) << 8)
                    | static_cast<uint16_t>(static_cast<uint8_t>(d[15]));
        lbpme = (w >> 15) & 0x01;
        lbprz = (w >> 14) & 0x01;
        lalba = w & 0x3FFF;
    }
    uint64_t numBlocks = lastLba + 1ULL;
    uint64_t capacity = numBlocks * static_cast<uint64_t>(blockSize);
    char buf[320];
    std::snprintf(buf, sizeof(buf),
        "[tag=%u] READ CAPACITY(16): lastLBA=%llu numBlocks=%llu blockSize=%u capacity=%llu bytes (%.2f GiB)",
        taskTag, (unsigned long long)lastLba, (unsigned long long)numBlocks,
        blockSize, (unsigned long long)capacity,
        (double)capacity / (1024.0 * 1024.0 * 1024.0));
    // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
    std::snprintf(buf, sizeof(buf),
        "[tag=%u] READ CAPACITY(16): PROT_EN=%u P_TYPE=%u P_I_EXP=%u LBPPBE=%u LALBA=%u LBPME=%u LBPRZ=%u",
        taskTag, prot_en, pType, p_i_exp, lbppbe, lalba, lbpme, lbprz);
    // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
}

static void decodeReportLuns(uint32_t taskTag, PayloadView d) {
    if (d.size() < 8) {
        char buf[96]; std::snprintf(buf, sizeof(buf),
            "[tag=%u] REPORT LUNS response too short (%zu bytes)",
            taskTag, d.size());
        IscsiLogger::instance()->warn("SCSI", buf); return;
    }
    uint32_t listLen = (static_cast<uint32_t>(static_cast<uint8_t>(d[0])) << 24)
                     | (static_cast<uint32_t>(static_cast<uint8_t>(d[1])) << 16)
                     | (static_cast<uint32_t>(static_cast<uint8_t>(d[2])) << 8)
                     |  static_cast<uint32_t>(static_cast<uint8_t>(d[3]));
    uint32_t count = listLen / 8;
    std::string lunStr;
    for (uint32_t i = 0; i < count; ++i) {
        size_t off = 8 + i * 8;
        if (off + 8 > d.size()) break;
        // SAM-2: byte 0 addr method, byte 1 LUN if flat; 64-bit in 4 levels otherwise.
        uint8_t b0 = static_cast<uint8_t>(d[off + 0]);
        uint8_t b1 = static_cast<uint8_t>(d[off + 1]);
        uint64_t lun;
        if ((b0 & 0xC0) == 0x00) {
            lun = b1;
        } else if ((b0 & 0xC0) == 0x40) {
            lun = (static_cast<uint64_t>(b0 & 0x3F) << 8) | b1;
        } else {
            lun = (static_cast<uint64_t>(b0) << 56)
                | (static_cast<uint64_t>(b1) << 48);
            for (int k = 2; k < 8; ++k)
                lun = (lun << 8) | static_cast<uint8_t>(d[off + k]);
        }
        if (!lunStr.empty()) lunStr += ", ";
        char lb[24]; std::snprintf(lb, sizeof(lb), "%llu", (unsigned long long)lun);
        lunStr += lb;
    }
    char buf[256];
    std::snprintf(buf, sizeof(buf),
        "[tag=%u] REPORT LUNS: listLen=%u count=%u LUNs=[%s]",
        taskTag, listLen, count, lunStr.c_str());
    // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
}

static void decodeModeSense(uint32_t taskTag, bool is10, PayloadView d) {
    if (d.size() < (is10 ? 8u : 4u)) {
        char buf[96]; std::snprintf(buf, sizeof(buf),
            "[tag=%u] MODE SENSE(%d) response too short (%zu bytes)",
            taskTag, is10 ? 10 : 6, d.size());
        IscsiLogger::instance()->warn("SCSI", buf); return;
    }
    uint32_t modeDataLen;
    uint8_t mediumType;
    uint8_t deviceSpecific;
    uint16_t blockDescLen;
    size_t pageOffset;
    if (is10) {
        modeDataLen = (static_cast<uint32_t>(static_cast<uint8_t>(d[0])) << 8)
                    |  static_cast<uint32_t>(static_cast<uint8_t>(d[1]));
        mediumType = static_cast<uint8_t>(d[2]);
        deviceSpecific = static_cast<uint8_t>(d[3]);
        blockDescLen = (static_cast<uint16_t>(static_cast<uint8_t>(d[6])) << 8)
                     |  static_cast<uint16_t>(static_cast<uint8_t>(d[7]));
        pageOffset = 8 + blockDescLen;
    } else {
        modeDataLen = static_cast<uint8_t>(d[0]);
        mediumType = static_cast<uint8_t>(d[1]);
        deviceSpecific = static_cast<uint8_t>(d[2]);
        blockDescLen = static_cast<uint8_t>(d[3]);
        pageOffset = 4 + blockDescLen;
    }
    uint8_t wp = (deviceSpecific >> 7) & 0x01;
    uint8_t dpofua = (deviceSpecific >> 4) & 0x01;

    char buf[256];
    std::snprintf(buf, sizeof(buf),
        "[tag=%u] MODE SENSE(%d): modeDataLen=%u mediumType=0x%02x WP=%u DPOFUA=%u blockDescLen=%u",
        taskTag, is10 ? 10 : 6, modeDataLen, mediumType, wp, dpofua, blockDescLen);
    // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);

    // Walk mode pages
    while (pageOffset + 2 <= d.size()) {
        uint8_t pageCode = static_cast<uint8_t>(d[pageOffset]) & 0x3F;
        uint8_t pageLen = static_cast<uint8_t>(d[pageOffset + 1]);
        std::snprintf(buf, sizeof(buf),
            "[tag=%u]   page 0x%02x (%s) len=%u",
            taskTag, pageCode, modePageName(pageCode), pageLen);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        if (pageCode == 0x08 && pageOffset + 3 <= d.size()) {
            // Caching page – pull out WCE/RCD bits
            uint8_t flags = static_cast<uint8_t>(d[pageOffset + 2]);
            uint8_t wce = (flags >> 2) & 0x01;
            uint8_t rcd = flags & 0x01;
            uint8_t disc = (flags >> 4) & 0x01;
            std::snprintf(buf, sizeof(buf),
                "[tag=%u]     Caching: WCE=%u RCD=%u DISC=%u", taskTag, wce, rcd, disc);
            // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        } else if (pageCode == 0x04 && pageOffset + 22 <= d.size()) {
            // Rigid Disk Geometry – cylinders, heads, rotation rate
            uint32_t ncyl = (static_cast<uint32_t>(static_cast<uint8_t>(d[pageOffset + 2])) << 16)
                          | (static_cast<uint32_t>(static_cast<uint8_t>(d[pageOffset + 3])) << 8)
                          |  static_cast<uint32_t>(static_cast<uint8_t>(d[pageOffset + 4]));
            uint8_t nheads = static_cast<uint8_t>(d[pageOffset + 5]);
            uint16_t rpm = (static_cast<uint16_t>(static_cast<uint8_t>(d[pageOffset + 20])) << 8)
                         |  static_cast<uint16_t>(static_cast<uint8_t>(d[pageOffset + 21]));
            std::snprintf(buf, sizeof(buf),
                "[tag=%u]     Geometry: cyl=%u heads=%u RPM=%u",
                taskTag, ncyl, nheads, rpm);
            // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        }
        pageOffset += 2 + pageLen;
        if (pageLen == 0) break; // safety
    }
}

static void decodeRequestSense(uint32_t taskTag, PayloadView d) {
    if (d.size() < 8) {
        char buf[96]; std::snprintf(buf, sizeof(buf),
            "[tag=%u] REQUEST SENSE response too short (%zu bytes)",
            taskTag, d.size());
        IscsiLogger::instance()->warn("SCSI", buf); return;
    }
    uint8_t responseCode = static_cast<uint8_t>(d[0]) & 0x7F;
    uint8_t senseKey = static_cast<uint8_t>(d[2]) & 0x0F;
    uint8_t asc = d.size() > 12 ? static_cast<uint8_t>(d[12]) : 0;
    uint8_t ascq = d.size() > 13 ? static_cast<uint8_t>(d[13]) : 0;
    char buf[160];
    std::snprintf(buf, sizeof(buf),
        "[tag=%u] REQUEST SENSE: respCode=0x%02x senseKey=0x%x ASC=0x%02x ASCQ=0x%02x",
        taskTag, responseCode, senseKey, asc, ascq);
    // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
}

static void logScsiResponseDetails(uint32_t taskTag, const ScsiTaskResult& result,
                                    const ByteArray& cdb,
                                    const uint8_t* readTarget = nullptr,
                                    uint32_t readTargetSize = 0)
{
    uint8_t opcode = cdb.empty() ? 0 : static_cast<uint8_t>(cdb[0]);
    // TEST UNIT READY (0x00) is issued so frequently that its request/response
    // logs drown out everything else.  Skip logging its response entirely.
    if (opcode == 0x00) return;
    const char* name = scsiOpcodeName(opcode);
    const char* statusStr;
    switch (result.status) {
    case 0x00: statusStr = "GOOD"; break;
    case 0x02: statusStr = "CHECK_CONDITION"; break;
    case 0x08: statusStr = "BUSY"; break;
    case 0x18: statusStr = "RESERVATION_CONFLICT"; break;
    case 0x28: statusStr = "TASK_SET_FULL"; break;
    default:   statusStr = "OTHER"; break;
    }

    // Pick whichever payload the session layer actually populated.
    //
    //   - Non-zero-copy path: result.dataIn holds the full response payload.
    //   - Zero-copy path: Data-In bytes already live in readTarget. Keep a
    //     borrowed view over that memory for small control-response decoding;
    //     never materialize a ByteArray copy from the framework IOMD.
    //
    // The slot is still owned by this task at this call site (we haven't
    // acked completion to the DEXT yet), so reading from it is safe.
    PayloadView payload(result.dataIn);
    bool payloadIsZeroCopy = false;
    if (payload.empty() && readTarget && result.readBytesReceived > 0) {
        uint32_t n = std::min(result.readBytesReceived, readTargetSize);
        payload = PayloadView(readTarget, n);
        payloadIsZeroCopy = true;
    }

    char buf[256];

    // One-line summary first.
    if (result.status == 0x00 && result.response == 0) {
        std::snprintf(buf, sizeof(buf), "[tag=%u] %s -> %s dataIn=%zu%s",
            taskTag, name, statusStr, payload.size(),
            payloadIsZeroCopy ? " (zero-copy)" : "");
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
    } else {
        // Decode the full CDB so the warn line names every
        // field (page code, allocLen, LBA, etc.).  Otherwise a failure
        // like "INQUIRY -> CHECK_CONDITION" tells us nothing about
        // *which* INQUIRY (standard vs VPD page X vs Y) failed.
        std::string decoded;
        if (!cdb.empty()) {
            decoded = scsi_decoder::decodeCdb(
                reinterpret_cast<const uint8_t*>(cdb.data()), cdb.size());
        } else {
            decoded = name ? name : "<no CDB>";
        }
        std::snprintf(buf, sizeof(buf), "[tag=%u] %s -> %s response=%u",
            taskTag, decoded.c_str(), statusStr, result.response);
        std::string msg = buf;
        if (result.senseData.size() >= 14) {
            uint8_t senseKey = static_cast<uint8_t>(result.senseData[2]) & 0x0F;
            uint8_t asc = static_cast<uint8_t>(result.senseData[12]);
            uint8_t ascq = static_cast<uint8_t>(result.senseData[13]);
            char sbuf[48];
            std::snprintf(sbuf, sizeof(sbuf), " sense=%02x/%02x/%02x", senseKey, asc, ascq);
            msg += sbuf;
        }
        IscsiLogger::instance()->warn("SCSI", msg);
    }

    // On non-GOOD status we do not try to decode the payload.
    if (result.status != 0x00 || result.response != 0) return;

    // Opcode-specific decoding of the dataIn payload.  READ/WRITE user-data
    // is deliberately NOT dumped here.  Uses a borrowed PayloadView so
    // zero-copy responses are decoded without copying bytes out of the DEXT
    // slot.
    const PayloadView d = payload;
    switch (opcode) {
    case 0x12: { // INQUIRY
        bool evpd = cdb.size() > 1 && (static_cast<uint8_t>(cdb[1]) & 0x01);
        uint8_t page = cdb.size() > 2 ? static_cast<uint8_t>(cdb[2]) : 0;
        if (evpd) {
            decodeVpd(taskTag, page, d);
        } else {
            decodeInquiryStandard(taskTag, d);
        }
        break;
    }
    case 0x25: // READ CAPACITY(10)
        decodeReadCapacity10(taskTag, d);
        break;
    case 0x9E: { // SERVICE ACTION IN (16) — we only decode SA=0x10 READ CAPACITY(16)
        uint8_t sa = cdb.size() > 1 ? (static_cast<uint8_t>(cdb[1]) & 0x1F) : 0;
        if (sa == 0x10) decodeReadCapacity16(taskTag, d);
        else {
            std::snprintf(buf, sizeof(buf),
                "[tag=%u] SERVICE ACTION IN(16) SA=0x%02x: %zu bytes (decoder not implemented)",
                taskTag, sa, d.size());
            // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        }
        break;
    }
    case 0xA0: // REPORT LUNS
        decodeReportLuns(taskTag, d);
        break;
    case 0x1A: // MODE SENSE(6)
        decodeModeSense(taskTag, false, d);
        break;
    case 0x5A: // MODE SENSE(10)
        decodeModeSense(taskTag, true, d);
        break;
    case 0x03: // REQUEST SENSE
        decodeRequestSense(taskTag, d);
        break;
    case 0x00: // TEST UNIT READY
    case 0x1B: // START STOP UNIT
    case 0x1E: // PREVENT ALLOW MEDIUM REMOVAL
    case 0x35: // SYNCHRONIZE CACHE(10)
    case 0x91: // SYNCHRONIZE CACHE(16)
    case 0x41: // WRITE SAME(10)
    case 0x93: // WRITE SAME(16)
    case 0x42: // UNMAP
    case 0x2F: // VERIFY(10)
    case 0x15: // MODE SELECT(6)
    case 0x55: // MODE SELECT(10)
        // Status-only commands — no additional decode.
        break;
    case 0x08: case 0x28: case 0xA8: case 0x88: // READ(6/10/12/16)
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] %s dataIn=%u bytes (payload NOT logged)",
            taskTag, name, result.readBytesReceived);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    case 0x0A: case 0x2A: case 0xAA: case 0x8A: // WRITE(6/10/12/16)
        std::snprintf(buf, sizeof(buf),
            "[tag=%u] %s completed (payload NOT logged)", taskTag, name);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        break;
    default:
        if (!d.empty()) {
            std::snprintf(buf, sizeof(buf),
                "[tag=%u] %s dataIn=%zu bytes (decoder not implemented for opcode 0x%02x)",
                taskTag, name, d.size(), opcode);
            // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        }
        break;
    }
}
#endif

SessionContext::SessionContext()
    : m_cmdRunning(false),
      m_ioRunning(false),
      m_connectionActive(false),
      m_stopped(false) {}

SessionContext::~SessionContext() {
    stop();
}

void SessionContext::start() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_session) {
        return;
    }

    createCmdThread();
}

void SessionContext::activate() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_session || m_stopped.load(std::memory_order_acquire)) {
            return;
        }
        const SessionState state = m_session->state();
        if (state != SessionState::LoggedOut && state != SessionState::Failed) {
            // Logged in or a login is already running on the current
            // connection: nothing to do, and the I/O thread must stay.
            return;
        }
    }

    // Re-login after the connection dropped.  ioLoop() returns when the
    // socket fails, but m_ioRunning stays true until destroyIoThread(), so
    // createIoThread() below would keep the dead thread and the new login
    // would go out on a closed socket.  Retire the old thread first.  Done
    // without m_mutex: a thread still inside readPdu() can need m_mutex in
    // the Data-In target callback before it notices the disconnect.
    if (m_ioThread.joinable()) {
        destroyIoThread();
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_session || m_stopped.load(std::memory_order_acquire)) {
        return;
    }

    wireSignals();

    postToCmd([this]() {
        if (!m_session) {
            return;
        }
        m_session->initNopTimer();
        m_session->login();
    });

    createIoThread();
}

void SessionContext::stop() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopped.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
    }

#ifdef __APPLE__
    removeDextBridge();
#endif

    destroyIoThread();

    {
        IscsiSession* session = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            session = m_session.get();
        }
        if (session) {
            // Do not rely on CMD queue progress during shutdown: complete
            // all in-flight tasks immediately with an abort reason.
            session->abortPendingCommands("I/O aborted: session context stopping");
            session->shutdownNopTimer();
        }
    }

    m_recoveryCv.notify_all();
    if (m_recoveryThread.joinable()) {
        m_recoveryThread.join();
    }

    m_cmdRunning.store(false, std::memory_order_release);
    m_cmdCv.notify_all();
    if (m_cmdThread.joinable()) {
        m_cmdThread.join();
    }

#ifdef __APPLE__
    {
        std::lock_guard<std::mutex> lock(m_dextTaskMutex);
        m_parkedDextTasks.clear();      // the driver drains them on close
    }
#endif

    std::lock_guard<std::mutex> lock(m_mutex);
    m_session.reset();
}

void SessionContext::scheduleReconnect(int delaySec) {
    // Called from the CMD or I/O thread; never joins the calling thread.
    if (m_recoveryThread.joinable() &&
        m_recoveryThread.get_id() != std::this_thread::get_id()) {
        m_recoveryThread.join();
    }
    if (m_recoveryThread.joinable()) {
        m_recoveryThread.detach();
    }
    IscsiLogger::instance()->info("Session",
        "Reconnecting in " + std::to_string(delaySec) + " s");
    m_recoveryThread = std::thread([this, delaySec]() {
        {
            std::unique_lock<std::mutex> lock(m_recoveryMutex);
            m_recoveryCv.wait_for(lock, std::chrono::seconds(delaySec), [this]() {
                return m_stopped.load(std::memory_order_acquire);
            });
        }
        if (m_stopped.load(std::memory_order_acquire)) {
            return;
        }
        postToCmd([this]() {
            if (!m_stopped.load(std::memory_order_acquire)) {
                reconnect();
            }
        });
    });
}

#ifdef __APPLE__
void SessionContext::replayParkedDextTasks() {
    std::vector<DextTaskRequest> tasks;
    {
        std::lock_guard<std::mutex> lock(m_dextTaskMutex);
        tasks.swap(m_parkedDextTasks);
    }
    if (!tasks.empty()) {
        IscsiLogger::instance()->info("DEXT",
            "Replaying " + std::to_string(tasks.size()) + " task(s) held during session recovery");
    }
    for (const auto& t : tasks) {
        onDextTaskRequested(t);
    }
}

void SessionContext::failParkedDextTasks(const char* reason) {
    std::vector<DextTaskRequest> tasks;
    DextBridge* bridge = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_dextTaskMutex);
        tasks.swap(m_parkedDextTasks);
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        bridge = m_dextBridge;
    }
    if (tasks.empty() || !bridge) {
        return;
    }
    IscsiLogger::instance()->warn("DEXT",
        "Failing " + std::to_string(tasks.size()) + " held task(s): " + reason);
    for (const auto& t : tasks) {
        bridge->completeScsiCmd(t.taskTag, kCetusISCSIDextTaskFailed, {}, 0);
    }
}
#endif

void SessionContext::reconnect() {
    // -----------------------------------------------------------------
    // reconnect() drops the current I/O thread (which closes the TCP
    // socket) and brings up a new one.  The new ioLoop() snapshots the
    // session's target info at the top — so if the caller has already
    // updated m_targetInfo (e.g. login redirection) the new connection
    // goes to the new portal.
    //
    // After the new I/O thread is up we post a fresh login() to the CMD
    // thread.  This is the piece that was missing in the old
    // implementation: simply cycling the I/O thread brought the socket
    // back but never re-entered the login state machine, so the session
    // stayed LoggedOut forever.  Posting login() here means that once
    // the new TCP socket is Connected, onConnectionStateChanged() will
    // see m_loginInProgress==true and drive sendSecurityNegotiation()
    // automatically — mirroring the activate() path.
    //
    // The session layer has already called requestSessionReconnect()
    // which set the state back to LoggedOut and cleared
    // m_loginInProgress, so login() will not short-circuit.
    // -----------------------------------------------------------------
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopped.load(std::memory_order_acquire) || !m_session) {
            return;
        }
        destroyIoThread();
        createIoThread();
    }

    postToCmd([this]() {
        if (m_session && !m_stopped.load(std::memory_order_acquire)) {
            m_session->login();
        }
    });
}

IscsiSession* SessionContext::session() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_session.get();
}

bool SessionContext::isLoggedIn() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_session && m_session->state() == SessionState::LoggedIn;
}

bool SessionContext::isConnectionActive() const {
    return m_connectionActive.load(std::memory_order_acquire);
}

#ifdef __APPLE__
void SessionContext::setDextBridge(DextBridge* bridge) {
    if (!bridge) {
        removeDextBridge();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_dextBridge == bridge) {
            return;
        }
    }

    removeDextBridge();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_dextBridge = bridge;
    }

    m_dextRemoving.store(false, std::memory_order_release);

    bridge->setTaskRequestedCallback([this](const DextTaskRequest& request) {
        onDextTaskRequested(request);
    });
    bridge->setTaskMgmtRequestedCallback([this](const DextTaskMgmtRequest& request) {
        onDextTaskMgmtRequested(request);
    });
    bridge->setErrorCallback([this](const std::string& error) {
        ErrorCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_errorCallback;
        }
        if (callback) {
            callback(error);
        }
    });
}

DextBridge* SessionContext::dextBridge() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_dextBridge;
}

void SessionContext::removeDextBridge() {
    {
        std::unique_lock<std::mutex> lock(m_dextTaskMutex);
        if (m_dextRemoving.load(std::memory_order_acquire)) {
            m_dextTaskCv.wait(lock, [this]() {
                return !m_dextRemoving.load(std::memory_order_acquire);
            });
            return;
        }
        m_dextRemoving.store(true, std::memory_order_release);
    }

    DextBridge* bridge = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        bridge = m_dextBridge;
    }

    if (!bridge) {
        std::lock_guard<std::mutex> lock(m_dextTaskMutex);
        m_dextRemoving.store(false, std::memory_order_release);
        m_dextTaskCv.notify_all();
        return;
    }

    bridge->setTaskRequestedCallback({});
    bridge->setTaskMgmtRequestedCallback({});
    bridge->setErrorCallback({});

    {
        IscsiConnection* io = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            io = m_ioWorker.get();
        }
        if (io) {
            io->disconnect();
        }
    }

    // Force immediate task completion for in-flight commands even if the CMD
    // thread is busy or shutting down. Session internals are mutex-protected.
    {
        IscsiSession* session = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            session = m_session.get();
        }
        if (session) {
            session->onConnectionStateChanged(ConnectionState::Disconnected);
            session->abortPendingCommands("I/O aborted: driver/target disconnected");
        }
    }

    {
        std::unique_lock<std::mutex> lock(m_dextTaskMutex);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (m_inflightDextTasks > 0) {
            if (m_dextTaskCv.wait_until(lock, deadline) == std::cv_status::timeout) {
                char buf[192];
                std::snprintf(buf, sizeof(buf),
                    "[DEXT] Timed out waiting for %zu in-flight task(s) during bridge removal; "
                    "forcing detach — DEXT drainPendingTasks will complete kernel tasks",
                    m_inflightDextTasks);
                IscsiLogger::instance()->warn("DEXT", buf);
                m_inflightDextTasks = 0;
                break;
            }
        }
    }

    // Second abort pass: the CMD thread may have processed queued DEXT
    // tasks (from the low-priority queue) between the first abort above
    // and now, creating NEW pending iSCSI tasks that the first abort
    // didn't cover.  This pass catches those stragglers and completes
    // them immediately while the bridge is still alive.
    {
        IscsiSession* session = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            session = m_session.get();
        }
        if (session) {
            session->abortPendingCommands("I/O aborted: final bridge removal sweep");
        }
    }

    // Flush any async completions enqueued by the second abort pass
    // before tearing down the bridge.
    bridge->flushAsyncCompletions();

    // Null out m_dextBridge BEFORE disconnectFromDriver so that any
    // CMD-queue lambdas still referencing bridgeAtDispatch will see a
    // mismatch in completeIfActive and gracefully skip completion.
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_dextBridge == bridge) {
            m_dextBridge = nullptr;
        }
    }

    // disconnectFromDriver() sends kCetusISCSIDextClose to the DEXT, which
    // triggers drainPendingTasks() in the kernel — completing all
    // remaining kernel-side pending tasks with failure.  This is the
    // safety net that guarantees no SCSI task hangs after disconnect.
    bridge->disconnectFromDriver();
    delete bridge;

    {
        std::lock_guard<std::mutex> lock(m_dextTaskMutex);
        m_dextRemoving.store(false, std::memory_order_release);
        m_dextTaskCv.notify_all();
    }
}
#endif

void SessionContext::setLoginSucceededCallback(LoginSucceededCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_loginSucceededCallback = std::move(callback);
}

void SessionContext::setLoginFailedCallback(LoginFailedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_loginFailedCallback = std::move(callback);
}

void SessionContext::setLogoutCompletedCallback(LogoutCompletedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_logoutCompletedCallback = std::move(callback);
}

void SessionContext::setStateChangedCallback(StateChangedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stateChangedCallback = std::move(callback);
}

void SessionContext::setErrorCallback(ErrorCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_errorCallback = std::move(callback);
}

void SessionContext::createCmdThread() {
    m_session = std::make_unique<IscsiSession>();

    m_cmdRunning.store(true, std::memory_order_release);
    m_cmdThread = std::thread(&SessionContext::commandLoop, this);

    IscsiLogger::instance()->info("Session", "Initiator CMD thread created");
}

void SessionContext::createIoThread() {
    if (m_ioRunning.load(std::memory_order_acquire)) {
        return;
    }

    m_ioWorker = std::make_unique<IscsiConnection>();

    /*
     * RULE 1 zero-copy wiring.
     *
     * Install the Data-In direct-recv callback on the connection so
     * every Data-In PDU's data segment lands straight into the
     * framework-provided IOMD mapping (per-task readTarget + offset).
     * No intermediate ByteArray, no PDU-internal data storage, no
     * memcpy from network buffer to IOMD — the bytes go from kernel
     * TCP buffer to the IOMD pages in one read.
     *
     * The callback captures `this` (SessionContext) — the connection
     * is owned here and will be destroyed before SessionContext is,
     * so the capture cannot dangle.  The session pointer is grabbed
     * under m_mutex to avoid a torn read against a concurrent
     * removeDextBridge.
     */
    m_ioWorker->setDataInTargetCallback(
        [this](uint32_t taskTag, uint32_t bufferOffset,
               uint32_t dataLen, uint32_t* outRemainingCapacity) -> uint8_t * {
            IscsiSession* session = nullptr;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                session = m_session.get();
            }
            if (!session) {
                if (outRemainingCapacity) *outRemainingCapacity = 0;
                return nullptr;
            }
            return session->lookupReadTargetForDataIn(
                taskTag, bufferOffset, dataLen, outRemainingCapacity);
        });

    m_ioRunning.store(true, std::memory_order_release);
    m_ioThread = std::thread(&SessionContext::ioLoop, this);

    IscsiLogger::instance()->info("Session", "Initiator I/O thread created");
}

void SessionContext::destroyIoThread() {
    m_ioRunning.store(false, std::memory_order_release);
    m_connectionActive.store(false, std::memory_order_release);

    if (m_ioWorker) {
        m_ioWorker->disconnect();
    }

    if (m_ioThread.joinable()) {
        m_ioThread.join();
    }

    m_ioWorker.reset();

    IscsiLogger::instance()->info("Session", "Initiator I/O thread destroyed");
}

void SessionContext::wireSignals() {
    if (!m_session) {
        return;
    }

    m_session->setStateChangedCallback([this](SessionState state) {
#ifdef __APPLE__
        if (state == SessionState::LoggedIn) {
            postToCmd([this]() { replayParkedDextTasks(); });
        } else if (state == SessionState::LoggedOut && m_session && !m_session->isRecovering()) {
            postToCmd([this]() { failParkedDextTasks("session not logged in"); });
        }
#endif
        StateChangedCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_stateChangedCallback;
        }
        if (callback) {
            callback(state);
        }
    });

    m_session->setLoginSucceededCallback([this]() {
        LoginSucceededCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_loginSucceededCallback;
        }
        if (callback) {
            callback();
        }
    });

    m_session->setLoginFailedCallback([this](const std::string& reason) {
        LoginFailedCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_loginFailedCallback;
        }
        if (callback) {
            callback(reason);
        }
    });

    m_session->setLogoutCompletedCallback([this]() {
        LogoutCompletedCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_logoutCompletedCallback;
        }
        if (callback) {
            callback();
        }
    });

    m_session->setErrorCallback([this](const std::string& error) {
        ErrorCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_errorCallback;
        }
        if (callback) {
            callback(error);
        }
    });

    // IMPORTANT: Do NOT hold m_mutex while calling sendPdu/disconnect/setDigests.
    // IscsiConnection's read (on the I/O thread) and write (from CMD thread) are
    // already thread-safe (readPdu is unsynchronised, sendPdu uses its own
    // m_sendMutex).  Holding m_mutex here would deadlock against the I/O read
    // loop which formerly acquired m_mutex around the blocking readPdu() call.
    // We briefly lock only to snapshot the raw pointer, then call outside the lock.

    m_session->setSendPduRequestedCallback([this](const IscsiPdu& pdu) {
        IscsiConnection* io = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            io = m_ioWorker.get();
        }
        if (!io) {
            postToCmd([this]() {
                if (m_session) {
                    m_session->onConnectionError("I/O transport unavailable");
                }
            });
            return;
        }
        std::string error;
        if (!io->sendPdu(pdu, &error) && !error.empty()) {
            postToCmd([this, error]() {
                if (m_session) {
                    m_session->onConnectionError(error);
                }
            });
        }
    });

    m_session->setDigestNegotiatedCallback([this](bool headerDigest, bool dataDigest) {
        IscsiConnection* io = nullptr;
        int erl = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            io = m_ioWorker.get();
            if (m_session) {
                erl = m_session->errorRecoveryLevel();
            }
        }
        if (io) {
            io->setDigests(headerDigest, dataDigest);
            // The digest callback fires right after operational
            // negotiation, which is where ErrorRecoveryLevel gets its
            // final value too.  Push the ERL into the connection now so
            // readPdu() knows whether to tag digest mismatches as
            // [recoverable] or fatal.
            io->setErrorRecoveryLevel(erl);
        }
    });

    m_session->setDisconnectRequestedCallback([this]() {
        IscsiConnection* io = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            io = m_ioWorker.get();
        }
        if (io) {
            io->disconnect();
        }
    });

    // -----------------------------------------------------------------
    // ReconnectRequested — fired by the session for:
    //   • Login redirection (Login Response status class 0x01)
    //   • ERL>=1 recoverable digest mismatch
    //   • Async Event 2/3/4 and R2T gap at ERL>=2
    //
    // We MUST NOT call SessionContext::reconnect() synchronously from the
    // callback context — the callback runs on the CMD thread inside a PDU
    // handler, and reconnect() would try to join the I/O thread (which is
    // reading on the same socket we're about to close).  Post the actual
    // reconnect work so it runs at CMD-thread top-of-loop granularity
    // without re-entering anything.
    //
    // If a non-empty host is supplied it's a redirect — the session has
    // already updated its targetInfo, so the new ioLoop() will pick up
    // the new portal from the session snapshot automatically.
    // -----------------------------------------------------------------
    m_session->setReconnectRequestedCallback(
        [this](const std::string& host, uint16_t port) {
            (void)host; (void)port;  // already applied to session targetInfo
            const bool recovering = m_session && m_session->isRecovering();
            if (recovering) {
                scheduleReconnect(m_session->recoveryIntervalSec());
                return;
            }
            postToCmd([this]() {
                if (m_stopped.load(std::memory_order_acquire)) {
                    return;
                }
                reconnect();
            });
        });

    // Target-requested logout is handled entirely inside the session
    // (handleAsyncMessage calls logout() directly); we just forward the
    // notification to the upper-layer error/state callback so UI can log.
    m_session->setTargetRequestedLogoutCallback([this]() {
        ErrorCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_errorCallback;
        }
        if (callback) {
            callback("Target requested session logout (Async Event 1)");
        }
    });
}

bool SessionContext::postToCmd(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lock(m_cmdMutex);
        if (!m_cmdRunning.load(std::memory_order_acquire)) {
            return false;
        }
        try {
            m_cmdHighQueue.push_back(std::move(fn));
        } catch (const std::exception& ex) {
            IscsiLogger::instance()->error("Session",
                std::string("Failed to enqueue CMD work item: ") + ex.what());
            return false;
        } catch (...) {
            IscsiLogger::instance()->error("Session",
                "Failed to enqueue CMD work item");
            return false;
        }
    }
    m_cmdCv.notify_one();
    return true;
}

bool SessionContext::postTaskToCmd(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lock(m_cmdMutex);
        if (!m_cmdRunning.load(std::memory_order_acquire)) {
            return false;
        }
        if (m_cmdLowQueue.size() >= kMaxCmdLowQueueDepth) {
            return false;
        }
        try {
            m_cmdLowQueue.push_back(std::move(fn));
        } catch (const std::exception& ex) {
            IscsiLogger::instance()->error("Session",
                std::string("Failed to enqueue low-priority CMD item: ") + ex.what());
            return false;
        } catch (...) {
            IscsiLogger::instance()->error("Session",
                "Failed to enqueue low-priority CMD item");
            return false;
        }
    }
    m_cmdCv.notify_one();
    return true;
}

void SessionContext::commandLoop() {
    // Processing strategy:
    //   High queue = PDU responses from the I/O thread.  These MUST be
    //     processed with priority because they carry StatSN/MaxCmdSN updates
    //     that open the CmdSN window for new commands.
    //   Low queue  = DEXT task submissions from the polling thread.  These
    //     are new SCSI commands that consume the CmdSN window.
    //
    // On each iteration we drain ALL pending high-queue items first, then
    // process up to kLowQueueBatchSize low-queue items.  This ensures PDU
    // responses are never blocked behind a burst of DEXT task submissions —
    // the primary cause of CmdSN window stalls.
    constexpr size_t kLowQueueBatchSize = 8;

    // Main processing loop — runs until m_cmdRunning is cleared AND queues
    // are empty.  This guarantees that every item posted to the CMD queues
    // (including DEXT task lambdas with releaseTask callbacks) is executed
    // before the thread exits, preventing in-flight DEXT task counter leaks.
    for (;;) {
        // Collect a batch of work items under the lock, then execute outside.
        std::deque<std::function<void()>> batch;
        {
            std::unique_lock<std::mutex> lock(m_cmdMutex);
            m_cmdCv.wait(lock, [this]() {
                return !m_cmdRunning.load(std::memory_order_acquire)
                    || !m_cmdHighQueue.empty()
                    || !m_cmdLowQueue.empty();
            });

            if (m_cmdHighQueue.empty() && m_cmdLowQueue.empty()) {
                if (!m_cmdRunning.load(std::memory_order_acquire)) {
                    break;  // Shutdown requested and both queues drained.
                }
                continue;   // Spurious wake-up.
            }

            // Drain all high-priority items (PDU responses) first.
            while (!m_cmdHighQueue.empty()) {
                batch.push_back(std::move(m_cmdHighQueue.front()));
                m_cmdHighQueue.pop_front();
            }

            // Then take up to kLowQueueBatchSize low-priority items
            // (DEXT task submissions).
            for (size_t i = 0; i < kLowQueueBatchSize && !m_cmdLowQueue.empty(); ++i) {
                batch.push_back(std::move(m_cmdLowQueue.front()));
                m_cmdLowQueue.pop_front();
            }
        }

        for (auto& fn : batch) {
            try {
                if (fn) {
                    fn();
                }
            } catch (const std::exception& ex) {
                IscsiLogger::instance()->error("Session",
                    std::string("CMD loop exception: ") + ex.what());
            } catch (...) {
                IscsiLogger::instance()->error("Session", "CMD loop exception");
            }
        }
    }
}

void SessionContext::ioLoop() {
    // Snapshot target info and I/O worker pointer under lock, then release.
    // The I/O worker is guaranteed alive for the duration of this thread
    // (destroyIoThread joins this thread before resetting m_ioWorker).
    IscsiTargetInfo info;
    IscsiConnection* io = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_session || !m_ioWorker) {
            return;
        }
        info = m_session->targetInfo();
        io = m_ioWorker.get();
    }

    // TCP connect is blocking — must NOT hold m_mutex, otherwise the CMD
    // thread cannot send PDUs (its send callback also needs m_mutex).
    std::string error;
    if (!io->connectToHost(info.portalAddress, info.portalPort, &error)) {
        IscsiLogger::instance()->error("Connection",
            "Failed to connect to " + info.portalAddress + ":" + std::to_string(info.portalPort) +
            " - " + error);
        postToCmd([this, error]() {
            if (m_session) {
                m_session->onConnectionError(error.empty() ? "Connection failed" : error);
                m_session->onConnectionStateChanged(ConnectionState::ConnError);
            }
        });
        return;
    }

    m_connectionActive.store(true, std::memory_order_release);
    postToCmd([this]() {
        if (m_session) {
            m_session->onConnectionStateChanged(ConnectionState::Connected);
        }
    });

    // Read loop — must NOT hold m_mutex during blocking readPdu().
    // IscsiConnection supports concurrent read (I/O thread) and write
    // (CMD thread via sendPdu callback) because readPdu() is lock-free
    // and sendPdu() uses its own m_sendMutex.
    while (m_ioRunning.load(std::memory_order_acquire)) {
        IscsiPdu pdu;
        std::string readError;

        bool ok = io->readPdu(pdu, &readError);

        if (!ok) {
            if (m_ioRunning.load(std::memory_order_acquire)) {
                postToCmd([this, readError]() {
                    if (m_session) {
                        if (!readError.empty()) {
                            m_session->onConnectionError(readError);
                        }
                        m_session->onConnectionStateChanged(ConnectionState::Disconnected);
                    }
                });
            }
            break;
        }

        postToCmd([this, pdu]() {
            if (m_session) {
                m_session->onPduReceived(pdu);
            }
        });
    }

    m_connectionActive.store(false, std::memory_order_release);
}

#ifdef __APPLE__
void SessionContext::onDextTaskMgmtRequested(const DextTaskMgmtRequest& request) {
    DextBridge* bridgeAtDispatch = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        bridgeAtDispatch = m_dextBridge;
    }
    // On the command thread, after any command the driver submitted
    // before this request.
    postToCmd([this, request, bridgeAtDispatch]() {
        auto reply = [this, bridgeAtDispatch, mgmtTag = request.mgmtTag](uint8_t response) {
            DextBridge* bridge = nullptr;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                bridge = m_dextBridge;
            }
            if (bridge && bridge == bridgeAtDispatch) {
                bridge->completeTaskMgmt(mgmtTag, response);
            }
        };
        {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] task management request %u: function=%u lun=%llu ref=%u",
                request.mgmtTag, request.function,
                static_cast<unsigned long long>(request.lun), request.refTaskTag);
            IscsiLogger::instance()->info("DEXT", buf);
        }
        if (!m_session) {
            reply(IscsiSession::kTaskMgmtNoResponse);
            return;
        }
        uint32_t itt = 0;
        if (request.function == kCetusISCSIDextTaskMgmtAbortTask) {
            std::lock_guard<std::mutex> lock(m_dextTaskMutex);
            auto it = m_dextTagToItt.find(request.refTaskTag);
            if (it == m_dextTagToItt.end()) {
                reply(0x01);   // TASK DOES NOT EXIST: already completed
                return;
            }
            itt = it->second;
        }
        m_session->requestTaskManagement(request.function, request.lun, itt, reply);
    });
}

void SessionContext::onDextTaskRequested(const DextTaskRequest& request) {
    auto failTaskOnBridge = [this](DextBridge* bridge, uint32_t taskTag, const char* reason) {
        if (!bridge) {
            return;
        }

        // Always attempt to complete the task back to the kernel, even
        // during bridge removal.  The bridge connection is still live
        // until disconnectFromDriver() runs, so completeScsiCmd() can
        // succeed and give upper layers an immediate failure rather than
        // waiting for drainPendingTasks() inside the DEXT's Close path.
        const bool delivered = bridge->completeScsiCmd(taskTag, kCetusISCSIDextTaskFailed, {}, 0);
        if (delivered) {
            return;
        }

        // completeTask failed — during bridge removal this is expected
        // because the connection may already have been closed.  The DEXT
        // kernel Close/Stop path will drain remaining tasks.
        if (m_dextRemoving.load(std::memory_order_acquire)) {
            char buf[176];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] Task %u fail-complete not delivered during removal (%s); "
                "DEXT drainPendingTasks will handle",
                taskTag, reason ? reason : "unknown");
            IscsiLogger::instance()->debug("DEXT", buf);
            return;
        }

        /*
         * Cascade containment.
         *
         * If a single completeScsiCmd() Mach-IPC failure here
         * triggered removeDextBridge(), that would invalidate the
         * user-client for all *other* in-flight tasks — each of which
         * would then hit kIOReturnBadArgument on its own completion
         * attempt and hit this same path, producing an N-way teardown
         * cascade that kills the whole session.
         *
         * So a per-task IPC failure is logged but treated as
         * non-terminal.  The DEXT's drainPendingTasks path inside its
         * Close/Stop handler will still settle any tasks whose completion
         * genuinely did not reach the kernel, so correctness is
         * preserved.  Truly dead connections (physical disappearance of
         * the service, IOUserClient invalidation) will surface through
         * other channels (TCP teardown, explicit logout, subsequent
         * callMethod() returning kIOReturnNotOpen) — we do not
         * amplify a single Mach blip into a whole-session event.
         */
        char buf[192];
        std::snprintf(buf, sizeof(buf),
            "[DEXT] Failed to deliver immediate failure for task %u (%s); "
            "logging + continuing (no cascade teardown)",
            taskTag, reason ? reason : "unknown");
        IscsiLogger::instance()->warn("DEXT", buf);
    };

    auto releaseTask = [this]() {
        {
            std::lock_guard<std::mutex> lock(m_dextTaskMutex);
            if (m_inflightDextTasks > 0) {
                --m_inflightDextTasks;
            }
        }
        m_dextTaskCv.notify_all();
    };

    bool rejectForRemoval = false;
    {
        std::lock_guard<std::mutex> lock(m_dextTaskMutex);
        if (m_dextRemoving.load(std::memory_order_acquire)) {
            rejectForRemoval = true;
        } else {
            ++m_inflightDextTasks;
        }
    }

    if (rejectForRemoval) {
        // Task was consumed from the DEXT ring but we are shutting down.
        // Try to complete it back immediately so the SCSI framework does
        // not have to wait for the DEXT Close/Stop drainPendingTasks path.
        DextBridge* bridge = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            bridge = m_dextBridge;
        }
        if (bridge) {
            const bool delivered =
                bridge->completeScsiCmd(request.taskTag, kCetusISCSIDextTaskFailed, {}, 0);
            char buf[176];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] Task %u rejected during bridge removal — immediate fail-complete %s",
                request.taskTag, delivered ? "delivered" : "not delivered (DEXT will drain)");
            IscsiLogger::instance()->debug("DEXT", buf);
        } else {
            char buf[144];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] Task %u rejected during bridge removal — bridge null (DEXT will drain)",
                request.taskTag);
            IscsiLogger::instance()->debug("DEXT", buf);
        }
        return;
    }

    DextBridge* bridgeAtDispatch = nullptr;
    try {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            bridgeAtDispatch = m_dextBridge;
        }

        if (!bridgeAtDispatch) {
            // Bridge was torn down between our m_inflightDextTasks increment
            // and this point.  Cannot complete the task back to the kernel
            // without a bridge connection.  The DEXT kernel Close/Stop path
            // will drain this task via drainPendingTasks().
            char buf[144];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] Task %u — bridge null at dispatch, DEXT will drain",
                request.taskTag);
            IscsiLogger::instance()->warn("DEXT", buf);
            releaseTask();
            return;
        }

        if (!isLoggedIn()) {
            IscsiSession* s = session();
            if (s && s->isRecovering()) {
                // Held until the session is back (or recovery gives up).
                {
                    std::lock_guard<std::mutex> lock(m_dextTaskMutex);
                    m_parkedDextTasks.push_back(request);
                }
                releaseTask();
                return;
            }
            {
                char buf[128];
                std::snprintf(buf, sizeof(buf), "[DEXT] Task %u rejected — session not logged in",
                    request.taskTag);
                IscsiLogger::instance()->warn("DEXT", buf);
            }
            failTaskOnBridge(bridgeAtDispatch, request.taskTag, "session not logged in");
            releaseTask();
            return;
        }

        const bool isRead = request.dataDirection == kCetusISCSIDextDataRead;
        const bool isWrite = request.dataDirection == kCetusISCSIDextDataWrite;

        // LUN validity is the target's decision, not ours.  IscsiSession encodes
        // the 64-bit LUN via SAM-2 (encodeLunSAM2) and the target responds with
        // CHECK CONDITION / LOGICAL UNIT NOT SUPPORTED if the LUN is absent.
        // Historically we rejected lun > 1 here as a belt-and-braces guard, but
        // that contradicted the multi-LUN design and prevented mounting higher
        // LUNs on targets that advertised them via REPORT LUNS.

        const uint32_t taskTag = request.taskTag;
        const uint64_t lun = request.lun;
        const uint32_t transferLength = request.transferLength;
        const ByteArray cdb = request.cdb;
        /*
         * RULE 1: WRITE payload is referenced by non-owning pointer
         * directly into the bridge's framework-provided IOMD mapping
         * (slotReadPtr).  No ByteArray copy.  Resolved below in the
         * isWrite branch.
         */
        const uint8_t* writeSource = nullptr;
        uint32_t writeSourceSize = 0;

        // Log detailed SCSI command info (mirrors target's handleScsiCommand logging)
        logScsiCommandDetails(cdb, lun, taskTag, transferLength, isRead, isWrite);

        // Derive opcode once — used both by the TUR filter on the CDB hex dump
        // below and by the completion-log filters further down.
        const uint8_t opcode = cdb.empty() ? 0 : static_cast<uint8_t>(cdb[0]);

        // Log CDB hex dump for debugging (skip TEST UNIT READY — too frequent).
        if (opcode != 0x00) {
            std::string hexStr;
            int dumpLen = std::min<int>(16, static_cast<int>(cdb.size()));
            for (int i = 0; i < dumpLen; i++) {
                if (i > 0) hexStr += ' ';
                char hbuf[4];
                std::snprintf(hbuf, sizeof(hbuf), "%02X", static_cast<uint8_t>(cdb[i]));
                hexStr += hbuf;
            }
            char buf[256];
            std::snprintf(buf, sizeof(buf), "[DEXT] Task %u CDB[%zu]: %s",
                taskTag, cdb.size(), hexStr.c_str());
            // [hot-path silenced] IscsiLogger::instance()->info("DEXT", buf);
        }

    /*
     * Helper: format the full SCSI context for a rejection log line —
     * decoded CDB, target/lun, direction, transferLength, slotIndex,
     * timeout, and CDB hex bytes.  Inline-defined here as a lambda so
     * we don't pollute the file with a top-level helper just for
     * three call sites.
     */
    auto formatRejectionContext = [&]() -> std::string {
        char hex[64] = {0};
        size_t off = 0;
        for (size_t i = 0; i < cdb.size() && off + 3 < sizeof(hex); i++) {
            int n = std::snprintf(hex + off, sizeof(hex) - off,
                                  "%02X%s",
                                  (unsigned)(uint8_t)cdb[i],
                                  i + 1 == cdb.size() ? "" : " ");
            if (n <= 0) break;
            off += (size_t)n;
        }
        std::string decoded = cdb.empty()
            ? std::string("(no CDB)")
            : scsi_decoder::decodeCdb(reinterpret_cast<const uint8_t*>(cdb.data()),
                                      static_cast<uint8_t>(cdb.size()));
        const char* dirStr = isRead ? "READ" : (isWrite ? "WRITE" : "NONE");
        char ctx[512];
        std::snprintf(ctx, sizeof(ctx),
            "tag=%u target=%u lun=%llu dir=%s xferLen=%u slotIdx=%u timeoutMs=%u "
            "cdb=[%s] decoded=\"%s\"",
            (unsigned)taskTag,
            (unsigned)request.targetId,
            (unsigned long long)lun,
            dirStr,
            (unsigned)transferLength,
            (unsigned)request.dataSlotIndex,
            (unsigned)request.timeoutMs,
            hex, decoded.c_str());
        return std::string(ctx);
    };

    if (isWrite && request.transferLength > 0) {
        /*
         * slotSize() returns the actual
         * per-task mapping size (or the VHBA-advertised 16 MiB cap if
         * the mapping has not been acquired yet).  So
         * transferLength cannot structurally exceed the VHBA limit, so
         * this check is effectively a belt-and-braces assert.
         */
        const uint32_t slotSize = bridgeAtDispatch->slotSize(request.dataSlotIndex);
        if (request.transferLength > slotSize) {
            char buf[768];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] WRITE rejected — transferLength=%u exceeds slotSize=%u | %s",
                request.transferLength, slotSize,
                formatRejectionContext().c_str());
            IscsiLogger::instance()->warn("DEXT", buf);
            failTaskOnBridge(bridgeAtDispatch, taskTag, "WRITE transfer exceeds slot");
            releaseTask();
            return;
        }

        const uint8_t* src = bridgeAtDispatch->slotReadPtr(request.dataSlotIndex);
        if (!src) {
            /*
             * Critical-error path: the bridge could not map the
             * per-task IOMD for a WRITE.  This is the visible end of
             * a chain that started with the DEXT's
             * CopyClientMemoryForType_Impl returning kIOReturnBadMessageID
             * (kr=0xe00002c2) — see acquireSlotMapping FAILED log
             * just above this in the bridge.  Emit the FULL SCSI
             * context here so a developer can immediately identify
             * the originating command without log-scrubbing.
             */
            char buf[768];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] WRITE rejected — null data slot pointer "
                "(bridge acquireSlotMapping returned nullptr; see prior "
                "BRIDGE warn for kr/memType) | %s",
                formatRejectionContext().c_str());
            IscsiLogger::instance()->warn("DEXT", buf);
            failTaskOnBridge(bridgeAtDispatch, taskTag, "WRITE slot pointer unavailable");
            releaseTask();
            return;
        }

        /*
         * RULE 1: pass the bridge slot pointer through to the iSCSI
         * session as-is.  The slot mapping retain (acquireSlotMapping)
         * is held by the bridge from postTask emplace through
         * completeTaskFromApp erase, which spans the entire WRITE
         * lifecycle — so this pointer remains valid for the duration
         * of the iSCSI session's PendingTask.
         */
        writeSource = src;
        writeSourceSize = request.transferLength;

        // Debug: peek first 16 bytes of WRITE payload (read directly
        // from the framework IOMD — no copy).
        {
            int dumpLen = std::min<int>(16, static_cast<int>(writeSourceSize));
            std::string hexStr;
            bool allZero = true;
            for (int i = 0; i < dumpLen; i++) {
                if (i > 0) hexStr += ' ';
                char hbuf[4];
                std::snprintf(hbuf, sizeof(hbuf), "%02X", writeSource[i]);
                hexStr += hbuf;
                if (writeSource[i] != 0) allZero = false;
            }
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] Task %u WRITE payload[0..%d]: %s (%u total bytes, slot=%u, %s)",
                taskTag, dumpLen - 1, hexStr.c_str(), writeSourceSize,
                request.dataSlotIndex, allZero ? "ALL_ZERO" : "NON_ZERO");
            // [hot-path silenced] IscsiLogger::instance()->debug("DEXT", buf);
        }
    }

    if (isRead && request.transferLength > 0) {
        const uint32_t slotSize = bridgeAtDispatch->slotSize(request.dataSlotIndex);
        if (request.transferLength > slotSize) {
            char buf[768];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] READ rejected — transferLength=%u exceeds slotSize=%u | %s",
                request.transferLength, slotSize,
                formatRejectionContext().c_str());
            IscsiLogger::instance()->warn("DEXT", buf);
            failTaskOnBridge(bridgeAtDispatch, taskTag, "READ transfer exceeds slot");
            releaseTask();
            return;
        }
    }

    uint8_t* readTarget = nullptr;
    uint32_t readTargetSize = 0;
    if (isRead && request.transferLength > 0) {
        readTarget = bridgeAtDispatch->slotWritePtr(request.dataSlotIndex);
        readTargetSize = std::min<uint32_t>(request.transferLength,
                                            bridgeAtDispatch->slotSize(request.dataSlotIndex));
    }

    // `opcode` is already declared earlier in this try-scope for the CDB-dump
    // TUR filter; reuse it in the postTaskToCmd and completeIfActive captures
    // below instead of shadowing.

    /*
     * Expire BEFORE the kernel does.
     *
     * request.timeoutMs is the kernel's own per-task timeout
     * (SCSIUserParallelTask::fTimeoutInMilliSec — 10 s for most
     * control commands, 30 s for SYNCHRONIZE CACHE / READ CAPACITY).
     * The kernel arms its timer when it hands the task to the DEXT;
     * ours starts later (ring hop + CMD queue) and is polled every
     * 200 ms, so with an identical value the kernel always wins.  It
     * then completes and recycles the SCSIParallelTask, and our late
     * completion would be applied to whatever I/O reuses that task.
     * Expiring here first means the failure travels the normal
     * completion path while the kernel still owns the original task.
     * Margin: 25% of the timeout, capped at 2 s (10 s -> 8 s,
     * 30 s -> 28 s).  0 means "no kernel timeout": keep 30 s.
     */
    int commandTimeoutMs = 30000;
    if (request.timeoutMs > 0) {
        const uint32_t margin = std::min<uint32_t>(2000u, request.timeoutMs / 4u);
        commandTimeoutMs = static_cast<int>(std::max<uint32_t>(1u, request.timeoutMs - margin));
    }

    // Use the low-priority CMD queue for DEXT task submissions so that PDU
    // responses (which travel on the high queue and update the CmdSN window)
    // are always processed first.  This prevents window-opening responses
    // from being blocked behind a burst of new DEXT tasks.
    const bool queued = postTaskToCmd([this, bridgeAtDispatch, taskTag, lun, transferLength, cdb, writeSource, writeSourceSize, isRead, isWrite, readTarget, readTargetSize, opcode, commandTimeoutMs]() {
        auto releaseTask = [this]() {
            {
                std::lock_guard<std::mutex> lock(m_dextTaskMutex);
                if (m_inflightDextTasks > 0) {
                    --m_inflightDextTasks;
                }
            }
            m_dextTaskCv.notify_all();
        };

        auto completeIfActive = [this, bridgeAtDispatch, taskTag, opcode, releaseTask](uint8_t status,
                                                                               const ByteArray& senseData,
                                                                               uint32_t actualLength) -> bool {
            DextBridge* activeBridge = nullptr;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                activeBridge = m_dextBridge;
            }
            if (!activeBridge || activeBridge != bridgeAtDispatch) {
                return false;
            }
            return activeBridge->completeScsiCmdAsync(
                taskTag, status, senseData, actualLength,
                [this, taskTag, opcode, status, actualLength, releaseTask](bool completionDelivered) mutable {
                    // Skip TUR completion log — too frequent.
                    if (opcode != 0x00) {
                        char buf[160];
                        std::snprintf(buf, sizeof(buf),
                            "[DEXT] Task %u DEXT completion %s (status=0x%02x actualLen=%u)",
                            taskTag,
                            completionDelivered ? "delivered" : "NOT delivered",
                            status, actualLength);
                        // [hot-path silenced] IscsiLogger::instance()->info("DEXT", buf);
                        (void)buf;
                    }
                    if (!completionDelivered) {
                        if (m_dextRemoving.load(std::memory_order_acquire)) {
                            char buf[144];
                            std::snprintf(buf, sizeof(buf),
                                "[DEXT] Completion for task %u skipped during bridge removal",
                                taskTag);
                            IscsiLogger::instance()->debug("DEXT", buf);
                        } else {
                            /*
                             * Cascade containment.
                             * See comment in failTaskOnBridge above — a
                             * single IPC failure is logged but does not
                             * tear down the whole bridge.
                             */
                            char buf[160];
                            std::snprintf(buf, sizeof(buf),
                                "[DEXT] Failed to deliver completion for task %u; "
                                "logging + continuing (no cascade teardown)",
                                taskTag);
                            IscsiLogger::instance()->warn("DEXT", buf);
                        }
                    }
                    releaseTask();
                });
        };

        if (!m_session) {
            if (!completeIfActive(kCetusISCSIDextTaskFailed, {}, 0)) {
                releaseTask();
            }
            return;
        }

        try {
            const uint32_t itt = m_session->executeScsiCommand(
                cdb,
                writeSource,
                writeSourceSize,
                transferLength,
                isRead,
                isWrite,
                lun,
                [this, bridgeAtDispatch, taskTag, isRead, dataOutSize = writeSourceSize, opcode, cdb, readTarget, readTargetSize](ScsiTaskResult result) {
                {
                    std::lock_guard<std::mutex> lock(m_dextTaskMutex);
                    m_dextTagToItt.erase(taskTag);
                }
                auto releaseTask = [this]() {
                    {
                        std::lock_guard<std::mutex> lock(m_dextTaskMutex);
                        if (m_inflightDextTasks > 0) {
                            --m_inflightDextTasks;
                        }
                    }
                    m_dextTaskCv.notify_all();
                };

                auto completeIfActive = [this, bridgeAtDispatch, taskTag, opcode, releaseTask](uint8_t status,
                                                                                       const ByteArray& senseData,
                                                                                       uint32_t actualLength) -> bool {
                    DextBridge* activeBridge = nullptr;
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        activeBridge = m_dextBridge;
                    }
                    if (!activeBridge || activeBridge != bridgeAtDispatch) {
                        return false;
                    }
                    return activeBridge->completeScsiCmdAsync(
                        taskTag, status, senseData, actualLength,
                        [this, taskTag, opcode, status, actualLength, releaseTask](bool completionDelivered) mutable {
                            // Skip TUR completion log — too frequent.
                            if (opcode != 0x00) {
                                char buf[160];
                                std::snprintf(buf, sizeof(buf),
                                    "[DEXT] Task %u DEXT completion %s (status=0x%02x actualLen=%u)",
                                    taskTag,
                                    completionDelivered ? "delivered" : "NOT delivered",
                                    status, actualLength);
                                // [hot-path silenced] IscsiLogger::instance()->info("DEXT", buf);
                                (void)buf;
                            }
                            if (!completionDelivered) {
                                if (m_dextRemoving.load(std::memory_order_acquire)) {
                                    char buf[144];
                                    std::snprintf(buf, sizeof(buf),
                                        "[DEXT] Completion for task %u skipped during bridge removal",
                                        taskTag);
                                    IscsiLogger::instance()->debug("DEXT", buf);
                                } else {
                                    /*
                                     * Cascade containment.
                                     * See failTaskOnBridge
                                     * for the full rationale — a single
                                     * IPC failure is logged but does not
                                     * tear down the bridge.
                                     */
                                    char buf[160];
                                    std::snprintf(buf, sizeof(buf),
                                        "[DEXT] Failed to deliver completion for task %u; "
                                        "logging + continuing (no cascade teardown)",
                                        taskTag);
                                    IscsiLogger::instance()->warn("DEXT", buf);
                                }
                            }
                            releaseTask();
                        });
                };

                    try {
                        // Log detailed SCSI response (mirrors target's sendScsiResponse logging).
                        // Pass readTarget/readTargetSize so the decoder can render
                        // the zero-copy payload (which lives in the kernel slot,
                        // not in result.dataIn).
                        logScsiResponseDetails(taskTag, result, cdb, readTarget, readTargetSize);
                        if (!result.success && !result.errorMessage.empty()) {
                            char eb[256];
                            std::snprintf(eb, sizeof(eb),
                                "[DEXT] Task %u SCSI result error: %s",
                                taskTag, result.errorMessage.c_str());
                            IscsiLogger::instance()->warn("DEXT", eb);
                        }

                        // Check if bridge is still alive
                        DextBridge* activeBridge = nullptr;
                        {
                            std::lock_guard<std::mutex> lock(m_mutex);
                            activeBridge = m_dextBridge;
                        }
                        if (!activeBridge || activeBridge != bridgeAtDispatch) {
                            {
                                char buf[128];
                                std::snprintf(buf, sizeof(buf),
                                    "[DEXT] Task %u completed but DextBridge already destroyed — "
                                    "DEXT side will drain via drainPendingTasks", taskTag);
                                IscsiLogger::instance()->warn("DEXT", buf);
                            }
                            releaseTask();
                            return;
                        }

                        uint32_t readCopyLen = 0;
                        if (isRead && readTarget && result.readBytesReceived > 0) {
                            readCopyLen = result.readBytesReceived;
                            __sync_synchronize();

                            // Debug: log first 16 bytes of READ data in the slot
                            {
                                uint32_t dumpLen = std::min<uint32_t>(16u, readCopyLen);
                                std::string hexStr;
                                bool allZero = true;
                                for (uint32_t i = 0; i < dumpLen; i++) {
                                    if (i > 0) hexStr += ' ';
                                    char hbuf[4];
                                    std::snprintf(hbuf, sizeof(hbuf), "%02X", readTarget[i]);
                                    hexStr += hbuf;
                                    if (readTarget[i] != 0) allZero = false;
                                }
                                char buf[256];
                                std::snprintf(buf, sizeof(buf),
                                    "[DEXT] Task %u READ zero-copy[0..%u]: %s (%u total bytes, %s)",
                                    taskTag, dumpLen - 1, hexStr.c_str(), readCopyLen,
                                    allZero ? "ALL_ZERO" : "NON_ZERO");
                                // [hot-path silenced] IscsiLogger::instance()->debug("DEXT", buf);
                            }
                        }

                        // The SCSI status byte is passed through unchanged
                        // (GOOD, CHECK CONDITION, CONDITION MET, BUSY,
                        // RESERVATION CONFLICT, TASK SET FULL, ACA ACTIVE,
                        // TASK ABORTED); kCetusISCSIDextTaskFailed means
                        // the command got no SCSI status at all.
                        uint8_t status = kCetusISCSIDextTaskFailed;
                        if (result.response == 0 && result.status != kCetusISCSIDextTaskFailed) {
                            status = result.status;
                        }

                        if (!result.success && status == kCetusISCSIDextTaskGood) {
                            status = kCetusISCSIDextTaskFailed;
                        }

                        // CONDITION MET completes the command like GOOD.
                        const bool completedOk = status == kCetusISCSIDextTaskGood
                                              || status == kCetusISCSIDextTaskConditionMet;
                        uint32_t actualLength = 0;
                        if (isRead) {
                            if (completedOk) {
                                actualLength = readCopyLen;
                            }
                        } else if (completedOk) {
                            actualLength = dataOutSize;
                            // An overflow residual counts data the target
                            // wanted beyond what was sent; all was taken.
                            if (result.hasResidualCount && result.underflow) {
                                if (result.residualCount <= dataOutSize) {
                                    actualLength = dataOutSize - result.residualCount;
                                } else {
                                    status = kCetusISCSIDextTaskFailed;
                                    actualLength = 0;
                                }
                            }
                        }

                        {
                            char buf[128];
                            std::snprintf(buf, sizeof(buf),
                                "[DEXT] Completing task %u: status=0x%02x actualLen=%u response=0x%02x",
                                taskTag, status, actualLength, result.response);
                            // [hot-path silenced] IscsiLogger::instance()->debug("DEXT", buf);
                        }

                        const bool completionScheduled =
                            completeIfActive(status, result.senseData, actualLength);
                        if (!completionScheduled) {
                            if (m_dextRemoving.load(std::memory_order_acquire)) {
                                char buf[144];
                                std::snprintf(buf, sizeof(buf),
                                    "[DEXT] Completion for task %u skipped during bridge removal",
                                    taskTag);
                                IscsiLogger::instance()->debug("DEXT", buf);
                            } else {
                                char buf[160];
                                std::snprintf(buf, sizeof(buf),
                                    "[DEXT] Completion for task %u could not be scheduled; bridge already gone",
                                    taskTag);
                                IscsiLogger::instance()->warn("DEXT", buf);
                            }
                            releaseTask();
                        }
                    } catch (const std::exception& ex) {
                        char buf[224];
                        std::snprintf(buf, sizeof(buf),
                            "[DEXT] Task %u completion callback exception: %s",
                            taskTag, ex.what());
                        IscsiLogger::instance()->error("DEXT", buf);
                        if (!completeIfActive(kCetusISCSIDextTaskFailed, {}, 0)) {
                            releaseTask();
                        }
                    } catch (...) {
                        char buf[176];
                        std::snprintf(buf, sizeof(buf),
                            "[DEXT] Task %u completion callback unknown exception",
                            taskTag);
                        IscsiLogger::instance()->error("DEXT", buf);
                        if (!completeIfActive(kCetusISCSIDextTaskFailed, {}, 0)) {
                            releaseTask();
                        }
                    }
                },
                readTarget,
                readTargetSize,
                commandTimeoutMs
            );
            if (itt != 0) {
                std::lock_guard<std::mutex> lock(m_dextTaskMutex);
                m_dextTagToItt[taskTag] = itt;
            }
        } catch (const std::exception& ex) {
            char buf[208];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] Task %u executeScsiCommand exception: %s",
                taskTag, ex.what());
            IscsiLogger::instance()->error("DEXT", buf);
            if (!completeIfActive(kCetusISCSIDextTaskFailed, {}, 0)) {
                releaseTask();
            }
            return;
        } catch (...) {
            char buf[176];
            std::snprintf(buf, sizeof(buf),
                "[DEXT] Task %u executeScsiCommand unknown exception",
                taskTag);
            IscsiLogger::instance()->error("DEXT", buf);
            if (!completeIfActive(kCetusISCSIDextTaskFailed, {}, 0)) {
                releaseTask();
            }
            return;
        }
    });

        if (!queued) {
            failTaskOnBridge(bridgeAtDispatch, taskTag, "CMD queue unavailable");
            releaseTask();
        }
    } catch (const std::exception& ex) {
        char buf[192];
        std::snprintf(buf, sizeof(buf),
            "[DEXT] Task %u dispatch exception: %s",
            request.taskTag, ex.what());
        IscsiLogger::instance()->error("DEXT", buf);
        failTaskOnBridge(bridgeAtDispatch, request.taskTag, "task dispatch exception");
        releaseTask();
    } catch (...) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "[DEXT] Task %u dispatch unknown exception",
            request.taskTag);
        IscsiLogger::instance()->error("DEXT", buf);
        failTaskOnBridge(bridgeAtDispatch, request.taskTag, "unknown dispatch exception");
        releaseTask();
    }
}
#endif
