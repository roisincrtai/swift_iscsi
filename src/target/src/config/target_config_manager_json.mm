// target_config_manager_json.mm
// ============================================================================
// Foundation-backed JSON I/O for target configuration.  Apple-only.
//
// Uses NSJSONSerialization — the same engine as Swift's JSONSerialization /
// JSONEncoder — so the on-disk file is byte-for-byte interoperable with the
// Swift-side reader in src/ui/ConfigManager.swift.  The shape matches
// examples/iscsi_target.json exactly:
//
//     {
//       "configVersion": 3,
//       "disks":   [ { diskId, type, filePath, sizeBytes, blockSize, alias,
//                      serialNumber }, ... ],
//       "iscsi":   { portal{...}, session{...}, digest{...}, errorRecovery{...},
//                    timers{...}, auth{...}, bonjour{...}, storageDefaults{...} },
//       "targets": [ { targetName, alias, enabled, listenAddress, listenPort,
//                      auth{...}, luns[{...}] }, ... ]
//     }
//
// CHAP secrets are base64-encoded on disk to avoid control-character issues
// and so the file remains valid JSON text.
// ============================================================================

#import <Foundation/Foundation.h>

#include "target_config_manager.h"
#include "iscsi_config.h"

#include <string>
#include <vector>

namespace target_config_json {

// ---------------------------------------------------------------------------
// String helpers
// ---------------------------------------------------------------------------

static NSString* toNSString(const std::string& s) {
    return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}

static std::string fromNSString(NSString* s) {
    if (!s) return std::string();
    const char* c = [s UTF8String];
    return c ? std::string(c) : std::string();
}

static NSString* base64EncodeUTF8(const std::string& s) {
    if (s.empty()) return @"";
    NSData* data = [NSData dataWithBytes:s.data() length:s.size()];
    return [data base64EncodedStringWithOptions:0] ?: @"";
}

static std::string base64DecodeUTF8(NSString* s) {
    if (!s || s.length == 0) return std::string();
    NSData* data = [[NSData alloc] initWithBase64EncodedString:s options:0];
    if (!data) return std::string();
    return std::string((const char*)data.bytes, data.length);
}

// ---------------------------------------------------------------------------
// Number / bool / dict / array accessors with sensible fallbacks
// ---------------------------------------------------------------------------

static bool boolFrom(id v, bool def) {
    if ([v isKindOfClass:[NSNumber class]]) return [v boolValue];
    return def;
}

static int intFrom(id v, int def) {
    if ([v isKindOfClass:[NSNumber class]]) return [v intValue];
    return def;
}

static uint16_t u16From(id v, uint16_t def) {
    if ([v isKindOfClass:[NSNumber class]]) return (uint16_t)[v unsignedIntValue];
    return def;
}

static uint32_t u32From(id v, uint32_t def) {
    if ([v isKindOfClass:[NSNumber class]]) return (uint32_t)[v unsignedIntValue];
    return def;
}

static uint64_t u64From(id v, uint64_t def) {
    if ([v isKindOfClass:[NSNumber class]]) return (uint64_t)[v unsignedLongLongValue];
    return def;
}

static std::string strFrom(id v, const std::string& def) {
    if ([v isKindOfClass:[NSString class]]) return fromNSString((NSString*)v);
    return def;
}

static NSDictionary* dictOrNil(id v) {
    return [v isKindOfClass:[NSDictionary class]] ? (NSDictionary*)v : nil;
}

static NSArray* arrayOrNil(id v) {
    return [v isKindOfClass:[NSArray class]] ? (NSArray*)v : nil;
}

// ---------------------------------------------------------------------------
// Encoders — C++ struct -> NSDictionary
// ---------------------------------------------------------------------------

static NSDictionary* encodePortal(const PortalConfig& p) {
    return @{
        @"listenPort":        @(p.listenPort),
        @"listenAddress":     toNSString(p.listenAddress),
        @"autoStart":         @(p.autoStart),
        @"maxConnections":    @(p.maxConnections),
        @"maxSessions":       @(p.maxSessions),
        @"refreshIntervalMs": @(p.refreshIntervalMs),
    };
}

static NSDictionary* encodeSession(const SessionConfig& s) {
    return @{
        @"maxRecvDataSegmentLength": @(s.maxRecvDataSegmentLength),
        @"maxBurstLength":           @(s.maxBurstLength),
        @"firstBurstLength":         @(s.firstBurstLength),
        @"initialR2T":               @(s.initialR2T),
        @"immediateData":            @(s.immediateData),
        @"maxOutstandingR2T":        @(s.maxOutstandingR2T),
        @"maxConnPerSession":        @(s.maxConnPerSession),
        @"commandWindowSize":        @(s.commandWindowSize),
        @"dataPDUInOrder":           @(s.dataPDUInOrder),
        @"dataSequenceInOrder":      @(s.dataSequenceInOrder),
    };
}

static NSDictionary* encodeDigest(const DigestConfig& d) {
    return @{
        @"headerDigest": @(d.headerDigest),
        @"dataDigest":   @(d.dataDigest),
    };
}

static NSDictionary* encodeErrorRecovery(const ErrorRecoveryConfig& e) {
    return @{
        @"errorRecoveryLevel": @(e.errorRecoveryLevel),
        @"defaultTime2Wait":   @(e.defaultTime2Wait),
        @"defaultTime2Retain": @(e.defaultTime2Retain),
    };
}

static NSDictionary* encodeTimers(const TimerConfig& t) {
    return @{
        @"nopInterval":   @(t.nopInterval),
        @"nopTimeout":    @(t.nopTimeout),
        @"loginTimeout":  @(t.loginTimeout),
        @"logoutTimeout": @(t.logoutTimeout),
    };
}

static NSDictionary* encodeAuth(const AuthConfig& a) {
    return @{
        @"chapRequired":      @(a.chapRequired),
        @"mutualChapEnabled": @(a.mutualChapEnabled),
    };
}

static NSDictionary* encodeBonjour(const BonjourConfig& b) {
    return @{
        @"enabled":       @(b.enabled),
        @"servicePrefix": toNSString(b.servicePrefix),
    };
}

static NSDictionary* encodeStorageDefaults(const StorageDefaultsConfig& sd) {
    return @{
        @"defaultVirtualDiskPath": toNSString(sd.defaultVirtualDiskPath),
        @"defaultDiskSizeMB":      @(sd.defaultDiskSizeMB),
        @"defaultVendorId":        toNSString(sd.defaultVendorId),
        @"defaultProductId":       toNSString(sd.defaultProductId),
    };
}

static NSDictionary* encodeIscsi(const IscsiConfig& c) {
    return @{
        @"portal":          encodePortal(c.portal),
        @"session":         encodeSession(c.session),
        @"digest":          encodeDigest(c.digest),
        @"errorRecovery":   encodeErrorRecovery(c.errorRecovery),
        @"timers":          encodeTimers(c.timers),
        @"auth":            encodeAuth(c.auth),
        @"bonjour":         encodeBonjour(c.bonjour),
        @"storageDefaults": encodeStorageDefaults(c.storageDefaults),
    };
}

static NSDictionary* encodeDisk(const DiskPersistentConfig& d) {
    return @{
        @"diskId":       toNSString(d.diskId),
        @"type":         @((int)d.type),
        @"filePath":     toNSString(d.filePath),
        @"sizeBytes":    @(d.sizeBytes),
        @"blockSize":    @(d.blockSize),
        @"alias":        toNSString(d.alias),
        @"serialNumber": toNSString(d.serialNumber),
    };
}

static NSDictionary* encodeLun(const LunPersistentConfig& l) {
    return @{
        @"lunId":    @(l.lunId),
        @"diskId":   toNSString(l.diskId),
        @"readOnly": @(l.readOnly),
        @"alias":    toNSString(l.alias),
        @"online":   @(l.online),
    };
}

static NSDictionary* encodeTargetAuth(const TargetAuthConfig& a) {
    return @{
        @"chapRequired":        @(a.chapRequired),
        @"chapUsername":        toNSString(a.chapUsername),
        @"chapSecret":          base64EncodeUTF8(a.chapSecret),
        @"mutualChapEnabled":   @(a.mutualChapEnabled),
        @"mutualChapUsername": toNSString(a.mutualChapUsername),
        @"mutualChapSecret":    base64EncodeUTF8(a.mutualChapSecret),
    };
}

static NSDictionary* encodeTarget(const TargetPersistentConfig& t) {
    NSMutableArray* luns = [NSMutableArray arrayWithCapacity:t.luns.size()];
    for (const auto& l : t.luns) [luns addObject:encodeLun(l)];
    return @{
        @"targetName":    toNSString(t.targetName),
        @"alias":         toNSString(t.alias),
        @"enabled":       @(t.enabled),
        @"auth":          encodeTargetAuth(t.authConfig),
        @"listenAddress": toNSString(t.listenAddress),
        @"listenPort":    @(t.listenPort),
        @"luns":          luns,
    };
}

// ---------------------------------------------------------------------------
// Decoders — NSDictionary -> C++ struct
// ---------------------------------------------------------------------------

static void decodePortal(NSDictionary* d, PortalConfig& out) {
    if (!d) return;
    out.listenPort        = u16From(d[@"listenPort"],        out.listenPort);
    out.listenAddress     = strFrom(d[@"listenAddress"],     out.listenAddress);
    out.autoStart         = boolFrom(d[@"autoStart"],        out.autoStart);
    out.maxConnections    = intFrom(d[@"maxConnections"],    out.maxConnections);
    out.maxSessions       = intFrom(d[@"maxSessions"],       out.maxSessions);
    out.refreshIntervalMs = intFrom(d[@"refreshIntervalMs"], out.refreshIntervalMs);
}

static void decodeSession(NSDictionary* d, SessionConfig& out) {
    if (!d) return;
    out.maxRecvDataSegmentLength = u32From(d[@"maxRecvDataSegmentLength"], out.maxRecvDataSegmentLength);
    out.maxBurstLength           = u32From(d[@"maxBurstLength"],           out.maxBurstLength);
    out.firstBurstLength         = u32From(d[@"firstBurstLength"],         out.firstBurstLength);
    out.initialR2T               = boolFrom(d[@"initialR2T"],              out.initialR2T);
    out.immediateData            = boolFrom(d[@"immediateData"],           out.immediateData);
    out.maxOutstandingR2T        = intFrom(d[@"maxOutstandingR2T"],        out.maxOutstandingR2T);
    out.maxConnPerSession        = intFrom(d[@"maxConnPerSession"],        out.maxConnPerSession);
    out.commandWindowSize        = intFrom(d[@"commandWindowSize"],        out.commandWindowSize);
    out.dataPDUInOrder           = boolFrom(d[@"dataPDUInOrder"],          out.dataPDUInOrder);
    out.dataSequenceInOrder      = boolFrom(d[@"dataSequenceInOrder"],     out.dataSequenceInOrder);
}

static void decodeDigest(NSDictionary* d, DigestConfig& out) {
    if (!d) return;
    out.headerDigest = boolFrom(d[@"headerDigest"], out.headerDigest);
    out.dataDigest   = boolFrom(d[@"dataDigest"],   out.dataDigest);
}

static void decodeErrorRecovery(NSDictionary* d, ErrorRecoveryConfig& out) {
    if (!d) return;
    out.errorRecoveryLevel = intFrom(d[@"errorRecoveryLevel"], out.errorRecoveryLevel);
    out.defaultTime2Wait   = intFrom(d[@"defaultTime2Wait"],   out.defaultTime2Wait);
    out.defaultTime2Retain = intFrom(d[@"defaultTime2Retain"], out.defaultTime2Retain);
}

static void decodeTimers(NSDictionary* d, TimerConfig& out) {
    if (!d) return;
    out.nopInterval   = intFrom(d[@"nopInterval"],   out.nopInterval);
    out.nopTimeout    = intFrom(d[@"nopTimeout"],    out.nopTimeout);
    out.loginTimeout  = intFrom(d[@"loginTimeout"],  out.loginTimeout);
    out.logoutTimeout = intFrom(d[@"logoutTimeout"], out.logoutTimeout);
}

static void decodeAuth(NSDictionary* d, AuthConfig& out) {
    if (!d) return;
    out.chapRequired      = boolFrom(d[@"chapRequired"],      out.chapRequired);
    out.mutualChapEnabled = boolFrom(d[@"mutualChapEnabled"], out.mutualChapEnabled);
}

static void decodeBonjour(NSDictionary* d, BonjourConfig& out) {
    if (!d) return;
    out.enabled       = boolFrom(d[@"enabled"],              out.enabled);
    out.servicePrefix = strFrom(d[@"servicePrefix"],         out.servicePrefix);
}

static void decodeStorageDefaults(NSDictionary* d, StorageDefaultsConfig& out) {
    if (!d) return;
    out.defaultVirtualDiskPath = strFrom(d[@"defaultVirtualDiskPath"], out.defaultVirtualDiskPath);
    out.defaultDiskSizeMB      = u64From(d[@"defaultDiskSizeMB"],      out.defaultDiskSizeMB);
    out.defaultVendorId        = strFrom(d[@"defaultVendorId"],        out.defaultVendorId);
    out.defaultProductId       = strFrom(d[@"defaultProductId"],       out.defaultProductId);
}

static void decodeIscsi(NSDictionary* d, IscsiConfig& out) {
    if (!d) return;
    decodePortal         (dictOrNil(d[@"portal"]),          out.portal);
    decodeSession        (dictOrNil(d[@"session"]),         out.session);
    decodeDigest         (dictOrNil(d[@"digest"]),          out.digest);
    decodeErrorRecovery  (dictOrNil(d[@"errorRecovery"]),   out.errorRecovery);
    decodeTimers         (dictOrNil(d[@"timers"]),          out.timers);
    decodeAuth           (dictOrNil(d[@"auth"]),            out.auth);
    decodeBonjour        (dictOrNil(d[@"bonjour"]),         out.bonjour);
    decodeStorageDefaults(dictOrNil(d[@"storageDefaults"]), out.storageDefaults);
}

static DiskPersistentConfig decodeDisk(NSDictionary* d) {
    DiskPersistentConfig c{};
    c.blockSize = 512;
    if (!d) return c;
    c.diskId       = strFrom(d[@"diskId"],       "");
    c.type         = (DiskType)intFrom(d[@"type"], (int)DiskType_VirtualDisk);
    c.filePath     = strFrom(d[@"filePath"],     "");
    c.sizeBytes    = u64From(d[@"sizeBytes"],    0);
    c.blockSize    = u32From(d[@"blockSize"],    512);
    c.alias        = strFrom(d[@"alias"],        "");
    c.serialNumber = strFrom(d[@"serialNumber"], "");
    return c;
}

static LunPersistentConfig decodeLun(NSDictionary* d) {
    LunPersistentConfig c{};
    c.online = true;
    if (!d) return c;
    c.lunId    = u64From(d[@"lunId"],    0);
    c.diskId   = strFrom(d[@"diskId"],   "");
    c.readOnly = boolFrom(d[@"readOnly"], false);
    c.alias    = strFrom(d[@"alias"],    "");
    c.online   = boolFrom(d[@"online"],   true);
    return c;
}

static TargetAuthConfig decodeTargetAuth(NSDictionary* d) {
    TargetAuthConfig a{};
    if (!d) return a;
    a.chapRequired        = boolFrom(d[@"chapRequired"],        false);
    a.chapUsername        = strFrom(d[@"chapUsername"],         "");
    a.chapSecret          = base64DecodeUTF8(d[@"chapSecret"]);
    a.mutualChapEnabled   = boolFrom(d[@"mutualChapEnabled"],   false);
    a.mutualChapUsername  = strFrom(d[@"mutualChapUsername"],   "");
    a.mutualChapSecret    = base64DecodeUTF8(d[@"mutualChapSecret"]);
    return a;
}

static TargetPersistentConfig decodeTarget(NSDictionary* d) {
    TargetPersistentConfig t;
    if (!d) return t;
    t.targetName    = strFrom(d[@"targetName"],    "");
    t.alias         = strFrom(d[@"alias"],         "");
    t.enabled       = boolFrom(d[@"enabled"],       true);
    t.authConfig    = decodeTargetAuth(dictOrNil(d[@"auth"]));
    t.listenAddress = strFrom(d[@"listenAddress"], "0.0.0.0");
    t.listenPort    = u16From(d[@"listenPort"],    3260);
    if (NSArray* luns = arrayOrNil(d[@"luns"])) {
        for (id lo in luns) {
            if (NSDictionary* ld = dictOrNil(lo)) {
                t.luns.push_back(decodeLun(ld));
            }
        }
    }
    return t;
}

// ---------------------------------------------------------------------------
// Public save/load
// ---------------------------------------------------------------------------

bool saveTargetConfigToJsonFile(const std::string& path,
                                int configVersion,
                                const IscsiConfig& iscsi,
                                const std::vector<DiskPersistentConfig>& disks,
                                const std::vector<TargetPersistentConfig>& targets) {
    @autoreleasepool {
        NSMutableArray* disksArr = [NSMutableArray arrayWithCapacity:disks.size()];
        for (const auto& d : disks) [disksArr addObject:encodeDisk(d)];

        NSMutableArray* targetsArr = [NSMutableArray arrayWithCapacity:targets.size()];
        for (const auto& t : targets) [targetsArr addObject:encodeTarget(t)];

        NSDictionary* root = @{
            @"configVersion": @(configVersion),
            @"iscsi":         encodeIscsi(iscsi),
            @"disks":         disksArr,
            @"targets":       targetsArr,
        };

        NSError* err = nil;
        NSJSONWritingOptions opts = (NSJSONWritingOptions)
            (NSJSONWritingPrettyPrinted | NSJSONWritingSortedKeys);
        NSData* data = [NSJSONSerialization dataWithJSONObject:root
                                                       options:opts
                                                         error:&err];
        if (!data) return false;

        // Ensure parent directory exists.
        NSString* nsPath = toNSString(path);
        NSString* dir = [nsPath stringByDeletingLastPathComponent];
        if (dir.length > 0) {
            [[NSFileManager defaultManager] createDirectoryAtPath:dir
                                      withIntermediateDirectories:YES
                                                       attributes:nil
                                                            error:nil];
        }
        return [data writeToFile:nsPath atomically:YES] ? true : false;
    }
}

bool loadTargetConfigFromJsonFile(const std::string& path,
                                  int& outConfigVersion,
                                  IscsiConfig& outIscsi,
                                  std::vector<DiskPersistentConfig>& outDisks,
                                  std::vector<TargetPersistentConfig>& outTargets) {
    @autoreleasepool {
        NSString* nsPath = toNSString(path);
        NSData* data = [NSData dataWithContentsOfFile:nsPath];
        if (!data) return false;

        NSError* err = nil;
        id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:&err];
        NSDictionary* root = dictOrNil(parsed);
        if (!root) return false;

        outConfigVersion = intFrom(root[@"configVersion"], 1);

        decodeIscsi(dictOrNil(root[@"iscsi"]), outIscsi);

        outDisks.clear();
        if (NSArray* arr = arrayOrNil(root[@"disks"])) {
            for (id o in arr) {
                if (NSDictionary* dd = dictOrNil(o)) {
                    DiskPersistentConfig dc = decodeDisk(dd);
                    if (!dc.diskId.empty()) outDisks.push_back(dc);
                }
            }
        }

        outTargets.clear();
        if (NSArray* arr = arrayOrNil(root[@"targets"])) {
            for (id o in arr) {
                if (NSDictionary* td = dictOrNil(o)) {
                    TargetPersistentConfig tc = decodeTarget(td);
                    if (!tc.targetName.empty()) outTargets.push_back(tc);
                }
            }
        }

        return true;
    }
}

} // namespace target_config_json
