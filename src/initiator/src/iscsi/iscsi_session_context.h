#pragma once

#include "iscsi_connection.h"
#include "iscsi_session.h"

#include <atomic>
#include <cstddef>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <thread>
#include <vector>

class SessionContext {
public:
    using LoginSucceededCallback = std::function<void()>;
    using LoginFailedCallback = std::function<void(const std::string&)>;
    using LogoutCompletedCallback = std::function<void()>;
    using StateChangedCallback = std::function<void(SessionState)>;
    using ErrorCallback = std::function<void(const std::string&)>;

    SessionContext();
    ~SessionContext();

    void start();
    void activate();
    void stop();
    void reconnect();

    IscsiSession* session() const;

    bool isLoggedIn() const;
    bool isConnectionActive() const;

#ifdef __APPLE__
    // DEXT bridge wiring (mirrors Qt SessionContext ownership model)
    void setDextBridge(class DextBridge* bridge);
    class DextBridge* dextBridge() const;
    void removeDextBridge();
#endif

    void setLoginSucceededCallback(LoginSucceededCallback callback);
    void setLoginFailedCallback(LoginFailedCallback callback);
    void setLogoutCompletedCallback(LogoutCompletedCallback callback);
    void setStateChangedCallback(StateChangedCallback callback);
    void setErrorCallback(ErrorCallback callback);

private:
    mutable std::mutex m_mutex;

    std::unique_ptr<IscsiSession> m_session;
    std::unique_ptr<IscsiConnection> m_ioWorker;

    std::thread m_cmdThread;
    std::thread m_ioThread;

    std::deque<std::function<void()>> m_cmdHighQueue;
    std::deque<std::function<void()>> m_cmdLowQueue;
    std::mutex m_cmdMutex;
    std::condition_variable m_cmdCv;

    std::atomic<bool> m_cmdRunning;
    std::atomic<bool> m_ioRunning;
    std::atomic<bool> m_connectionActive;
    std::atomic<bool> m_stopped;

    // Session recovery: the delayed re-login runs on its own thread so the
    // CMD thread keeps serving; stop() wakes and joins it.
    std::thread m_recoveryThread;
    std::mutex m_recoveryMutex;
    std::condition_variable m_recoveryCv;
    void scheduleReconnect(int delaySec);

    LoginSucceededCallback m_loginSucceededCallback;
    LoginFailedCallback m_loginFailedCallback;
    LogoutCompletedCallback m_logoutCompletedCallback;
    StateChangedCallback m_stateChangedCallback;
    ErrorCallback m_errorCallback;

    void createCmdThread();
    void createIoThread();
    void destroyIoThread();
    void wireSignals();

    bool postToCmd(std::function<void()> fn);
    bool postTaskToCmd(std::function<void()> fn);
    void commandLoop();
    void ioLoop();

#ifdef __APPLE__
    void onDextTaskRequested(const struct DextTaskRequest& request);
    void onDextTaskMgmtRequested(const struct DextTaskMgmtRequest& request);
    class DextBridge* m_dextBridge = nullptr;
    std::mutex m_dextTaskMutex;
    std::condition_variable m_dextTaskCv;
    size_t m_inflightDextTasks = 0;
    // Driver task tag -> iSCSI initiator task tag of the command issued for
    // it, so a task management request from the driver (ABORT TASK) can
    // name the iSCSI task.  Guarded by m_dextTaskMutex.
    std::unordered_map<uint32_t, uint32_t> m_dextTagToItt;
    std::atomic<bool> m_dextRemoving{false};
    // Driver tasks that arrived while the session was recovering; replayed
    // once it is logged in again, failed if recovery gives up.  Guarded by
    // m_dextTaskMutex.
    std::vector<struct DextTaskRequest> m_parkedDextTasks;
    void replayParkedDextTasks();
    void failParkedDextTasks(const char* reason);
#endif
};
