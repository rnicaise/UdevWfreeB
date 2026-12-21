#ifndef UWB_BLE_NUS_BRIDGE_H
#define UWB_BLE_NUS_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void ble_nus_bridge_set_device_name(const char *name);
void ble_nus_bridge_init(void);
bool ble_nus_bridge_is_connected(void);
bool ble_nus_bridge_is_client_ready(void);
bool ble_nus_bridge_is_advertising_enabled(void);
bool ble_nus_bridge_is_advertising_active(void);
bool ble_nus_bridge_read_command(char *dst, size_t dst_size);
void ble_nus_bridge_send_line(const char *line);
/* One notification, sent as is (no newline added). False when it cannot be
 * queued right now: no client, packet too long, or TX buffer full. */
bool ble_nus_bridge_send_packet(const uint8_t *data, uint16_t len);
/* Blocking variant: waits for TX buffers instead of dropping. Returns
 * false if the client disconnects or notifications are disabled. */
bool ble_nus_bridge_send_line_wait(const char *line);
void ble_nus_bridge_disconnect_and_stop_advertising(void);

#endif
