#include "target_bridge.h"

#include "../bonjour/bonjour_publisher.h"
#include "../config/iscsi_config.h"
#include "../storage/disk_manager.h"
#include "../storage/virtual_disk_store.h"
#include "../lun/lun_manager.h"
#include "../iscsi/iscsi_target.h"
#include "../iscsi/iscsi_target_session.h"
#include "../config/target_config_manager.h"
#include "../../shared/iscsi/iscsi_logger.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>

namespace {

struct TargetRuntime {
    std::unique_ptr<DiskManager> diskManager;
    std::unique_ptr<TargetConfigManager> configManager;
    std::unique_ptr<IscsiTarget> target;
    // Bonjour publisher — publishes each TargetPersistentConfig as an
    // _iscsi._tcp.local. service instance.  Auto-updated from the target
    // lifecycle hooks below (add/remove/update/restore/start/stop portal).
    std::unique_ptr<BonjourPublisher> bonjourPublisher;
    std::mutex lock;

    TargetRuntime()
        : diskManager(std::make_unique<DiskManager>()),
          configManager(std::make_unique<TargetConfigManager>()),
          target(std::make_unique<IscsiTarget>(diskManager.get(), configManager.get())),
          bonjourPublisher(std::make_unique<BonjourPublisher>()) {}

    // Called with `lock` held.  Re-publishes all persisted targets through
    // the Bonjour publisher.  Used when the portal starts and after
    // restore_config pulls in the on-disk target set.
    void republishAllTargetsLocked() {
        if (!bonjourPublisher || !configManager) {
            return;
        }
        for (const auto& tc : configManager->targetConfigs()) {
            if (!tc.enabled) {
                continue;
            }
            bonjourPublisher->publishTarget(
                tc.targetName,
                tc.alias,
                tc.listenAddress,
                tc.listenPort,
                /*tpgt*/ 1,
                tc.authConfig.chapRequired);
        }
    }
};

static const char* safe_cstr(const char* value, const char* fallback) {
    if (value == nullptr || value[0] == '\0') {
        return fallback;
    }
    return value;
}

} // namespace

extern "C" void* cetusiscsi_runtime_create(void) {
    try {
        return new TargetRuntime();
    } catch (...) {
        return nullptr;
    }
}

extern "C" void cetusiscsi_runtime_destroy(void* handle) {
    if (handle == nullptr) {
        return;
    }

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    {
        std::lock_guard<std::mutex> guard(runtime->lock);
        // Tear down Bonjour first — the dns_sd runloop thread holds refs
        // that would outlive the portal otherwise.
        if (runtime->bonjourPublisher) {
            runtime->bonjourPublisher->stop();
        }
        if (runtime->target) {
            runtime->target->stopPortal();
        }
    }
    delete runtime;
}

extern "C" bool cetusiscsi_runtime_start_portal(void* handle, const char* address, uint16_t port) {
    if (handle == nullptr) {
        return false;
    }

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->target) {
        return false;
    }

    if (runtime->target->isPortalRunning()) {
        return true;
    }

    const std::string addr = safe_cstr(address, "0.0.0.0");
    const uint16_t listenPort = (port == 0) ? 3260 : port;
    bool ok = runtime->target->startPortal(addr, listenPort);

    // When the portal comes up, bring Bonjour up with it so every persisted
    // target gets re-advertised on the live network. Seed publisher state
    // from the persisted IscsiConfig first so the UI toggle survives
    // restarts.
    if (ok && runtime->bonjourPublisher) {
        const IscsiConfig& cfg = runtime->configManager->iscsiConfig();
        runtime->bonjourPublisher->setServicePrefix(cfg.bonjour.servicePrefix);
        runtime->bonjourPublisher->setEnabled(cfg.bonjour.enabled);
        if (cfg.bonjour.enabled) {
            runtime->bonjourPublisher->start();
            runtime->republishAllTargetsLocked();
        }
    }
    return ok;
}

