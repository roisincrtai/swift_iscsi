#include "bonjour_publisher.h"

#include "../../shared/iscsi/iscsi_logger.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

#ifdef __APPLE__
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/select.h>
#include <unistd.h>
#endif

namespace {
constexpr const char* kServiceType = "_iscsi._tcp";
constexpr uint16_t kDefaultTpgt = 1;
}  // namespace

BonjourPublisher::BonjourPublisher() {
#ifdef __APPLE__
    m_wakePipe[0] = -1;
    m_wakePipe[1] = -1;
#endif
}

BonjourPublisher::~BonjourPublisher() {
    stop();
}

// ---------------------------------------------------------------------------
// Helpers — service instance name and TXT record assembly (RFC 6763)
// ---------------------------------------------------------------------------

std::string BonjourPublisher::instanceName(const Entry& entry) const {
    // Bonjour instance names are UTF-8 strings up to 63 bytes.  We prefer
    // "<prefix> — <iqn>" so users see "iSCSI Target — iqn.2026-…" in Finder's
    // Network browser, but fall back to alias/iqn alone if the combined
    // string would exceed the limit.
    const std::string prefix = servicePrefix();
    const std::string tail = entry.alias.empty() ? entry.iqn : entry.alias;
    std::string combined;
    if (prefix.empty()) {
        combined = tail;
    } else {
        combined = prefix + " \xE2\x80\x94 " + tail;  // em dash
    }

    // Truncate to 63 bytes without splitting a UTF-8 continuation byte.
    if (combined.size() > 63) {
        size_t cut = 63;
        while (cut > 0 && (static_cast<unsigned char>(combined[cut]) & 0xC0) == 0x80) {
            --cut;
        }
        combined.resize(cut);
    }
    return combined;
}

