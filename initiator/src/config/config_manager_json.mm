// config_manager_json.mm
// ============================================================================
// Foundation-backed JSON I/O for initiator configuration.  Apple-only.
//
// Uses NSJSONSerialization — the same engine Swift's JSONSerialization /
// JSONEncoder use — so the on-disk file is byte-for-byte interoperable with
// any Swift-side reader.  Schema:
//
//     {
//       "configVersion": 1,
//       "settings": {
//         "initiatorName": "iqn.2026-04.com.swiftiscsi:host",
//         "maxRecvDataSegmentLength": 262144,
//         "maxBurstLength":           1048576,
//         "firstBurstLength":         65536,
//         "errorRecoveryLevel":       0,
//         "headerDigest":             false,
//         "dataDigest":               false,
//         "nopInterval":              30,
//         "loginTimeout":             10,
//         "immediateData":            true,
//         "initialR2T":               false,
//         "maxRetries":               3,
//         "retryInterval":            5
//       },
//       "targets": [
//         { "targetInfo": { "targetName", "portalAddress",
//                           "portalPort", "portalGroup" },
//           "authCreds":  { "chapEnabled", "chapUsername", "chapSecret",
//                           "mutualChapEnabled", "mutualChapUsername",
//                           "mutualChapSecret" },
//           "autoConnect": false,
//           "alias":       "" }, …
//       ],
//       "discoveryPortals": [
//         { "address":  "x.x.x.x",
//           "port":     3260,
//           "targets":  [ { targetName, portalAddress, portalPort,
//                           portalGroup }, … ] }, …
//       ]
//     }
//
// CHAP secrets are base64-encoded on disk to keep the file plain UTF-8
// JSON even when the secret contains control characters / non-ASCII bytes.
// Mirrors the target's `target_config_manager_json.mm` design.
// ============================================================================

#import <Foundation/Foundation.h>

#include "config_manager.h"

#include <string>
#include <vector>

