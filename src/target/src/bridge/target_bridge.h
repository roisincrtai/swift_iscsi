#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void* cetusiscsi_runtime_create(void);
void cetusiscsi_runtime_destroy(void* handle);

bool cetusiscsi_runtime_start_portal(void* handle, const char* address, uint16_t port);
void cetusiscsi_runtime_stop_portal(void* handle);
bool cetusiscsi_runtime_is_portal_running(void* handle);

bool cetusiscsi_runtime_add_target(void* handle,
                                const char* iqn,
                                const char* alias,
                                const char* listen_address,
                                uint16_t listen_port,
                                bool chap_required,
                                const char* chap_username,
                                const char* chap_secret,
                                bool mutual_chap_enabled,
                                const char* mutual_chap_username,
                                const char* mutual_chap_secret);
bool cetusiscsi_runtime_remove_target(void* handle, const char* iqn);
// Re-read the protocol settings (iscsi section) the app saved; applies to new sessions.
bool cetusiscsi_runtime_reload_iscsi_config(void* handle);

// Disk management
bool cetusiscsi_runtime_add_disk(void* handle,
                              const char* disk_id,
                              int disk_type,  // 0=ram, 1=virtual(new), 2=virtual(existing), 3=physical, 4=cdrom, 5=tape(file), 6=tape(ram), 7=tape(physical), 8=tape(existing)
                              const char* file_path,
                              uint64_t size_bytes,
                              uint32_t block_size,
                              const char* alias);
bool cetusiscsi_runtime_remove_disk(void* handle, const char* disk_id);

// LUN management
bool cetusiscsi_runtime_map_lun(void* handle,
                             const char* target_iqn,
                             uint64_t lun_id,
                             const char* disk_id,
                             bool read_only,
                             const char* alias);
bool cetusiscsi_runtime_unmap_lun(void* handle,
                               const char* target_iqn,
                               uint64_t lun_id);

// Restore persisted configuration (disks, targets, LUNs) from config file
void cetusiscsi_runtime_restore_config(void* handle);

// Query persisted config for UI population
// Returns number of persisted targets. Call with NULL out params to get count.
int cetusiscsi_runtime_get_target_count(void* handle);
bool cetusiscsi_runtime_get_target_info(void* handle, int index,
                                     char* iqn_buf, int iqn_buf_len,
                                     char* alias_buf, int alias_buf_len,
                                     char* listen_addr_buf, int listen_addr_buf_len,
                                     uint16_t* listen_port,
                                     bool* chap_required);
// CHAP settings of target `index` (same order as get_target_info).
bool cetusiscsi_runtime_get_target_auth(void* handle, int index,
                                        char* chap_user_buf, int chap_user_len,
                                        char* chap_secret_buf, int chap_secret_len,
                                        bool* mutual_enabled,
                                        char* mutual_user_buf, int mutual_user_len,
                                        char* mutual_secret_buf, int mutual_secret_len);
int cetusiscsi_runtime_get_disk_count(void* handle);
bool cetusiscsi_runtime_get_disk_info(void* handle, int index,
                                   char* disk_id_buf, int disk_id_buf_len,
                                   int* disk_type,
                                   char* file_path_buf, int file_path_buf_len,
                                   uint64_t* size_bytes,
                                   uint32_t* block_size,
                                   char* alias_buf, int alias_buf_len);
int cetusiscsi_runtime_get_lun_count(void* handle, const char* target_iqn);
bool cetusiscsi_runtime_get_lun_info(void* handle, const char* target_iqn, int index,
                                  uint64_t* lun_id,
                                  char* disk_id_buf, int disk_id_buf_len,
                                  bool* read_only,
                                  char* alias_buf, int alias_buf_len);

// I/O statistics — per-disk (from VirtualDiskStore atomic counters)
bool cetusiscsi_runtime_get_disk_stats(void* handle, const char* disk_id,
                                    uint64_t* bytes_read,
                                    uint64_t* bytes_written,
                                    uint64_t* read_ops,
                                    uint64_t* write_ops);

// Session count for a specific target
int cetusiscsi_runtime_get_session_count(void* handle, const char* target_iqn);

// Session info for a specific target (index-based iteration)
bool cetusiscsi_runtime_get_session_info(void* handle, const char* target_iqn, int index,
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
                                      double* connected_seconds);

// Logging callback: receives (level, category, direction, message) as C strings.
// level: "TRACE", "DEBUG", "INFO", "WARN", "ERROR"
// category: e.g. "PDU", "Login", "SCSI", "Connection", "Session"
// direction: "TX", "RX", or "" for internal events
// message: the log message
typedef void (*cetusiscsi_log_callback_t)(const char* level,
                                       const char* category,
                                       const char* direction,
                                       const char* message);

void cetusiscsi_runtime_set_log_callback(void* handle, cetusiscsi_log_callback_t callback);

// ---------- Bonjour / mDNS target advertising ----------
// See src/bonjour/bonjour_publisher.h for the implementation details.
// These C entry points are called by the Swift settings UI so the user can
// toggle publishing on/off and change the display-name prefix at runtime.
// Changes here take effect immediately — all currently-registered IQNs are
// re-registered under the new name or withdrawn, as appropriate.

bool cetusiscsi_runtime_get_bonjour_enabled(void* handle);
void cetusiscsi_runtime_set_bonjour_enabled(void* handle, bool enabled);

// Copy the current service-name prefix into `buf` (NUL-terminated).  Returns
// false on error / if `buf` is nullptr.
bool cetusiscsi_runtime_get_bonjour_service_prefix(void* handle,
                                                char* buf, int buf_len);
void cetusiscsi_runtime_set_bonjour_service_prefix(void* handle,
                                                const char* prefix);

// Diagnostics: number of currently-registered Bonjour service instances.
int cetusiscsi_runtime_get_bonjour_active_count(void* handle);

#ifdef __cplusplus
}
#endif
