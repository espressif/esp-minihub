/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * OT public C API cannot remove one SRP host; use Server::RemoveHost.
 */

#include "minihub_thread.h"

#include <cstring>
#include <strings.h>

#include "esp_log.h"
#include "esp_openthread.h"
#include "esp_openthread_lock.h"
#include "freertos/FreeRTOS.h"

#include <openthread/srp_server.h>

#if CONFIG_OPENTHREAD_SRP_SERVER

#define private public
#define protected public
#include "instance/instance.hpp"
#undef private
#undef protected

static const char *TAG = "thread_srp";

static bool name_matches_label(const char *full_name, const char *label)
{
    if (!full_name || !label || !label[0]) {
        return false;
    }
    const size_t n = strlen(label);
    if (label[0] == '-') {
        for (const char *p = full_name; *p; p++) {
            if (strncasecmp(p, label, n) != 0) {
                continue;
            }
            const char after = p[n];
            if (after == '\0' || after == '.' || after == '_') {
                return true;
            }
        }
        return false;
    }
    if (strncasecmp(full_name, label, n) != 0) {
        return false;
    }
    return full_name[n] == '\0' || full_name[n] == '.' || full_name[n] == '_';
}

esp_err_t minihub_thread_srp_evict_name(const char *instance_label)
{
    if (!instance_label || !instance_label[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!minihub_thread_ready()) {
        return ESP_ERR_INVALID_STATE;
    }

    otInstance *inst = esp_openthread_get_instance();
    if (!inst) {
        return ESP_ERR_INVALID_STATE;
    }

    int removed = 0;
    esp_openthread_lock_acquire(portMAX_DELAY);
    {
        ot::Srp::Server &server = ot::AsCoreType(inst).Get<ot::Srp::Server>();
        ot::Srp::Server::Host *host = server.GetHosts().GetHead();
        while (host != nullptr) {
            ot::Srp::Server::Host *next = host->GetNext();
            bool match = name_matches_label(host->GetFullName(), instance_label);
            if (!match) {
                for (const ot::Srp::Server::Service *svc = host->GetNextService(nullptr); svc != nullptr;
                     svc = host->GetNextService(svc)) {
                    if (name_matches_label(svc->GetInstanceName(), instance_label) ||
                        name_matches_label(svc->GetInstanceLabel(), instance_label)) {
                        match = true;
                        break;
                    }
                }
            }
            if (match) {
                ESP_LOGI(TAG, "evict SRP host %s (label=%s)",
                         host->GetFullName() ? host->GetFullName() : "(null)", instance_label);
                server.RemoveHost(host, ot::Srp::Server::kDeleteName);
                removed++;
            }
            host = next;
        }
    }
    esp_openthread_lock_release();

    if (removed == 0) {
        ESP_LOGD(TAG, "no SRP host matched label %s", instance_label);
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "evicted %d SRP host(s) for %s", removed, instance_label);
    return ESP_OK;
}

#else /* !CONFIG_OPENTHREAD_SRP_SERVER */

esp_err_t minihub_thread_srp_evict_name(const char *instance_label)
{
    (void)instance_label;
    return ESP_ERR_NOT_SUPPORTED;
}

#endif /* CONFIG_OPENTHREAD_SRP_SERVER */
