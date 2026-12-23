Developing MiniHub with AI assistants
=====================================

:link_to_translation:`zh_CN:[中文]`

The plugin MCP on the dev machine scaffolds, validates, and packs plugins; it does not connect to the Hub.
To query device state or send control commands, use the on-device MCP or the REST API.

Choose a development task
-------------------------

Open the repository root as the workspace. Have the assistant read ``AGENTS.md`` first, then the matching ``SKILL.md`` under
``.agent/skills/`` for the task.

* **Custom Host product:** Use ``minihub-host``. Specify the product under ``application/``, board, and required protocol stacks; see :doc:`/products_and_field/host_customization` and :doc:`/device_connectivity/radios_and_access_overview`.
* **Extend an existing adapter:** Use ``minihub-plugin-l1`` for JSON configuration packs; see :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`.
* **JavaScript plugin:** Use ``minihub-plugin-l2``; see :doc:`/plugins_and_api/store_plugins/js_javascript_plugins` and :doc:`/plugins_and_api/api_reference/js_plugin_host_api`.
* **Programming guide:** Use ``minihub-docs``; see :doc:`/appendix/contributing`.

.. only:: not hide_l3

   Native ELF modules use ``minihub-plugin-l3``; see :doc:`/plugins_and_api/store_plugins/elf_native_plugins` and :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.

Tell the assistant which directories may change and what counts as done. For example, for a lamp plugin, specify the plugin ID and output directory,
require a single lamp point, and put power and brightness in one ``props.params``; see :doc:`/how_the_hub_works/points_and_adapter_configuration`.
Where to put vendor integrations and demo plugins is in :doc:`/appendix/contributing`.

Plugin MCP on the dev machine
-----------------------------

Cursor uses ``.cursor/mcp.json`` and VS Code uses ``.vscode/mcp.json``; both link to configs under ``.agent/mcp/``.
The IDE talks to ``python3 tools/minihub_plugin_mcp.py`` over stdio and exposes:

* ``plugin_guide`` — query plugin development notes.
* ``scaffold_plugin`` — generate plugin skeleton.
* ``validate_plugin`` — validate a plugin.
* ``pack_plugin`` — pack locally; by default writes ``ID.mhub`` next to the plugin.

Local packing does not update the deploy server catalog or install plugins on the Hub.
Publish to a store on the dev machine per :doc:`/plugins_and_api/store_plugins/your_first_store_plugin`, then install from the Web console and verify device state.

Operate a running Hub
---------------------

On-device MCP is on by default (``CONFIG_MINIHUB_MCP_SERVER``). Point the client at
``http://HUB:18791/mcp`` with ``HUB`` replaced by the device IPv4 address.
When on-device MCP is disabled, you can still operate the Hub via :doc:`/plugins_and_api/api_reference/rest_api`.

Start with ``points.list`` to confirm points. After you confirm the target device and allowed actions, have the assistant call
``command.invoke``. Before ``hub.api``, use ``hub.routes`` to see allowed methods and paths; see :doc:`/plugins_and_api/api_reference/mcp_api`.
Do not paste passwords, tokens, or session cookies into prompts.