std::string BonjourPublisher::buildTxtRecord(const Entry& entry) const {
    // Build individual key=value strings first, then prefix each with a
    // single-byte length as required by mDNS TXT RDATA.
    std::vector<std::string> kvs;
    kvs.emplace_back("version=1");
    kvs.emplace_back("iqn=" + entry.iqn);
    kvs.emplace_back("tpgt=" + std::to_string(entry.tpgt == 0 ? kDefaultTpgt : entry.tpgt));
    kvs.emplace_back(std::string("auth=") + (entry.authRequired ? "chap" : "none"));
    if (!entry.alias.empty()) {
        kvs.emplace_back("alias=" + entry.alias);
    }

    std::string out;
    for (const auto& kv : kvs) {
        // Each individual record must be <=255 bytes.  Drop silently if a
        // pathological alias violates that; the iqn/tpgt/auth keys are
        // always short.
        if (kv.size() > 255) {
            continue;
        }
        out.push_back(static_cast<char>(kv.size()));
        out.append(kv);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Lifecycle — enable, service prefix, start, stop
// ---------------------------------------------------------------------------

void BonjourPublisher::setEnabled(bool enabled) {
    const bool previous = m_enabled.exchange(enabled);
    if (previous == enabled) {
        return;
    }

    if (!enabled) {
        // Withdraw everything, but keep the entries so we can re-register.
        unpublishAll();
        stop();
        IscsiLogger::instance()->info("Bonjour", "Publisher disabled");
    } else {
        IscsiLogger::instance()->info("Bonjour", "Publisher enabled");
        start();

#ifdef __APPLE__
        // Don't call DNSServiceRegister on the caller's thread — on
        // sandboxed macOS it can block on the mDNSResponder XPC handshake /
        // Local Network privacy prompt, which in turn depends on the UI
        // event loop that's usually calling us.  Just wake the runloop
        // thread; it will register every entry whose sdRef is still null.
        std::lock_guard<std::mutex> guard(m_mutex);
        wakeRunloopLocked();
#endif
    }
}

void BonjourPublisher::setServicePrefix(const std::string& prefix) {
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (m_servicePrefix == prefix) {
            return;
        }
        m_servicePrefix = prefix;
    }

#ifdef __APPLE__
    // Re-register every entry under the new name.  DNS-SD lacks a rename
    // primitive; drop and re-add is the canonical pattern.  Only the
    // deregister (synchronous DNSServiceRefDeallocate) happens here — the
    // register is deferred to the runloop thread so we never block the
    // caller on mDNSResponder XPC.
    if (!m_enabled.load()) {
        return;
    }
    std::lock_guard<std::mutex> guard(m_mutex);
    for (auto& kv : m_entries) {
        if (kv.second.sdRef != nullptr) {
            deregisterEntryLocked(kv.second);
        }
    }
    wakeRunloopLocked();
#endif
}

std::string BonjourPublisher::servicePrefix() const {
    std::lock_guard<std::mutex> guard(m_mutex);
    return m_servicePrefix;
}

size_t BonjourPublisher::activeCount() const {
#ifdef __APPLE__
    std::lock_guard<std::mutex> guard(m_mutex);
    size_t count = 0;
    for (const auto& kv : m_entries) {
        if (kv.second.sdRef != nullptr) {
            ++count;
        }
    }
    return count;
#else
    return 0;
#endif
}

bool BonjourPublisher::start() {
#ifdef __APPLE__
    if (!m_enabled.load()) {
        return false;
    }
    /*
     * 2026-04-24: refuse to start a second runloop when a previous one
     * was detached but never exited.  See `m_runloopOrphaned` comment.
     * The user will see Bonjour stop advertising; an app restart is the
     * recommended remedy.
     */
    if (m_runloopOrphaned.load()) {
        IscsiLogger::instance()->warn("Bonjour",
            "Refusing to start publisher — a previous runloop did not "
            "exit cleanly and is still orphaned.  Restart the app to "
            "re-enable Bonjour advertisement.");
        return false;
    }
    if (m_running.exchange(true)) {
        return true;  // already running
    }

    if (::pipe(m_wakePipe) != 0) {
        IscsiLogger::instance()->error("Bonjour", "Failed to create wake pipe");
        m_running.store(false);
        return false;
    }
    // Non-blocking so drain after select() never stalls.
    for (int fd : {m_wakePipe[0], m_wakePipe[1]}) {
        int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags >= 0) {
            ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }
    }

    m_stopRequested.store(false);
    /*
     * Reset the runloop-exit latch under `m_mutex` so `stop()`'s CV wait
     * always observes a consistent initial state.  Must be done BEFORE
     * spawning the thread, otherwise the thread could set it to true and
     * race against this reset.
     */
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_threadExited = false;
    }
    m_runloopThread = std::thread([this] { runloopThreadMain(); });
    IscsiLogger::instance()->info("Bonjour", "Publisher started");
    return true;
#else
    (void)kServiceType;
    return false;
#endif
}

