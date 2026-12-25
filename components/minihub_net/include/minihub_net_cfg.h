/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

struct esp_netif_obj;

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Persistent Ethernet / Wi-Fi interface configuration (NVS).
 *
 * Used by REST POST /api/net/config. Modules should use minihub_net_* or REST, not esp_wifi_*.
 */

/**
 * @brief Network interface selector.
 */
typedef enum {
    MINIHUB_NET_IF_ETH = 0,  /*!< Ethernet uplink. */
    MINIHUB_NET_IF_WIFI = 1, /*!< Wi-Fi STA uplink. */
} minihub_net_iface_t;

/**
 * @brief Runtime interface status snapshot.
 */
typedef struct {
    bool present; /*!< Hardware/driver available (ETH: netif started). */
    bool link;    /*!< Cable/PHY link (ETH) or STA associated (Wi-Fi); IP implies link. */
    bool up;      /*!< Has usable IPv4. */
    bool dhcp;
    char ip[16];
    char netmask[16];
    char gw[16];
    char dns_main[16];
    char dns_backup[16];
    bool dns_custom;
    char dns_cfg_main[16];
    char dns_cfg_backup[16];
} minihub_net_iface_status_t;

/**
 * @brief Interface configuration to save or apply.
 *
 * dns_main and dns_backup are optional custom DNS servers and are saved and
 * applied in both DHCP and static modes, taking precedence over every other
 * source. Leave them empty to use DHCP-provided DNS, falling back to the
 * gateway IP when DHCP supplies none. In DHCP mode, saving both fields empty
 * triggers a DHCP renew so the latest router DNS is installed.
 */
typedef struct {
    bool dhcp;
    char ip[16];
    char netmask[16];
    char gw[16];
    char dns_main[16];
    char dns_backup[16];
} minihub_net_iface_config_t;

/**
 * @brief Read link/DHCP/address status for an interface.
 *
 * @param iface Target interface.
 * @param out   Output status.
 */
esp_err_t minihub_net_get_iface_status(minihub_net_iface_t iface, minihub_net_iface_status_t *out);

/**
 * @brief Save interface config to NVS and apply immediately.
 *
 * @param iface Target interface.
 * @param cfg   Configuration.
 */
esp_err_t minihub_net_set_iface_config(minihub_net_iface_t iface, const minihub_net_iface_config_t *cfg);

/**
 * @brief Re-apply NVS-saved configs after uplinks start.
 */
esp_err_t minihub_net_apply_saved_configs(void);

/**
 * @brief Re-apply configured custom DNS after an interface obtains IPv4.
 *
 * DHCP ACKs and renewals overwrite the lwIP DNS slots; call this from the
 * got-IP handler, the DNS probe, and the DNS health loop so saved
 * dns_main/dns_backup stay effective.
 *
 * @param netif Interface that obtained an address.
 */
void minihub_net_cfg_reapply_dns(struct esp_netif_obj *netif);

/**
 * @brief Fall back to the gateway when neither custom nor DHCP DNS exists.
 *
 * DNS precedence: saved dns_main/dns_backup > DHCP-provided servers > gateway
 * IP. No-op when a custom override is active or DHCP already installed a
 * primary server; call from the got-IP handler and after applying configs.
 *
 * @param netif Interface whose DNS slots should be checked.
 */
void minihub_net_cfg_ensure_dns_fallback(struct esp_netif_obj *netif);

#ifdef __cplusplus
}
#endif