extern "C" void cetusiscsi_runtime_stop_portal(void* handle) {
    if (handle == nullptr) {
        return;
    }

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    // Tear down Bonjour COMPLETELY (stop the runloop thread
    // too) before taking down the TCP portal.
    //
    // Previously we called `unpublishAll()` here, which only deregisters
    // the DNSServiceRefs and leaves the runloop thread running.  On
    // sandboxed macOS that thread could be mid-DNSServiceRegister under
    // `m_mutex` for the first-call XPC setup / Local Network privacy
    // prompt, in which case `unpublishAll()` would deadlock waiting for
    // `m_mutex` and the GUI "Stop Portal" button would freeze.  See the
    // matching fix in `BonjourPublisher::runloopThreadMain()` (register
    // calls moved out from under the mutex) and `BonjourPublisher::stop()`
    // (bounded-time join with detach fallback) for the full story.
    //
    // `stop()` keeps the in-memory `m_entries` list intact — only the
    // DNSServiceRefs are torn down — so the next `start_portal` still
    // re-advertises exactly the same target set via the
    // `republishAllTargetsLocked()` + re-start sequence.
    if (runtime->bonjourPublisher) {
        runtime->bonjourPublisher->stop();
    }
    if (runtime->target) {
        runtime->target->stopPortal();
    }
}

extern "C" bool cetusiscsi_runtime_is_portal_running(void* handle) {
    if (handle == nullptr) {
        return false;
    }

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    return runtime->target && runtime->target->isPortalRunning();
}

extern "C" bool cetusiscsi_runtime_add_target(void* handle,
                                           const char* iqn,
                                           const char* alias,
                                           const char* listen_address,
                                           uint16_t listen_port,
                                           bool chap_required,
                                           const char* chap_username,
                                           const char* chap_secret,
                                           bool mutual_chap_enabled,
                                           const char* mutual_chap_username,
                                           const char* mutual_chap_secret) {
    if (handle == nullptr || iqn == nullptr || iqn[0] == '\0') {
        return false;
    }

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->target) {
        return false;
    }

    TargetConfig config;
    config.targetName = iqn;
    config.alias = safe_cstr(alias, "");
    config.listenAddress = safe_cstr(listen_address, "0.0.0.0");
    config.listenPort = (listen_port == 0) ? 3260 : listen_port;
    config.authConfig.chapRequired = chap_required;
    config.authConfig.chapUsername = safe_cstr(chap_username, "");
    config.authConfig.chapSecret = safe_cstr(chap_secret, "");
    config.authConfig.mutualChapEnabled = mutual_chap_enabled;
    config.authConfig.mutualChapUsername = safe_cstr(mutual_chap_username, "");
    config.authConfig.mutualChapSecret = safe_cstr(mutual_chap_secret, "");

    if (runtime->target->hasTarget(config.targetName)) {
        runtime->target->updateTarget(config);
        // Persist updated config
        if (TargetPersistentConfig* pc = runtime->configManager->findTargetConfig(config.targetName)) {
            pc->alias = config.alias;
            pc->authConfig = config.authConfig;
            pc->listenAddress = config.listenAddress;
            pc->listenPort = config.listenPort;
            runtime->configManager->updateTargetConfig(*pc);
        }
        // Re-advertise with possibly new alias / port / auth flags.  The
        // publisher internally deregisters the prior DNSServiceRef first,
        // so initiators see the change immediately.
        if (runtime->bonjourPublisher) {
            runtime->bonjourPublisher->publishTarget(
                config.targetName,
                config.alias,
                config.listenAddress,
                config.listenPort,
                /*tpgt*/ 1,
                config.authConfig.chapRequired);
        }
        return true;
    }

    bool ok = runtime->target->addTarget(config);
    if (ok) {
        TargetPersistentConfig pc;
        pc.targetName = config.targetName;
        pc.alias = config.alias;
        pc.authConfig = config.authConfig;
        pc.enabled = true;
        pc.listenAddress = config.listenAddress;
        pc.listenPort = config.listenPort;
        runtime->configManager->addTargetConfig(pc);

        // Publish the new target on Bonjour.  Safe no-op when the publisher
        // is disabled or the portal isn't running yet — the entry is
        // remembered and re-registered on the next enable/start transition.
        if (runtime->bonjourPublisher) {
            runtime->bonjourPublisher->publishTarget(
                config.targetName,
                config.alias,
                config.listenAddress,
                config.listenPort,
                /*tpgt*/ 1,
                config.authConfig.chapRequired);
        }
    }
    return ok;
}

