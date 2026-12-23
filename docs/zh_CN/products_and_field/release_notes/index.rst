发布说明
========

:link_to_translation:`en:[English]`

``GET /api/update/notes`` 返回当前版本的发布说明：

* ``firmware_note`` 来自 Hub 缓存的固件索引条目。尚未取得匹配当前版本的说明时为空。
* ``web_note`` 和 ``ui_note`` 分别读取本机 Web 和 LCD 资源中的 ``release_notes.txt``。

发布固件时，``tools/deploy.sh`` 默认从产品目录复制 ``release_notes.txt``，
也可用 ``--fw-note`` 指定说明文件。Web 和 LCD 的说明随各自的资源包发布。
查看可用更新的说明见 :doc:`/products_and_field/versions`。

.. toctree::
   :maxdepth: 1

   /products_and_field/release_notes/minihub_0_1_0