void BonjourPublisher::stop() {
#ifdef __APPLE__
    if (!m_running.exchange(false)) {
        return;
    }

    m_stopRequested.store(true);
    if (m_wakePipe[1] >= 0) {
        const char b = 'x';
        ssize_t _ = ::write(m_wakePipe[1], &b, 1);
        (void)_;
    }

    /*
     * Bounded-time join.  The runloop signals `m_threadExited` under the
     * lock right before it returns; if it doesn't within
     * `kJoinTimeout` we assume it's wedged in a DNSServiceRegister /
     * DNSServiceProcessResult XPC call and detach() rather than freeze
     * the UI thread.  The stuck thread will still exit eventually and
     * take its DNSServiceRefs with it on process exit; leaking them is
     * the lesser evil compared to a frozen "Stop Portal" button.
     */
    constexpr auto kJoinTimeout = std::chrono::seconds(3);
    bool exitedCleanly = false;
    {
        std::unique_lock<std::mutex> lk(m_mutex);
        exitedCleanly = m_threadExitCv.wait_for(lk, kJoinTimeout,
                                                [this] { return m_threadExited; });
    }

    if (exitedCleanly) {
        if (m_runloopThread.joinable()) {
            m_runloopThread.join();
        }
        // Close any straggling DNSServiceRefs under the lock — safe now
        // that we know the runloop thread is not using them.
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            for (auto& kv : m_entries) {
                if (kv.second.sdRef != nullptr) {
                    DNSServiceRefDeallocate(kv.second.sdRef);
                    kv.second.sdRef = nullptr;
                }
            }
        }
        for (int& fd : m_wakePipe) {
            if (fd >= 0) {
                ::close(fd);
                fd = -1;
            }
        }
        IscsiLogger::instance()->info("Bonjour", "Publisher stopped");
    } else {
        /*
         * Runloop wedged.  Detach the std::thread so the process doesn't
         * terminate on destructor; leave the wake pipe OPEN (closing it
         * would give the live thread a bad fd) and DO NOT touch the
         * DNSServiceRefs — the runloop still owns them.  `m_entries` is
         * left as-is; the runloop's `toRegister` snapshot treats
         * `sdRef == nullptr` as the trigger to register, so the orphan
         * thread won't re-register entries that already have a live
         * ref.  This is the best we can do short of unsafe
         * ref-deallocation.
         */
        if (m_runloopThread.joinable()) {
            m_runloopThread.detach();
        }
        m_runloopOrphaned.store(true);
        IscsiLogger::instance()->warn("Bonjour",
            "Publisher runloop did not exit within 3s — detaching thread "
            "(DNS-SD handles may leak until process exit, but Stop Portal "
            "remains responsive).  Bonjour will stay OFF until the app "
            "is restarted.");
    }
#endif
}

// ---------------------------------------------------------------------------
// publishTarget / unpublishTarget / unpublishAll
// ---------------------------------------------------------------------------

void BonjourPublisher::publishTarget(const std::string& iqn,
                                     const std::string& alias,
                                     const std::string& listenAddress,
                                     uint16_t listenPort,
                                     uint16_t tpgt,
                                     bool authRequired) {
    if (iqn.empty()) {
        return;
    }

#ifdef __APPLE__
    std::lock_guard<std::mutex> guard(m_mutex);

    auto it = m_entries.find(iqn);
    if (it == m_entries.end()) {
        Entry entry;
        entry.iqn = iqn;
        entry.alias = alias;
        entry.listenAddress = listenAddress;
        entry.listenPort = (listenPort == 0) ? 3260 : listenPort;
        entry.tpgt = (tpgt == 0) ? kDefaultTpgt : tpgt;
        entry.authRequired = authRequired;
        it = m_entries.emplace(iqn, std::move(entry)).first;
    } else {
        // Re-published — update parameters and re-register.
        if (it->second.sdRef != nullptr) {
            deregisterEntryLocked(it->second);
        }
        it->second.alias = alias;
        it->second.listenAddress = listenAddress;
        it->second.listenPort = (listenPort == 0) ? 3260 : listenPort;
        it->second.tpgt = (tpgt == 0) ? kDefaultTpgt : tpgt;
        it->second.authRequired = authRequired;
    }

    // Defer DNSServiceRegister to the runloop thread — under the app
    // sandbox it can block for a long time on the first call of the
    // process (mDNSResponder XPC setup, Local Network privacy prompt).
    // The runloop picks up any entry whose sdRef is still null and
    // registers it without ever blocking the main thread.
    if (m_enabled.load() && m_running.load() && it->second.sdRef == nullptr) {
        wakeRunloopLocked();
    }
#else
    (void)alias;
    (void)listenAddress;
    (void)listenPort;
    (void)tpgt;
    (void)authRequired;
#endif
}