extern "C" bool cetusiscsi_runtime_remove_target(void* handle, const char* iqn) {
    if (handle == nullptr || iqn == nullptr || iqn[0] == '\0') {
        return false;
    }

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->target || !runtime->target->hasTarget(iqn)) {
        return false;
    }
    runtime->target->removeTarget(iqn);
    runtime->configManager->removeTargetConfig(iqn);
    // Pull the target off Bonjour so browsing initiators stop seeing it.
    if (runtime->bonjourPublisher) {
        runtime->bonjourPublisher->unpublishTarget(iqn);
    }
    return true;
}

extern "C" bool cetusiscsi_runtime_add_disk(void* handle,
                                         const char* disk_id,
                                         int disk_type,
                                         const char* file_path,
                                         uint64_t size_bytes,
                                         uint32_t block_size,
                                         const char* alias) {
    if (handle == nullptr || disk_id == nullptr || disk_id[0] == '\0') return false;

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->diskManager) return false;

    const std::string id(disk_id);
    const std::string path = safe_cstr(file_path, "");
    const std::string diskAlias = safe_cstr(alias, "");
    const uint32_t bs = (block_size == 0) ? 512 : block_size;

    bool ok = false;
    DiskType dt = DiskType_RamDisk;

    switch (disk_type) {
    case 0:  // RAM disk
        ok = runtime->diskManager->addRamDisk(id, size_bytes, bs, diskAlias);
        dt = DiskType_RamDisk;
        break;
    case 1:  // Virtual disk (new file)
        ok = runtime->diskManager->addVirtualDisk(id, path, size_bytes, bs, diskAlias);
        dt = DiskType_VirtualDisk;
        break;
    case 2:  // Virtual disk (existing file)
        ok = runtime->diskManager->addExistingVirtualDisk(id, path, bs, diskAlias);
        dt = DiskType_VirtualDisk;
        break;
    case 3:  // Physical disk
        ok = runtime->diskManager->addPhysicalDisk(id, path, bs, diskAlias);
        dt = DiskType_PhysicalDisk;
        break;
    case 4:  // CD-ROM
        ok = runtime->diskManager->addCdromDisk(id, path, (block_size == 0) ? 2048 : bs, diskAlias);
        dt = DiskType_CDROM;
        break;
    case 5:  // Tape (file)
        ok = runtime->diskManager->addTapeDisk(id, path, size_bytes, bs, diskAlias);
        dt = DiskType_Tape;
        break;
    case 6:  // Tape (RAM)
        ok = runtime->diskManager->addTapeRam(id, size_bytes, bs, diskAlias);
        dt = DiskType_Tape;
        break;
    case 7:  // Tape (physical)
        ok = runtime->diskManager->addTapePhysical(id, path, bs, diskAlias);
        dt = DiskType_Tape;
        break;
    case 8:  // Tape (existing)
        ok = runtime->diskManager->addExistingTape(id, path, bs, diskAlias);
        dt = DiskType_Tape;
        break;
    default:
        return false;
    }

    if (ok) {
        DiskPersistentConfig dc;
        dc.diskId = id;
        dc.type = dt;
        dc.filePath = path;
        dc.sizeBytes = size_bytes;
        dc.blockSize = bs;
        dc.alias = diskAlias;
        dc.serialNumber = DiskManager::generateSerialNumber(id);
        runtime->configManager->addDiskConfig(dc);
    }
    return ok;
}

