#pragma once

// ============================================================================
// BonjourPublisher — Advertise iSCSI targets via DNS-SD / mDNS (_iscsi._tcp)
// ============================================================================
//
// One Bonjour service instance is registered per published IQN.  Initiators
// that browse _iscsi._tcp.local. discover those instances and can ask the
// target for a discovery session without typing an IP address.
//
// TXT record keys (RFC 6763 §6):
//   version=1                  Advertised record version (bump on format change)
//   iqn=<iqn>                  Full iSCSI Qualified Name of the target
//   tpgt=<num>                 Target Portal Group Tag (1 unless overridden)
//   auth=<none|chap>           Whether CHAP is required for login
//
// Lifecycle:
//   - start() grabs the dns_sd runloop thread.  publishTarget() actually
//     registers each IQN.  unpublishTarget() drops one.  setEnabled(false)
//     unpublishes all and stops.  stop() tears down the thread.
//   - All entry points are safe to call before start()/after stop() — they
//     just buffer or drop without side effects.
//
// macOS note: DNSServiceRegister under the app sandbox requires the
// com.apple.security.network.server entitlement, which SwiftISCSI-Target has.
// No Info.plist key is required for publishing (NSBonjourServices is only
// needed for browsing).  macOS 15+ Local Network privacy prompt is covered by
// NSLocalNetworkUsageDescription in the target's Info.plist.

#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#ifdef __APPLE__
#include <dns_sd.h>
#endif

class BonjourPublisher {
public:
    BonjourPublisher();
    ~BonjourPublisher();

    // Non-copyable/movable — holds threads and kernel refs.
    BonjourPublisher(const BonjourPublisher&) = delete;
    BonjourPublisher& operator=(const BonjourPublisher&) = delete;

    // Start the background dns_sd processing thread.  No-op if already
    // running or if enabled=false.  Returns true on success.
    bool start();

    // Stop and unpublish everything.  Safe to call from destructor.
    void stop();

    // Publish (or re-publish) one target instance.  Name is assembled as
    // "<servicePrefix> — <iqn>" (fallback to the IQN alone if prefix is
    // empty).  No-op when disabled; the entry is still remembered so it
    // will be published when setEnabled(true) is called later.
    void publishTarget(const std::string& iqn,
                       const std::string& alias,
                       const std::string& listenAddress,
                       uint16_t listenPort,
                       uint16_t tpgt,
                       bool authRequired);

    // Withdraw one published IQN.  Safe to call for unknown IQNs.
    void unpublishTarget(const std::string& iqn);

    // Withdraw every registration without forgetting them — used when the
    // portal stops.  The next start()/publishTarget() reinstalls them.
    void unpublishAll();

    // Master enable/disable.  On transition false→true, all remembered
    // targets are re-registered.  On true→false, all are withdrawn.
    void setEnabled(bool enabled);
    bool enabled() const { return m_enabled.load(); }

    // UI-configurable display-name prefix (default "iSCSI Target").
    void setServicePrefix(const std::string& prefix);
    std::string servicePrefix() const;

    // Count of currently registered Bonjour instances — for diagnostics.
    size_t activeCount() const;

private:
    // Remembered per-target parameters.  Used to re-register when the
    // publisher is re-enabled or the service prefix changes.
    struct Entry {
        std::string iqn;
        std::string alias;
        std::string listenAddress;
        uint16_t    listenPort = 3260;
        uint16_t    tpgt = 1;
        bool        authRequired = false;

#ifdef __APPLE__
        DNSServiceRef sdRef = nullptr;  // nullptr when not currently registered
#endif
    };

    // Build the RFC 6763 TXT record payload for an entry.  Caller receives
    // the raw bytes; the layout is key=value tuples each prefixed with a
    // single-byte length.  macOS dns_sd consumes this format directly.
    std::string buildTxtRecord(const Entry& entry) const;

    // Compose the full Bonjour service instance name (must be <=63 bytes).
    std::string instanceName(const Entry& entry) const;

#ifdef __APPLE__
    /*
     * `registerEntryLocked` was removed 2026-04-24: DNSServiceRegister
     * must not be called under `m_mutex` on sandboxed macOS because the
     * first call can block on mDNSResponder XPC setup / Local Network
     * privacy prompt, which used to freeze the GUI "Stop Portal" button.
     * The runloop now snapshots the entry under the lock and does the
     * register inline without holding it.
     */
    void deregisterEntryLocked(Entry& entry);

    // Background thread: polls DNSServiceProcessResult() for every active
    // DNSServiceRef.  On macOS each ref owns its own mach socket, so we
    // select() across all of them.
    void runloopThreadMain();

    // Kick the runloop thread when the active set changes.
    void wakeRunloopLocked();
#endif

    mutable std::mutex m_mutex;
    std::map<std::string, Entry> m_entries;   // keyed by IQN
    std::atomic<bool> m_enabled{true};
    std::string m_servicePrefix{"iSCSI Target"};

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopRequested{false};

    /*
     * 2026-04-24: Runloop exit coordination.  `stop()` used to just call
     * `std::thread::join()` which has no timeout.  In practice the
     * runloop can wedge inside DNSServiceRegister / DNSServiceProcessResult
     * on a sandboxed macOS target — the first register-call may block on
     * mDNSResponder XPC setup or the Local Network privacy prompt — and
     * that made the GUI "Stop Portal" button unresponsive.  The runloop
     * now publishes its exit via `m_threadExited` + `m_threadExitCv`, and
     * `stop()` waits with a bounded timeout (see implementation) before
     * falling back to `detach()` so the UI never hangs.
     */
    std::condition_variable m_threadExitCv;
    bool                    m_threadExited = false;

    /*
     * 2026-04-24: set true iff `stop()` had to fall back to
     * `detach()` because the runloop did not exit in time.  Once true,
     * `start()` refuses to spawn a second runloop thread — doing so
     * would race with the orphan on `m_wakePipe` / `m_entries` and is
     * worse than simply refusing.  The flag is cleared only by
     * destroying the publisher (i.e. restarting the app), which is also
     * what the WARN log recommends.
     */
    std::atomic<bool>       m_runloopOrphaned{false};

#ifdef __APPLE__
    std::thread m_runloopThread;
    int m_wakePipe[2]{-1, -1};  // self-pipe to interrupt select() on change
#endif
};
