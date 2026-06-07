#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void* swiftiscsi_initiator_runtime_create(void);
void swiftiscsi_initiator_runtime_destroy(void* handle);

bool swiftiscsi_initiator_set_initiator_name(void* handle, const char* iqn);
bool swiftiscsi_initiator_get_initiator_name(void* handle, char* iqn_buf, int iqn_buf_len);
bool swiftiscsi_initiator_get_settings(void* handle,
                                    char* iqn_buf,
                                    int iqn_buf_len,
                                    uint32_t* max_recv_data_segment_length,
                                    uint32_t* max_burst_length,
                                    uint32_t* first_burst_length,
                                    int* error_recovery_level,
                                    bool* header_digest,
                                    bool* data_digest,
                                    int* nop_interval,
                                    int* login_timeout,
                                    bool* immediate_data,
                                    bool* initial_r2t,
                                    int* max_retries,
                                    int* retry_interval);
bool swiftiscsi_initiator_set_settings(void* handle,
                                    const char* iqn,
                                    uint32_t max_recv_data_segment_length,
                                    uint32_t max_burst_length,
                                    uint32_t first_burst_length,
                                    int error_recovery_level,
                                    bool header_digest,
                                    bool data_digest,
                                    int nop_interval,
                                    int login_timeout,
                                    bool immediate_data,
                                    bool initial_r2t,
                                    int max_retries,
                                    int retry_interval);

bool swiftiscsi_initiator_discover_targets(void* handle,
                                        const char* host,
                                        uint16_t port,
                                        int timeout_ms,
                                        bool chap_enabled,
                                        const char* chap_username,
                                        const char* chap_secret,
                                        bool mutual_chap_enabled,
                                        const char* mutual_chap_username,
                                        const char* mutual_chap_secret);

int swiftiscsi_initiator_get_discovered_target_count(void* handle);
bool swiftiscsi_initiator_get_discovered_target_info(void* handle,
                                                  int index,
                                                  char* target_name_buf,
                                                  int target_name_buf_len,
                                                  char* portal_address_buf,
                                                  int portal_address_buf_len,
                                                  uint16_t* portal_port,
                                                  char* portal_group_buf,
                                                  int portal_group_buf_len);

bool swiftiscsi_initiator_connect_target(void* handle,
                                      const char* target_name,
                                      const char* portal_address,
                                      uint16_t portal_port,
                                      int timeout_ms,
                                      bool chap_enabled,
                                      const char* chap_username,
                                      const char* chap_secret,
                                      bool mutual_chap_enabled,
                                      const char* mutual_chap_username,
                                      const char* mutual_chap_secret);

bool swiftiscsi_initiator_disconnect_target(void* handle, const char* target_name);
bool swiftiscsi_initiator_cleanup_for_driver_uninstall(void* handle);
bool swiftiscsi_initiator_clear_discovered_targets(void* handle);

int swiftiscsi_initiator_get_session_count(void* handle);
bool swiftiscsi_initiator_get_session_info(void* handle,
                                        int index,
                                        char* target_name_buf,
                                        int target_name_buf_len,
                                        char* portal_address_buf,
                                        int portal_address_buf_len,
                                        uint16_t* portal_port,
                                        char* state_buf,
                                        int state_buf_len,
                                        uint16_t* tsih,
                                        int* active_task_count,
                                        uint64_t* bytes_read,
                                        uint64_t* bytes_written,
                                        uint64_t* pdus_transmitted,
                                        uint64_t* pdus_received,
                                        uint64_t* read_ops,
                                        uint64_t* write_ops);

bool swiftiscsi_initiator_get_last_error(void* handle, char* error_buf, int error_buf_len);

/*
 * DEXT statistics (macOS-only) — single read-only snapshot of the
 * entire VHBA stats block.  Internally calls
 * DextBridge::getVhbaStats() through the kSwiftISCSIDextGetVhbaStats
 * selector and unpacks the SwiftISCSIDextVhbaStatsSnapshot into individual
 * scalar outputs for Swift consumption (the project uses @_silgen_name
 * symbol binding, no module map / bridging header for the snapshot
 * struct).  All counters are atomic loads on the DEXT side, so reads
 * never block the I/O hot path.
 *
 * Returns true on success (outputs zeroed if no DEXT bridge is
 * connected — UI shows "—" placeholders).
 *
 * Added 2026-04-27 for the click-on-mounted-disk hang diagnostics.
 */
bool swiftiscsi_initiator_get_vhba_stats(void* handle,
                                       /* identity / capacity */
                                       uint32_t* out_version,
                                       uint32_t* out_submission_capacity,
                                       uint32_t* out_completion_capacity,
                                       uint32_t* out_target_count,
                                       /* SCSI counters */
                                       uint64_t* out_scsi_from_framework,
                                       uint64_t* out_scsi_completed,
                                       uint64_t* out_scsi_rejected,
                                       uint64_t* out_scsi_dropped,
                                       uint32_t* out_scsi_pending,
                                       /* mgmt counters */
                                       uint64_t* out_mgmt_from_framework,
                                       uint64_t* out_mgmt_completed,
                                       uint32_t* out_mgmt_pending,
                                       /* submission ring (DEXT->bridge) */
                                       uint32_t* out_sub_head,
                                       uint32_t* out_sub_tail,
                                       uint32_t* out_sub_drainer_running,
                                       uint32_t* out_sub_waiters,
                                       uint32_t* out_sub_producer_epoch,
                                       /* completion ring (bridge->DEXT) */
                                       uint32_t* out_cmp_head,
                                       uint32_t* out_cmp_tail,
                                       uint32_t* out_cmp_drainer_running,
                                       uint32_t* out_cmp_waiters,
                                       uint32_t* out_cmp_producer_epoch);

// Log callback — routes IscsiLogger entries to Swift UI
// level: "TRACE", "DEBUG", "INFO", "WARN", "ERROR"
// category: e.g. "PDU", "Login", "SCSI", "Connection", "Session"
// direction: "TX", "RX", or "" for internal events
// message: the log message
typedef void (*swiftiscsi_initiator_log_callback_t)(const char* level,
                                                  const char* category,
                                                  const char* direction,
                                                  const char* message);

void swiftiscsi_initiator_set_log_callback(void* handle, swiftiscsi_initiator_log_callback_t callback);

#ifdef __cplusplus
}
#endif