extern "C" bool cetusiscsi_runtime_remove_disk(void* handle, const char* disk_id) {
    if (handle == nullptr || disk_id == nullptr || disk_id[0] == '\0') return false;

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->diskManager) return false;

    bool ok = runtime->diskManager->removeDisk(disk_id);
    if (ok) {
        runtime->configManager->removeDiskConfig(disk_id);
    }
    return ok;
}

extern "C" bool cetusiscsi_runtime_map_lun(void* handle,
                                        const char* target_iqn,
                                        uint64_t lun_id,
                                        const char* disk_id,
                                        bool read_only,
                                        const char* alias) {
    if (handle == nullptr || target_iqn == nullptr || disk_id == nullptr) return false;

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->target) return false;

    LunManager* lunMgr = runtime->target->lunManager(target_iqn);
    if (!lunMgr) {
        IscsiLogger::instance()->error("Bridge", std::string("map_lun: no LunManager for target ") + target_iqn);
        return false;
    }

    const std::string lunAlias = safe_cstr(alias, "");
    bool ok = lunMgr->addLun(lun_id, disk_id, read_only, lunAlias);
    if (ok) {
        // Persist LUN mapping in target config
        TargetPersistentConfig* pc = runtime->configManager->findTargetConfig(target_iqn);
        if (pc) {
            LunPersistentConfig lc;
            lc.lunId = lun_id;
            lc.diskId = disk_id;
            lc.readOnly = read_only;
            lc.alias = lunAlias;
            lc.online = true;
            pc->luns.push_back(lc);
            runtime->configManager->updateTargetConfig(*pc);
        }
    }
    return ok;
}

extern "C" bool cetusiscsi_runtime_unmap_lun(void* handle,
                                          const char* target_iqn,
                                          uint64_t lun_id) {
    if (handle == nullptr || target_iqn == nullptr) return false;

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->target) return false;

    LunManager* lunMgr = runtime->target->lunManager(target_iqn);
    if (!lunMgr) return false;

    bool ok = lunMgr->removeLun(lun_id);
    if (ok) {
        TargetPersistentConfig* pc = runtime->configManager->findTargetConfig(target_iqn);
        if (pc) {
            pc->luns.erase(
                std::remove_if(pc->luns.begin(), pc->luns.end(),
                    [lun_id](const LunPersistentConfig& lc) { return lc.lunId == lun_id; }),
                pc->luns.end());
            runtime->configManager->updateTargetConfig(*pc);
        }
    }
    return ok;
}

// Helper to safely copy string into buffer
static void safe_strncpy(char* buf, int buf_len, const std::string& src) {
    if (!buf || buf_len <= 0) return;
    size_t len = std::min(src.size(), static_cast<size_t>(buf_len - 1));
    std::memcpy(buf, src.c_str(), len);
    buf[len] = '\0';
}

