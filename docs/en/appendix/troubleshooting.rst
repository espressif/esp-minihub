Troubleshooting
===============

:link_to_translation:`zh_CN:[中文]`

Confirm the Hub's network address and Web service first, then narrow down to the feature in question. In the examples below, ``HUB`` is the device's IPv4 address.

If the serial log lacks the startup messages below, check the firmware log level. With a ``--release`` build,
the default and maximum log levels are both Warning. To see Info logs, adjust the build configuration, then rebuild and flash.

.. _trouble-web:

Cannot open the Web console
---------------------------

.. list-table::
   :header-rows: 1
   :widths: 16 40 44

   * - Check
     - Method
     - Action
   * - Interface address
     - In the serial log, look for ``eth ip=``, ``wifi ip=``, or ``wifi_ap ip=``.
     - Open ``http://HUB/`` using an address reachable from the client. A DHCP-assigned address may change after reboot.
   * - HTTP service
     - Open ``http://HUB/api/auth/status`` and check for JSON that includes ``login_auth``.
     - If the connection times out, check the cable, Wi-Fi link, client routing, and AP isolation.
   * - Home page
     - If the API works but ``GET /`` returns 404, read the response body.
     - ``Web UI disabled`` means the firmware does not have ``CONFIG_MINIHUB_WEB_UI`` enabled. Replacing web files cannot turn this on.
   * - Web files
     - Check the home file with ``curl --compressed -i http://HUB/web/index.html``; when login is enabled, also check ``/login``.
     - 404 means the file is missing. If the status is 406 and the body is ``gzip required``, use a client that supports gzip.
   * - Login state
     - In the same browser, check ``logged_in`` from ``GET /api/auth/status``. Curl alone does not send the browser's cookies.
     - When login is enabled, sign in again if the session expired or was replaced by another login. See :doc:`/products_and_field/security_model`.

If web files are missing but you can still sign in, upload the missing files as in :doc:`/quick_start/web_console`.
Use ``storage-flash`` only when you can overwrite the entire ``/data`` tree.

Wi-Fi not connected or no address
---------------------------------

* **Provisioning hotspot only**: ``wifi_ap ip=`` is the hotspot address, not the Hub's address on the target network.
  Configure Wi-Fi per :ref:`web-first-login`, then check for ``wifi ip=``.
* **STA does not try to connect**: Check whether the Wi-Fi adapter is enabled. Saving an empty SSID disconnects and disables STA;
  that is not the same as first-time provisioning. Reach the console over Ethernet, enter the SSID again, and save.
* **Repeated disconnects**: Look for ``Wi-Fi STA disconnected reason=`` and verify SSID, password, and signal strength against the reason code.
* **Associated but no IPv4**: Check the DHCP service and address pool. With a static address, verify IP, subnet mask, and gateway. See :doc:`/networking_and_remote_access/networking_and_routing` for configuration.

Radio adapter enabled but not starting
----------------------------------------

1. In the Web console, open **Config** → **Adapters** and check firmware support.
   If marked **Not in firmware**, include the stack in the firmware build and reflash (see :doc:`/products_and_field/kconfig_options`).
2. Confirm the switches were saved and reload completed. Check the device's current ``adapters.json``, not only the product seed.
   ``enabled: true`` requests enablement; it does not mean the radio is ready.
3. Search the serial log for ``radio mutex``. Disable conflicting adapters per :doc:`/device_connectivity/radios_and_access_overview`.
   If Zigbee and Thread both use an external RCP, check whether both use the default UART1.
   Running both requires two RCPs, different UART ports, and non-overlapping pins.
4. With an external RCP, check power, common ground, crossed TX/RX wiring, and matching baud rates on both ends.
   For Thread, check ``ready``, ``last_error``, and ``rcp_probe_pending`` (if present) in ``GET /api/thread/status``.
   See :doc:`/device_connectivity/thread` and :doc:`/device_connectivity/zigbee` for probe and retry settings.

.. _trouble-store:

Store refresh or install fails
------------------------------

1. In **MiniHub Store**, verify the server root URL, save, then click **Refresh catalog**. For a self-hosted store, use a LAN address and port
   the Hub can reach; do not use ``localhost``, ``0.0.0.0``, or append ``/api/catalog``.
2. With REST, ``POST /api/store/refresh`` returning ``pending`` means a refresh is in progress.
   Poll ``GET /api/store/refresh``; do not submit again. If ``result`` is ``error``, read the ``error`` field; if ``aborted``, fix the store configuration and refresh again.
3. If refresh succeeds but the target plugin is missing, check whether ``targets`` matches the chip and required ``requires`` capabilities are enabled.

When installing via :ref:`rest-store-install`, handle HTTP status codes as follows:

* **400**: Check that the request body is valid JSON and that ``type`` and ``id`` are both strings.
* **404**: Verify the store URL; after refresh, use ``type`` and ``id`` from ``GET /api/store/catalog``.
* **409**: Check whether it is already installed or failed an upgrade check. Choose upgrade when moving to a newer version;
  choose **Reinstall** to replace the current version.
* **500**: Check the response body and serial log; verify required capabilities, storage space, and download or unpack results.

.. _trouble-plugin:

Plugin installed but not taking effect
--------------------------------------

First confirm the plugin is enabled under **MiniHub Store** → **Installed**. After a successful install, the Host requests reload asynchronously by default.
Wait for reload to finish, then check by plugin type:

