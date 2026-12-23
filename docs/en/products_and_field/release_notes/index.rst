Release notes
=============

:link_to_translation:`zh_CN:[中文]`

``GET /api/update/notes`` returns release notes for the running versions:

* ``firmware_note`` from the cached firmware index entry for the current version; empty
  until a matching note is available.
* ``web_note`` and ``ui_note`` from ``release_notes.txt`` on local Web and LCD resources.

When publishing firmware, ``tools/deploy.sh`` copies ``release_notes.txt`` from the product
folder by default, or use ``--fw-note`` for another file. Web and LCD notes ship with their
resource bundles. Checking available updates is in :doc:`/products_and_field/versions`.

.. toctree::
   :maxdepth: 1

   /products_and_field/release_notes/minihub_0_1_0