extern "C" void cetusiscsi_runtime_restore_config(void* handle) {
    if (handle == nullptr) return;

    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->configManager || !runtime->diskManager || !runtime->target) return;

    // 1. Restore disks
    const auto diskConfigs = runtime->configManager->diskConfigs();
    for (const auto& dc : diskConfigs) {
        bool ok = false;
        if (dc.type == DiskType_RamDisk) {
            ok = runtime->diskManager->addRamDisk(dc.diskId, dc.sizeBytes, dc.blockSize, dc.alias);
        } else if (dc.type == DiskType_VirtualDisk) {
            // Try existing file first, then create new
            std::ifstream test(dc.filePath);
            if (test.good()) {
                test.close();
                ok = runtime->diskManager->addExistingVirtualDisk(dc.diskId, dc.filePath, dc.blockSize, dc.alias);
            } else {
                ok = runtime->diskManager->addVirtualDisk(dc.diskId, dc.filePath, dc.sizeBytes, dc.blockSize, dc.alias);
            }
        } else if (dc.type == DiskType_PhysicalDisk) {
            ok = runtime->diskManager->addPhysicalDisk(dc.diskId, dc.filePath, dc.blockSize, dc.alias);
        } else if (dc.type == DiskType_CDROM) {
            std::ifstream test(dc.filePath);
            if (test.good()) {
                test.close();
                ok = runtime->diskManager->addCdromDisk(dc.diskId, dc.filePath, dc.blockSize, dc.alias);
            }
        } else if (dc.type == DiskType_Tape) {
            if (dc.filePath.empty()) {
                ok = runtime->diskManager->addTapeRam(dc.diskId, dc.sizeBytes, dc.blockSize, dc.alias);
            } else if (dc.filePath.rfind("/dev/", 0) == 0) {
                ok = runtime->diskManager->addTapePhysical(dc.diskId, dc.filePath, dc.blockSize, dc.alias);
            } else {
                std::ifstream test(dc.filePath);
                if (test.good()) {
                    test.close();
                    ok = runtime->diskManager->addExistingTape(dc.diskId, dc.filePath, dc.blockSize, dc.alias);
                } else {
                    ok = runtime->diskManager->addTapeDisk(dc.diskId, dc.filePath, dc.sizeBytes, dc.blockSize, dc.alias);
                }
            }
        }

        if (ok) {
            // Restore serial number
            VirtualDiskStore* store = runtime->diskManager->diskStore(dc.diskId);
            if (store && !dc.serialNumber.empty()) {
                store->setSerialNumber(dc.serialNumber);
            }
            IscsiLogger::instance()->info("Storage", "Loaded storage: " + dc.diskId);
        } else {
            IscsiLogger::instance()->warn("Storage", "Failed to load storage: " + dc.diskId);
        }
    }

    // 2. Restore targets and LUN mappings
    const auto targetConfigs = runtime->configManager->targetConfigs();
    for (const auto& tc : targetConfigs) {
        TargetConfig config;
        config.targetName = tc.targetName;
        config.alias = tc.alias;
        config.authConfig = tc.authConfig;
        config.enabled = tc.enabled;
        config.listenAddress = tc.listenAddress;
        config.listenPort = tc.listenPort;

        if (runtime->target->addTarget(config)) {
            LunManager* lm = runtime->target->lunManager(tc.targetName);
            if (lm) {
                for (const auto& lc : tc.luns) {
                    lm->addLun(lc.lunId, lc.diskId, lc.readOnly, lc.alias);
                }
            }
            IscsiLogger::instance()->info("Target", "Loaded target: " + tc.targetName);
        }
    }

    // 3. Apply persisted Bonjour settings and re-advertise every loaded
    //    target.  Note that publishTarget() caches the entry even when the
    //    portal is not yet running; they will be registered on the network
    //    at start_portal time.
    if (runtime->bonjourPublisher) {
        const IscsiConfig& cfg = runtime->configManager->iscsiConfig();
        runtime->bonjourPublisher->setServicePrefix(cfg.bonjour.servicePrefix);
        runtime->bonjourPublisher->setEnabled(cfg.bonjour.enabled);
        runtime->republishAllTargetsLocked();
    }
}

extern "C" int cetusiscsi_runtime_get_target_count(void* handle) {
    if (!handle) return 0;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    return static_cast<int>(runtime->configManager->targetConfigs().size());
}

extern "C" bool cetusiscsi_runtime_get_target_info(void* handle, int index,
                                                char* iqn_buf, int iqn_buf_len,
                                                char* alias_buf, int alias_buf_len,
                                                char* listen_addr_buf, int listen_addr_buf_len,
                                                uint16_t* listen_port,
                                                bool* chap_required) {
    if (!handle) return false;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    const auto& configs = runtime->configManager->targetConfigs();
    if (index < 0 || index >= static_cast<int>(configs.size())) return false;
    const auto& tc = configs[index];
    safe_strncpy(iqn_buf, iqn_buf_len, tc.targetName);
    safe_strncpy(alias_buf, alias_buf_len, tc.alias);
    safe_strncpy(listen_addr_buf, listen_addr_buf_len, tc.listenAddress);
    if (listen_port) *listen_port = tc.listenPort;
    if (chap_required) *chap_required = tc.authConfig.chapRequired;
    return true;
}