void BonjourPublisher::unpublishTarget(const std::string& iqn) {
#ifdef __APPLE__
    std::lock_guard<std::mutex> guard(m_mutex);
    auto it = m_entries.find(iqn);
    if (it == m_entries.end()) {
        return;
    }
    if (it->second.sdRef != nullptr) {
        deregisterEntryLocked(it->second);
        wakeRunloopLocked();
    }
    m_entries.erase(it);
#else
    (void)iqn;
#endif
}

void BonjourPublisher::unpublishAll() {
#ifdef __APPLE__
    std::lock_guard<std::mutex> guard(m_mutex);
    for (auto& kv : m_entries) {
        if (kv.second.sdRef != nullptr) {
            deregisterEntryLocked(kv.second);
        }
    }
    wakeRunloopLocked();
#endif
}

// ---------------------------------------------------------------------------
// macOS dns_sd backend
// ---------------------------------------------------------------------------

#ifdef __APPLE__

static void DNSSD_API registerReplyCallback(DNSServiceRef /*sdRef*/,
                                            DNSServiceFlags /*flags*/,
                                            DNSServiceErrorType errorCode,
                                            const char* name,
                                            const char* regtype,
                                            const char* domain,
                                            void* /*context*/) {
    if (errorCode == kDNSServiceErr_NoError) {
        IscsiLogger::instance()->info("Bonjour",
            std::string("Registered: ") + (name ? name : "") + "."
                + (regtype ? regtype : "") + (domain ? domain : ""));
    } else {
        IscsiLogger::instance()->warn("Bonjour",
            "DNSServiceRegister callback error=" + std::to_string(errorCode));
    }
}

/*
 * `registerEntryLocked` was removed 2026-04-24: the runloop now calls
 * DNSServiceRegister inline on a pre-snapshotted copy of the Entry so the
 * potentially-blocking XPC call never holds `m_mutex`.  See
 * `runloopThreadMain` for the replacement register path.
 */

void BonjourPublisher::deregisterEntryLocked(Entry& entry) {
    if (entry.sdRef == nullptr) {
        return;
    }
    DNSServiceRefDeallocate(entry.sdRef);
    entry.sdRef = nullptr;
    IscsiLogger::instance()->info("Bonjour", "Deregistered " + entry.iqn);
}

void BonjourPublisher::wakeRunloopLocked() {
    if (m_wakePipe[1] < 0) {
        return;
    }
    const char b = 'w';
    ssize_t _ = ::write(m_wakePipe[1], &b, 1);
    (void)_;
}