* :doc:`JSON config pack </plugins_and_api/store_plugins/json_plugins_configuration_packs>`: Confirm the pack exists with ``GET /api/packs``.
  Check that the adapter named in ``inject.adapter`` is enabled and processed the configuration.
* :doc:`JavaScript module </plugins_and_api/store_plugins/js_javascript_plugins>`: Check ``enabled`` and ``firmware_supported`` with ``GET /api/modules``.
  Confirm the firmware has ``CONFIG_MINIHUB_DYNAMIC_MODULES`` and ``CONFIG_MINIHUB_JS_PLUGINS`` enabled.
  ``loaded`` being ``true`` does not mean ``setup(host)`` ran successfully.

Search the serial log at startup or reload for the plugin ID:

* ``required capability is off``: Check that ``requires`` capabilities are built into the firmware and enabled.
* ``missing main.js``: Check that the package includes the entry script.
* ``no setup(host) function``: Check that the entry script defines a ``setup`` function.
  If ``JS exception`` appears, use the exception message to locate the script error.
* ``invalid module manifest``: Check the format of ``module.json``.
* ``module table full`` or ``duplicate module id``: Check module capacity and duplicate IDs respectively.

.. _trouble-cards:

Device card missing or controls unavailable
-------------------------------------------

Confirm the adapter or plugin has started, then find the target ``point_id`` with ``GET /api/points``.

* **No point**: Check whether the adapter registered the device. For JavaScript modules, check that ``host.point.register()`` was called.
  The point ID is whatever was used at registration; do not infer it from the adapter name alone.
* **Point exists but no card**: When ``props.visible`` is ``false``, **Overview** hides the whole card.
  If the card shows offline, check ``online`` and the device connection.
* **Missing parameter**: Check whether the parameter is in ``props.params`` and whether its ``visible`` is ``false``.
  Instance parameters not in the type catalog can still display by parameter name.
* **Cannot operate**: ``access`` of ``R`` means read-only. When a writable control is greyed out, check whether ``requires`` conditions are met. See :doc:`/how_the_hub_works/device_types_and_widgets`.

Rules do not fire or actions do not run
---------------------------------------

1. In the console, check that the rule is enabled and verify point IDs, parameter names, or times in ``when``. You can also confirm configuration with ``GET /api/rules``.
2. **Point trigger**: The first value read establishes a baseline. After that, the rule fires only when the watched value changes and the new value satisfies the condition.
   For example, with a greater-than-20 condition, a change from 21 to 22 still matches; repeated reports of 22 do not.
   Fast changes may be merged; check ``CONFIG_MINIHUB_POINT_DEBOUNCE_MS`` (default 1000 ms).
3. **Schedule trigger**: ``time`` and ``once`` match to the minute in UTC. Checks are skipped when the system clock UTC year is before 2020;
   NTP sync is not required once the clock is valid. Verify actual time and time zone; see :doc:`/local_automation/system_time`.
4. **Extra conditions**: ``if`` is evaluated only when ``when`` matches. A later ``if`` becoming true does not trigger actions by itself.
5. **Triggered but action did not run**: Check command failure logs. The action queue holds at most 16 pending jobs;
   when full, new jobs are dropped. Reloading rules also cancels pending actions for the old rules. See :doc:`/local_automation/rules_engine`.

Update fails, or Hub returns to the old version
-----------------------------------------------

* If the Hub is still reachable, open **System** and check the OTA error and running version. With built-in A/B, a failure before switching slots
  still runs the old image; with rollback enabled, a new image that fails before startup confirmation may return to the previous slot.
* External staging normally needs two restarts. If the Hub stays in Vibe Mode, use the serial log to separate copy failures, missing media, and invalid ``ota_0``.
  Recover media per :doc:`/products_and_field/hub_firmware_upgrade`, or run a full flash per :doc:`/products_and_field/deployment_and_production`.
* If only the web version did not change, see :ref:`web-update`.

REST returns 401 or MCP returns HUB_NOT_READY
---------------------------------------------

* **REST 401**: Browser login does not authenticate curl. Per :ref:`rest-login`, obtain and send the ``mh_sess`` cookie,
  or provide a valid Bearer token. Check whether the session expired or was replaced, and whether the compiled token matches the request.
  See :doc:`/products_and_field/security_model` and :ref:`rest-http-errors`.
* **MCP HUB_NOT_READY**: Wait for startup or reload to finish; do not submit ``hub.reload`` repeatedly.
  ``{"ok":true}`` only means the request was accepted, and at most one is accepted every 5 seconds. You may subscribe to
  ``/ws/events`` before reload; on success you receive a ``hub.reloaded`` event. If it never arrives, check the serial log
  and Hub state. See :ref:`mcp-tool-errors`.

.. _trouble-report:

What to include when asking for help
------------------------------------

Do not attach the full ``GET /api/system`` response: its network data may include
the saved Wi-Fi password. Redact passwords, tokens, session cookies, and other private data from logs, configuration, and screenshots before sharing.

1. From ``GET /api/system``: ``version``, ``commit``, ``idf_version``, ``chip``,
   ``chip_revision``, ``flash_size``, and ``ram``.
2. Relevant serial log from startup through the failure, redacted first.
3. Redacted excerpts of related rules, adapter configuration, or plugin manifests.
4. Reproduction steps in order, expected result, actual behavior, and whether it persists after reboot.