extern "C" bool cetusiscsi_runtime_get_target_auth(void* handle, int index,
                                                char* chap_user_buf, int chap_user_len,
                                                char* chap_secret_buf, int chap_secret_len,
                                                bool* mutual_enabled,
                                                char* mutual_user_buf, int mutual_user_len,
                                                char* mutual_secret_buf, int mutual_secret_len) {
    if (!handle) return false;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    const auto& configs = runtime->configManager->targetConfigs();
    if (index < 0 || index >= static_cast<int>(configs.size())) return false;
    const auto& a = configs[index].authConfig;
    safe_strncpy(chap_user_buf, chap_user_len, a.chapUsername);
    safe_strncpy(chap_secret_buf, chap_secret_len, a.chapSecret);
    if (mutual_enabled) *mutual_enabled = a.mutualChapEnabled;
    safe_strncpy(mutual_user_buf, mutual_user_len, a.mutualChapUsername);
    safe_strncpy(mutual_secret_buf, mutual_secret_len, a.mutualChapSecret);
    return true;
}

extern "C" int cetusiscsi_runtime_get_disk_count(void* handle) {
    if (!handle) return 0;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    return static_cast<int>(runtime->configManager->diskConfigs().size());
}

extern "C" bool cetusiscsi_runtime_get_disk_info(void* handle, int index,
                                              char* disk_id_buf, int disk_id_buf_len,
                                              int* disk_type,
                                              char* file_path_buf, int file_path_buf_len,
                                              uint64_t* size_bytes,
                                              uint32_t* block_size,
                                              char* alias_buf, int alias_buf_len) {
    if (!handle) return false;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    const auto& configs = runtime->configManager->diskConfigs();
    if (index < 0 || index >= static_cast<int>(configs.size())) return false;
    const auto& dc = configs[index];
    safe_strncpy(disk_id_buf, disk_id_buf_len, dc.diskId);
    safe_strncpy(file_path_buf, file_path_buf_len, dc.filePath);
    safe_strncpy(alias_buf, alias_buf_len, dc.alias);
    if (disk_type) *disk_type = static_cast<int>(dc.type);
    if (size_bytes) *size_bytes = dc.sizeBytes;
    if (block_size) *block_size = dc.blockSize;
    return true;
}

extern "C" int cetusiscsi_runtime_get_lun_count(void* handle, const char* target_iqn) {
    if (!handle || !target_iqn) return 0;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    TargetPersistentConfig* pc = runtime->configManager->findTargetConfig(target_iqn);
    if (!pc) return 0;
    return static_cast<int>(pc->luns.size());
}

extern "C" bool cetusiscsi_runtime_get_lun_info(void* handle, const char* target_iqn, int index,
                                             uint64_t* lun_id,
                                             char* disk_id_buf, int disk_id_buf_len,
                                             bool* read_only,
                                             char* alias_buf, int alias_buf_len) {
    if (!handle || !target_iqn) return false;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    TargetPersistentConfig* pc = runtime->configManager->findTargetConfig(target_iqn);
    if (!pc || index < 0 || index >= static_cast<int>(pc->luns.size())) return false;
    const auto& lc = pc->luns[index];
    if (lun_id) *lun_id = lc.lunId;
    safe_strncpy(disk_id_buf, disk_id_buf_len, lc.diskId);
    if (read_only) *read_only = lc.readOnly;
    safe_strncpy(alias_buf, alias_buf_len, lc.alias);
    return true;
}

// I/O statistics — per-disk (from VirtualDiskStore atomic counters)
extern "C" bool cetusiscsi_runtime_get_disk_stats(void* handle, const char* disk_id,
                                               uint64_t* bytes_read,
                                               uint64_t* bytes_written,
                                               uint64_t* read_ops,
                                               uint64_t* write_ops) {
    if (!handle || !disk_id) return false;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    if (!runtime->diskManager) return false;
    return runtime->diskManager->diskStats(disk_id,
                                           bytes_read,
                                           bytes_written,
                                           read_ops,
                                           write_ops);
}

