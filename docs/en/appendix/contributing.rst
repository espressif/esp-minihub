Contributing
============

:link_to_translation:`zh_CN:[中文]`

Contributions use the same Apache License 2.0 as the repository; see ``LICENSE`` at the repository root.
Before you submit, check the scope of your change, run verification for the change type, and list verification results in the review description.

Where changes belong
--------------------

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Change type
     - Where to edit
   * - OEM Host product (board, partitions, factory config)
     - ``application/APP/`` — see :doc:`/products_and_field/host_products/index` and :doc:`/products_and_field/host_customization`.
   * - Vendor cloud / ecosystem logic
     - Put Store plugin sources in directories listed in ``MINIHUB_PLUGIN_DIRS``. In-tree demo plugins live in
       ``examples/plugins/ID/``; see :doc:`/plugins_and_api/store_plugins/plugin_overview`.
   * - Shared Host Core fix
     - Shared components under ``components/minihub_*``; built-in protocol adapters under
       ``components/minihub_protocol_adapters/``.
   * - Device type catalog (labels / controls)
     - ``components/minihub_device_widget/model/*.csv``. One device is one point;
       do not add a C struct per type. See :doc:`/how_the_hub_works/device_types_and_widgets`.
   * - User-facing documentation
     - Matching ``.rst`` files under ``docs/en/`` and ``docs/zh_CN/`` at the same relative paths.

.. only:: not hide_l3

   Module ABI and export symbol definitions are in ``docs/module_sdk/`` and :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.

Do not commit Wi-Fi passwords, tokens, or OEM secrets. Do not put vendor-specific rules in generic Host factory configuration.

Git workflow
------------

* **Commit messages**: Use conventional commits, for example ``feat:``, ``fix:``, ``docs:``.
* **Branch names**: Separate words with underscores, not hyphens, for example ``feature/modbus_tcp_client``.
* **Author**: Use the contributor's Git ``user.name`` and ``user.email``. Do not add AI tool attribution in commit messages.

Verifying documentation
-----------------------

1. Update Chinese and English pages together. When using an AI assistant, pick the documentation development task per :doc:`/plugins_and_api/developing_minihub_with_ai_assistants`.
2. Check RST markup. Chinese title underlines must be at least as wide as the displayed title.
   Use ``APP`` or ``ID`` for placeholders in inline code, not angle brackets.
3. Prepare the build environment per ``docs/README.md``, then run from the repository root:

   .. code-block:: bash

      ./tools/build_docs.sh

   To preview Chinese only, run ``./tools/build_docs.sh zh_CN``. A single-language build still checks
   that ``.rst`` paths match in both language trees.
4. Inspect generated pages under ``docs/_build/en/html/`` and ``docs/_build/zh_CN/html/``.

GitLab job ``docs:html`` builds both languages with the same script. Sphinx warnings fail the build.

Verifying code and firmware
---------------------------

* Build the reference Host: ``./tools/build_firmware.py -app minihub build``. The script syncs the product manifest automatically.
* Verify plugins: pack per :doc:`/plugins_and_api/store_plugins/pack_and_deploy`, then install and check runtime behavior per :doc:`/plugins_and_api/store_plugins/your_first_store_plugin`.
* Continuous integration (CI) entry point is ``.gitlab-ci.yml``; the documentation build job is defined in ``.gitlab/ci/build_docs.yml``.

.. only:: not hide_l3

   * Build native modules: point ``MINIHUB_PLUGIN_DIRS`` at a plugin tree that contains native modules,
     then run ``./tools/build_firmware.py -app minihub modules``. Native modules are not published as Store packages.
   * GitLab job ``build:plugin_standalone`` runs
     ``python3 tools/build_plugin_standalone.py --all --no-demos --pack`` and does not compile the Host project.
   * If you change Host symbols visible to ELF modules, update
     ``docs/module_sdk/host_export_allowlist.json`` and regenerate the export list using the steps in
     :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.

Review checklist
----------------

* When changing public interfaces, update headers and the Programming Guide together.
* When adding ``module.json`` fields or module RPC, update the relevant plugin development chapter or :ref:`rest-store`.
* State which products, boards, and steps you verified, and separate compile success from on-device testing.

.. only:: not hide_l3

   * On an ABI upgrade, update documentation for ``abi_version``, ``core_api_min``, and ``core_api_max``,
     and check compatibility requirements in :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.

Reporting issues
----------------

When filing an issue in the project, provide reproduction details and redacted logs per the :ref:`trouble report checklist <trouble-report>`.