void BonjourPublisher::runloopThreadMain() {
    while (!m_stopRequested.load()) {
        /*
         * 1. Register any entries queued by publishTarget/setEnabled/
         *    setServicePrefix on other threads.
         *
         *    IMPORTANT (2026-04-24): DNSServiceRegister MUST NOT be called
         *    under `m_mutex`.  On sandboxed macOS the first call of the
         *    process can block for seconds on mDNSResponder XPC setup or
         *    the Local Network privacy prompt — and any caller that tries
         *    to grab `m_mutex` (e.g. `unpublishAll()` driven by the GUI
         *    "Stop Portal" button) would be stuck behind us for that
         *    entire time.
         *
         *    Pattern: snapshot the set of IQNs that need registration
         *    under the lock, release the lock, call DNSServiceRegister
         *    per-IQN outside the lock, then re-acquire briefly to install
         *    the resulting sdRef.  If the entry was erased or already
         *    registered in between, drop the new ref to avoid a leak.
         */
        std::vector<std::string> toRegister;
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            if (m_enabled.load()) {
                for (auto& kv : m_entries) {
                    if (kv.second.sdRef == nullptr) {
                        toRegister.push_back(kv.first);
                    }
                }
            }
        }

        for (const std::string& iqn : toRegister) {
            if (m_stopRequested.load()) {
                break;
            }
            // Copy the entry's params out of the map under the lock so we
            // can call DNSServiceRegister without holding it.
            Entry snap;
            bool haveSnap = false;
            {
                std::lock_guard<std::mutex> guard(m_mutex);
                auto it = m_entries.find(iqn);
                if (it != m_entries.end() && it->second.sdRef == nullptr) {
                    snap = it->second;  // copies strings
                    haveSnap = true;
                }
            }
            if (!haveSnap) {
                continue;
            }

            const std::string name = instanceName(snap);
            const std::string txt  = buildTxtRecord(snap);
            DNSServiceRef ref = nullptr;
            const DNSServiceErrorType err = DNSServiceRegister(
                &ref, 0, kDNSServiceInterfaceIndexAny,
                name.c_str(), kServiceType, nullptr, nullptr,
                htons(snap.listenPort),
                static_cast<uint16_t>(txt.size()),
                txt.empty() ? nullptr : txt.data(),
                &registerReplyCallback, this);

            if (err != kDNSServiceErr_NoError) {
                IscsiLogger::instance()->warn("Bonjour",
                    "DNSServiceRegister failed for " + snap.iqn +
                    " err=" + std::to_string(err));
                continue;
            }

            // Install the new sdRef, but only if the entry still exists
            // and is still unregistered.  Otherwise drop the ref to avoid
            // a leak (another publishTarget() re-enter, or an
            // unpublishTarget() that removed the entry while we were
            // registering).
            bool installed = false;
            {
                std::lock_guard<std::mutex> guard(m_mutex);
                auto it = m_entries.find(iqn);
                if (it != m_entries.end() && it->second.sdRef == nullptr) {
                    it->second.sdRef = ref;
                    installed = true;
                }
            }
            if (!installed) {
                DNSServiceRefDeallocate(ref);
            }
        }

        // 2. Snapshot the current DNSServiceRef set under the lock so we
        //    can build an fd_set without holding the lock across select().
        std::vector<std::pair<DNSServiceRef, int>> refs;
        int maxFd = m_wakePipe[0];
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            for (auto& kv : m_entries) {
                if (kv.second.sdRef != nullptr) {
                    int fd = DNSServiceRefSockFD(kv.second.sdRef);
                    if (fd >= 0) {
                        refs.emplace_back(kv.second.sdRef, fd);
                        maxFd = std::max(maxFd, fd);
                    }
                }
            }
        }

        fd_set readSet;
        FD_ZERO(&readSet);
        if (m_wakePipe[0] >= 0) {
            FD_SET(m_wakePipe[0], &readSet);
        }
        for (const auto& pr : refs) {
            FD_SET(pr.second, &readSet);
        }

        struct timeval tv{};
        tv.tv_sec = 1;
        tv.tv_usec = 0;

        const int ready = ::select(maxFd + 1, &readSet, nullptr, nullptr, &tv);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            IscsiLogger::instance()->warn("Bonjour",
                std::string("select() failed errno=") + std::to_string(errno));
            break;
        }

        if (m_wakePipe[0] >= 0 && FD_ISSET(m_wakePipe[0], &readSet)) {
            char drain[64];
            while (::read(m_wakePipe[0], drain, sizeof(drain)) > 0) {
                // drain
            }
        }

        for (const auto& pr : refs) {
            if (m_stopRequested.load()) {
                break;
            }
            if (FD_ISSET(pr.second, &readSet)) {
                DNSServiceErrorType err = DNSServiceProcessResult(pr.first);
                if (err != kDNSServiceErr_NoError) {
                    IscsiLogger::instance()->warn("Bonjour",
                        "DNSServiceProcessResult err=" + std::to_string(err));
                }
            }
        }
    }

    /*
     * Publish the exit latch under the lock so `stop()`'s CV wait sees
     * both the flag update and is woken promptly.  See the comment in
     * the header on `m_threadExited` / `m_threadExitCv`.
     */
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_threadExited = true;
    }
    m_threadExitCv.notify_all();
}

#endif  // __APPLE__