// Session count for a specific target
extern "C" int cetusiscsi_runtime_get_session_count(void* handle, const char* target_iqn) {
    if (!handle || !target_iqn) return 0;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    if (!runtime->target) return 0;
    return runtime->target->sessionCountForTarget(target_iqn);
}

// Session info for a specific target (index-based iteration)
extern "C" bool cetusiscsi_runtime_get_session_info(void* handle, const char* target_iqn, int index,
                                                 char* initiator_name_buf, int initiator_name_buf_len,
                                                 char* initiator_addr_buf, int initiator_addr_buf_len,
                                                 uint16_t* initiator_port,
                                                 uint64_t* bytes_read,
                                                 uint64_t* bytes_written,
                                                 uint32_t* command_count,
                                                 uint32_t* outstanding_command_count,
                                                 char* isid_hex_buf, int isid_hex_buf_len,
                                                 uint16_t* tsih,
                                                 uint8_t* session_state,
                                                 uint32_t* stat_sn,
                                                 uint32_t* exp_cmd_sn,
                                                 uint32_t* max_cmd_sn,
                                                 uint32_t* max_recv_data_segment_length,
                                                 uint32_t* max_burst_length,
                                                 uint32_t* first_burst_length,
                                                 bool* initial_r2t,
                                                 bool* immediate_data,
                                                 int32_t* max_outstanding_r2t,
                                                 int32_t* error_recovery_level,
                                                 bool* header_digest,
                                                 bool* data_digest,
                                                 int32_t* command_window_size,
                                                 int32_t* default_time2wait,
                                                 int32_t* default_time2retain,
                                                 int32_t* max_conn_per_session,
                                                 double* connected_seconds) {
    if (!handle || !target_iqn) return false;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    if (!runtime->target) return false;

    auto sessions = runtime->target->sessionSnapshotsForTarget(target_iqn);
    if (index < 0 || index >= static_cast<int>(sessions.size())) return false;

    const TargetSessionSnapshot& s = sessions[index];
    safe_strncpy(initiator_name_buf, initiator_name_buf_len, s.initiatorName);
    safe_strncpy(initiator_addr_buf, initiator_addr_buf_len, s.initiatorAddress);
    if (initiator_port)  *initiator_port  = s.initiatorPort;
    if (bytes_read)      *bytes_read      = s.bytesRead;
    if (bytes_written)   *bytes_written   = s.bytesWritten;
    if (command_count)   *command_count   = s.commandCount;
    if (outstanding_command_count) *outstanding_command_count = s.outstandingCommandCount;
    safe_strncpy(isid_hex_buf, isid_hex_buf_len, s.isidHex);
    if (tsih)            *tsih            = s.tsih;
    if (session_state)   *session_state   = s.sessionState;
    if (stat_sn)         *stat_sn         = s.statSN;
    if (exp_cmd_sn)      *exp_cmd_sn      = s.expCmdSN;
    if (max_cmd_sn)      *max_cmd_sn      = s.maxCmdSN;
    if (max_recv_data_segment_length) *max_recv_data_segment_length = s.maxRecvDataSegmentLength;
    if (max_burst_length)    *max_burst_length    = s.maxBurstLength;
    if (first_burst_length)  *first_burst_length  = s.firstBurstLength;
    if (initial_r2t)         *initial_r2t         = s.initialR2T;
    if (immediate_data)      *immediate_data      = s.immediateData;
    if (max_outstanding_r2t) *max_outstanding_r2t = s.maxOutstandingR2T;
    if (error_recovery_level)*error_recovery_level= s.errorRecoveryLevel;
    if (header_digest)       *header_digest       = s.headerDigest;
    if (data_digest)         *data_digest         = s.dataDigest;
    if (command_window_size) *command_window_size  = s.commandWindowSize;
    if (default_time2wait)   *default_time2wait   = s.defaultTime2Wait;
    if (default_time2retain) *default_time2retain = s.defaultTime2Retain;
    if (max_conn_per_session)*max_conn_per_session= s.maxConnPerSession;
    if (connected_seconds)   *connected_seconds   = s.connectedSeconds;
    return true;
}