namespace initiator_config_json {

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

static NSString* strFrom(id v) {
    return [v isKindOfClass:[NSString class]] ? (NSString*)v : nil;
}

static NSDictionary* dictOrNil(id v) {
    return [v isKindOfClass:[NSDictionary class]] ? (NSDictionary*)v : nil;
}

static NSArray* arrayOrNil(id v) {
    return [v isKindOfClass:[NSArray class]] ? (NSArray*)v : nil;
}

// ---------------------------------------------------------------------------
// Encode / decode IscsiTargetInfo
// ---------------------------------------------------------------------------

static NSDictionary* encodeTargetInfo(const IscsiTargetInfo& t) {
    return @{
        @"targetName":    toNSString(t.targetName),
        @"portalAddress": toNSString(t.portalAddress),
        @"portalPort":    @(t.portalPort),
        @"portalGroup":   toNSString(t.portalGroup),
    };
}

static IscsiTargetInfo decodeTargetInfo(NSDictionary* d) {
    IscsiTargetInfo t;
    if (!d) return t;
    t.targetName    = fromNSString(strFrom(d[@"targetName"]));
    t.portalAddress = fromNSString(strFrom(d[@"portalAddress"]));
    t.portalPort    = u16From(d[@"portalPort"], ISCSI_DEFAULT_PORT);
    t.portalGroup   = fromNSString(strFrom(d[@"portalGroup"]));
    return t;
}

// ---------------------------------------------------------------------------
// Encode / decode AuthCredentials (CHAP secrets are base64)
// ---------------------------------------------------------------------------

static NSDictionary* encodeAuth(const AuthCredentials& a) {
    return @{
        @"chapEnabled":        @(a.chapEnabled),
        @"chapUsername":       toNSString(a.chapUsername),
        @"chapSecret":         base64EncodeUTF8(a.chapSecret),
        @"mutualChapEnabled":  @(a.mutualChapEnabled),
        @"mutualChapUsername": toNSString(a.mutualChapUsername),
        @"mutualChapSecret":   base64EncodeUTF8(a.mutualChapSecret),
    };
}

static AuthCredentials decodeAuth(NSDictionary* d) {
    AuthCredentials a;
    if (!d) return a;
    a.chapEnabled        = boolFrom(d[@"chapEnabled"], false);
    a.chapUsername       = fromNSString(strFrom(d[@"chapUsername"]));
    a.chapSecret         = base64DecodeUTF8(strFrom(d[@"chapSecret"]));
    a.mutualChapEnabled  = boolFrom(d[@"mutualChapEnabled"], false);
    a.mutualChapUsername = fromNSString(strFrom(d[@"mutualChapUsername"]));
    a.mutualChapSecret   = base64DecodeUTF8(strFrom(d[@"mutualChapSecret"]));
    return a;
}

// ---------------------------------------------------------------------------
// Encode / decode InitiatorSettings
// ---------------------------------------------------------------------------

static NSDictionary* encodeSettings(const InitiatorSettings& s) {
    return @{
        @"initiatorName":            toNSString(s.initiatorName),
        @"maxRecvDataSegmentLength": @(s.maxRecvDataSegmentLength),
        @"maxBurstLength":           @(s.maxBurstLength),
        @"firstBurstLength":         @(s.firstBurstLength),
        @"errorRecoveryLevel":       @(s.errorRecoveryLevel),
        @"headerDigest":             @(s.headerDigest),
        @"dataDigest":               @(s.dataDigest),
        @"nopInterval":              @(s.nopInterval),
        @"loginTimeout":             @(s.loginTimeout),
        @"immediateData":            @(s.immediateData),
        @"initialR2T":               @(s.initialR2T),
        @"maxRetries":               @(s.maxRetries),
        @"retryInterval":            @(s.retryInterval),
    };
}

static InitiatorSettings decodeSettings(NSDictionary* d) {
    InitiatorSettings s;
    if (!d) return s;
    s.initiatorName            = fromNSString(strFrom(d[@"initiatorName"]));
    s.maxRecvDataSegmentLength = u32From(d[@"maxRecvDataSegmentLength"], s.maxRecvDataSegmentLength);
    s.maxBurstLength           = u32From(d[@"maxBurstLength"],           s.maxBurstLength);
    s.firstBurstLength         = u32From(d[@"firstBurstLength"],         s.firstBurstLength);
    s.errorRecoveryLevel       = intFrom(d[@"errorRecoveryLevel"],       s.errorRecoveryLevel);
    s.headerDigest             = boolFrom(d[@"headerDigest"],            s.headerDigest);
    s.dataDigest               = boolFrom(d[@"dataDigest"],              s.dataDigest);
    s.nopInterval              = intFrom(d[@"nopInterval"],              s.nopInterval);
    s.loginTimeout             = intFrom(d[@"loginTimeout"],             s.loginTimeout);
    s.immediateData            = boolFrom(d[@"immediateData"],           s.immediateData);
    s.initialR2T               = boolFrom(d[@"initialR2T"],              s.initialR2T);
    s.maxRetries               = intFrom(d[@"maxRetries"],               s.maxRetries);
    s.retryInterval            = intFrom(d[@"retryInterval"],            s.retryInterval);
    return s;
}

// ---------------------------------------------------------------------------
// Encode / decode PersistentTarget
// ---------------------------------------------------------------------------

static NSDictionary* encodePersistentTarget(const PersistentTarget& p) {
    return @{
        @"targetInfo":  encodeTargetInfo(p.targetInfo),
        @"authCreds":   encodeAuth(p.authCreds),
        @"autoConnect": @(p.autoConnect),
        @"alias":       toNSString(p.alias),
    };
}

static PersistentTarget decodePersistentTarget(NSDictionary* d) {
    PersistentTarget p;
    if (!d) return p;
    p.targetInfo  = decodeTargetInfo(dictOrNil(d[@"targetInfo"]));
    p.authCreds   = decodeAuth(dictOrNil(d[@"authCreds"]));
    p.autoConnect = boolFrom(d[@"autoConnect"], false);
    p.alias       = fromNSString(strFrom(d[@"alias"]));
    return p;
}

// ---------------------------------------------------------------------------
// Encode / decode DiscoveryPortal
// ---------------------------------------------------------------------------

static NSDictionary* encodeDiscoveryPortal(const DiscoveryPortal& dp) {
    NSMutableArray* arr = [NSMutableArray arrayWithCapacity:dp.targets.size()];
    for (const auto& t : dp.targets) [arr addObject:encodeTargetInfo(t)];
    return @{
        @"address": toNSString(dp.address),
        @"port":    @(dp.port),
        @"targets": arr,
    };
}

static DiscoveryPortal decodeDiscoveryPortal(NSDictionary* d) {
    DiscoveryPortal dp;
    if (!d) return dp;
    dp.address = fromNSString(strFrom(d[@"address"]));
    dp.port    = u16From(d[@"port"], ISCSI_DEFAULT_PORT);
    if (NSArray* arr = arrayOrNil(d[@"targets"])) {
        for (id o in arr) {
            if (NSDictionary* td = dictOrNil(o)) {
                dp.targets.push_back(decodeTargetInfo(td));
            }
        }
    }
    return dp;
}

// ---------------------------------------------------------------------------
// Public save/load
// ---------------------------------------------------------------------------

bool saveConfigToJsonFile(const std::string& path,
                          int configVersion,
                          const InitiatorSettings& settings,
                          const std::vector<PersistentTarget>& targets,
                          const std::vector<DiscoveryPortal>& portals) {
    @autoreleasepool {
        NSMutableArray* targetsArr = [NSMutableArray arrayWithCapacity:targets.size()];
        for (const auto& t : targets) [targetsArr addObject:encodePersistentTarget(t)];

        NSMutableArray* portalsArr = [NSMutableArray arrayWithCapacity:portals.size()];
        for (const auto& p : portals) [portalsArr addObject:encodeDiscoveryPortal(p)];

        NSDictionary* root = @{
            @"configVersion":    @(configVersion),
            @"settings":         encodeSettings(settings),
            @"targets":          targetsArr,
            @"discoveryPortals": portalsArr,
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

bool loadConfigFromJsonFile(const std::string& path,
                            int expectedVersion,
                            InitiatorSettings& outSettings,
                            std::vector<PersistentTarget>& outTargets,
                            std::vector<DiscoveryPortal>& outPortals) {
    @autoreleasepool {
        NSString* nsPath = toNSString(path);
        NSData* data = [NSData dataWithContentsOfFile:nsPath];
        if (!data) return false;

        NSError* err = nil;
        id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:&err];
        NSDictionary* root = dictOrNil(parsed);
        if (!root) return false;

        const int version = intFrom(root[@"configVersion"], 0);
        if (version != expectedVersion) {
            // Wrong version: treat as not-loaded so the caller falls
            // back to defaults.
            return false;
        }

        outSettings = decodeSettings(dictOrNil(root[@"settings"]));

        outTargets.clear();
        if (NSArray* arr = arrayOrNil(root[@"targets"])) {
            for (id o in arr) {
                if (NSDictionary* td = dictOrNil(o)) {
                    PersistentTarget p = decodePersistentTarget(td);
                    if (!p.targetInfo.targetName.empty()) {
                        outTargets.push_back(p);
                    }
                }
            }
        }

        outPortals.clear();
        if (NSArray* arr = arrayOrNil(root[@"discoveryPortals"])) {
            for (id o in arr) {
                if (NSDictionary* dd = dictOrNil(o)) {
                    DiscoveryPortal dp = decodeDiscoveryPortal(dd);
                    outPortals.push_back(dp);
                }
            }
        }

        return true;
    }
}

} // namespace initiator_config_json
