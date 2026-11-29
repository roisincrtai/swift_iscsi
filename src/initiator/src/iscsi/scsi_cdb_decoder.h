// scsi_cdb_decoder.h
//
// Initiator-side SCSI CDB → human-readable string decoder.  Used to
// turn raw CDBs from the DEXT ring (and from response warn logs) into
// meaningful descriptions like
//
//   "INQUIRY EVPD=1 page=0x83 allocLen=255"
//   "WRITE_10 LBA=12345 blocks=32 FUA=0 DPO=0"
//   "MODE_SENSE_6 DBD=0 PC=0 page=0x3F subpage=0x00 allocLen=192"
//
// The format mirrors the per-opcode log lines the target emits in
// src/target/src/iscsi/iscsi_target_session.cpp so that initiator + target
// logs can be visually paired.  We deliberately do NOT depend on any
// src/target/ or src/common/ code — the decoder is initiator-side only.
//
// Unknown opcodes fall back to a hex dump of the CDB so anything we
// don't explicitly decode is still identifiable in the log.

#pragma once

#include <cstdint>
#include <cstddef>
#include <string>

namespace scsi_decoder {

// Best-known canonical name for the opcode (e.g. "INQUIRY", "WRITE_10").
// Returns "OP_0xNN" for unknown opcodes so logs always stay readable.
const char* opcodeName(uint8_t opcode);

// Decode a CDB into a one-line description with key fields named.
// `cdb` must point to at least `cdbLen` bytes.  `cdbLen` is typically
// 6 / 10 / 12 / 16 depending on the opcode.  If `cdbLen` is too short
// for the opcode the fields that depend on missing bytes are omitted.
//
// The returned string starts with the opcode name and is followed by
// space-separated `key=value` pairs.  Examples:
//   "INQUIRY EVPD=0 allocLen=36"
//   "READ_10 LBA=2048 blocks=32 FUA=0 DPO=0"
//   "REPORT_LUNS selectReport=0x00 allocLen=64"
//   "OP_0x55 cdb=55 00 00 ..."
std::string decodeCdb(const uint8_t* cdb, std::size_t cdbLen);

} // namespace scsi_decoder