// ---------- Bonjour / mDNS runtime control ----------
//
// These entry points are called from the Swift settings UI so the user can
// toggle Bonjour publishing on/off and change the display-name prefix
// without restarting the target.  Changes take effect immediately: the
// publisher internally re-registers every remembered IQN under the new
// settings.

extern "C" bool cetusiscsi_runtime_get_bonjour_enabled(void* handle) {
    if (!handle) return false;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    return runtime->bonjourPublisher && runtime->bonjourPublisher->enabled();
}

extern "C" void cetusiscsi_runtime_set_bonjour_enabled(void* handle, bool enabled) {
    if (!handle) return;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->bonjourPublisher) return;

    // Mirror into the persisted IscsiConfig so the toggle survives restart.
    if (runtime->configManager) {
        IscsiConfig& cfg = runtime->configManager->iscsiConfig();
        cfg.bonjour.enabled = enabled;
        runtime->configManager->setIscsiConfig(cfg);
    }

    runtime->bonjourPublisher->setEnabled(enabled);
    // On false→true we need to re-register every remembered target.
    // setEnabled() on the publisher handles the enable flag and will call
    // start() internally if needed, but the per-entry register has to come
    // from our current TargetConfig snapshot.
    if (enabled) {
        runtime->bonjourPublisher->start();
        runtime->republishAllTargetsLocked();
    }
}

extern "C" bool cetusiscsi_runtime_get_bonjour_service_prefix(void* handle,
                                                           char* buf, int buf_len) {
    if (!handle || !buf || buf_len <= 0) return false;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->bonjourPublisher) return false;
    safe_strncpy(buf, buf_len, runtime->bonjourPublisher->servicePrefix());
    return true;
}

extern "C" void cetusiscsi_runtime_set_bonjour_service_prefix(void* handle,
                                                           const char* prefix) {
    if (!handle || !prefix) return;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->bonjourPublisher) return;

    // Persist the new prefix — drives display-name for every subsequent
    // publishTarget() as well as future restarts.
    if (runtime->configManager) {
        IscsiConfig& cfg = runtime->configManager->iscsiConfig();
        cfg.bonjour.servicePrefix = prefix;
        runtime->configManager->setIscsiConfig(cfg);
    }

    // The publisher itself walks its entries and re-registers every IQN
    // under the new name — DNS-SD has no rename, so that's the only way.
    runtime->bonjourPublisher->setServicePrefix(prefix);
}

extern "C" int cetusiscsi_runtime_get_bonjour_active_count(void* handle) {
    if (!handle) return 0;
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    if (!runtime->bonjourPublisher) return 0;
    return static_cast<int>(runtime->bonjourPublisher->activeCount());
}

extern "C" void cetusiscsi_runtime_set_log_callback(void* handle, cetusiscsi_log_callback_t callback) {
    (void)handle;  // callback is registered on the global singleton logger

    if (callback == nullptr) {
        IscsiLogger::instance()->setLogCallback(nullptr);
        return;
    }

    IscsiLogger::instance()->setLogCallback([callback](const LogEntry& entry) {
        std::string levelStr = IscsiLogger::levelToString(entry.level);
        const char* category = entry.category.empty() ? "-" : entry.category.c_str();
        const char* direction = entry.direction.empty() ? "-" : entry.direction.c_str();

        // App-side terminal mirror: when launched from a terminal, logs stay visible there too.
        std::fprintf(stderr,
                     "[%s] [%s] [%s] %s\n",
                     levelStr.c_str(),
                     category,
                     direction,
                     entry.message.c_str());
        std::fflush(stderr);

        callback(levelStr.c_str(),
                 entry.category.c_str(),
                 entry.direction.c_str(),
                 entry.message.c_str());
    });
}

extern "C" bool cetusiscsi_runtime_reload_iscsi_config(void* handle) {
    if (handle == nullptr) {
        return false;
    }
    TargetRuntime* runtime = static_cast<TargetRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    return runtime->target && runtime->target->reloadIscsiConfig();
}
