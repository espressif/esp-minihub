Store plugins
=============

:link_to_translation:`zh_CN:[中文]`

Use a JSON configuration pack to supply default parameters for an existing adapter; use a
JavaScript plugin to handle commands or call external services.
For a first pass, follow :doc:`first_plugin` to create a simulated lamp, install it from the Web console, and control it.

Field lists and capability requirements are in :doc:`overview`. Both kinds share the release flow in :doc:`pack_and_catalog`.

.. toctree::
   :maxdepth: 2

   overview
   first_plugin
   develop_json
   develop_js
   pack_and_catalog

.. only:: not hide_l3

   .. toctree::
      :maxdepth: 2

      develop_elf
