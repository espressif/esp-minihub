/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "brookesia/gui_interface.hpp"
#include "brookesia/lib_utils.hpp"

namespace module_auth_lcd {

/**
 * @brief Called on the LVGL lock after an auth sync, logout, or successful login.
 */
using AuthDoneFn = std::function<void()>;

/**
 * @brief Create the hidden login overlay once.
 *
 * A later call returns without building another overlay.
 */
void login_overlay_init();

/**
 * @brief Open the on-device credentials / captcha / SMS login wizard.
 *
 * Builds the overlay first when it does not exist yet. When STA has no IPv4
 * address the panel shows a network error instead of the form.
 */
void login_overlay_show();

/**
 * @brief Subscribe the overview document to the auth actions.
 *
 * Subscribes `auth_login`, `auth_sync`, `auth_sync_cta`, and `auth_logout`.
 * Login opens the on-device wizard. Sync and logout run the matching module RPC.
 * When `scheduler` is empty the action runs on the document callback.
 *
 * @param runtime GUI runtime that owns the document.
 * @param document_id Document that emits the auth actions.
 * @param connections Receives one scoped subscription per action.
 * @param scheduler Posts the sync and logout workers. Empty runs them inline.
 * @param on_auth_done Invoked after a sync, logout, or successful login. May be empty.
 */
void wire_overview_auth_actions(
    esp_brookesia::gui::Runtime *runtime,
    esp_brookesia::gui::DocumentId document_id,
    std::vector<esp_brookesia::gui::ScopedConnection> &connections,
    const std::shared_ptr<esp_brookesia::lib_utils::TaskScheduler> &scheduler,
    const AuthDoneFn &on_auth_done);

/**
 * @brief Queue a sync RPC for the current auth adapter.
 *
 * Does nothing when no auth adapter is selected. Without a scheduler stored
 * by `wire_overview_auth_actions()`, the sync runs on this call. Otherwise
 * it is posted after 3000 ms.
 */
void schedule_sync();

/**
 * @brief Queue a logout RPC for the current auth adapter.
 *
 * Same scheduler rules as `schedule_sync()` (no delay). Used by the device
 * station cloud row when its primary button is in the logged-in (退出) state.
 */
void schedule_logout();

/**
 * @brief Open the cloud-home list and sync the home the user taps.
 */
void open_home_picker();

/**
 * @brief Show or hide the full-screen view-only shield while Web holds login.
 *
 * Dismisses any in-progress LCD login / keyboard on first show so Web can
 * take the lock cleanly. Idempotent while already visible (re-foreground
 * only) so callers may re-assert during sync refreshes. Safe under an
 * already-held LVGL lock (recursive).
 */
void set_web_login_notice(bool show);

/**
 * @brief Bottom toast on lv_layer_top (same widget as sync feedback).
 *
 * Call with the LVGL lock held. hold_ms < 0 keeps it until the next toast.
 */
void show_user_toast(const char *text, int hold_ms);

}  // namespace module_auth_lcd
