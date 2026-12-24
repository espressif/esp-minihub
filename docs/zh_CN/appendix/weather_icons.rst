天气图标说明
============

:link_to_translation:`en:[English]`

LCD UI 将 Open-Meteo 返回的 WMO（World Meteorological Organization，世界气象组织）天气现象代码
``weather_code`` 与昼夜标志 ``is_day`` 映射为 24×24 白色透明底 PNG 图标，存放在
``/data/ui/shared/images/weather/`` （源码目录：
``components/minihub_lcd/ui_styles/_shared/images/weather/``）。运行时由 LVGL 按当前 UI 风格的
``theme.weather`` 主题色着色（下表预览图添加了深色底衬以便在浅色文档页面中查看）。

图标出处
--------

* **图标素材：** `和风天气图标库 QWeather Icons (qwd/Icons) <https://github.com/qwd/Icons>`_ — 图标为
  `CC BY 4.0 <https://creativecommons.org/licenses/by/4.0/>`_，代码为 MIT。
  固件打包的 PNG 图标由下表列出的上游 SVG 文件光栅化生成。
* **天气代码：** `Open-Meteo <https://open-meteo.com/>`_ 通过 ``GET /api/weather`` 返回的
  WMO 天气现象代码（WMO 4677 / Weather Interpretation Codes，由世界气象组织定义）。

图标对照表
----------

.. list-table::
   :header-rows: 1
   :widths: 10 14 10 24 14 28

   * - 图标
     - WMO 代码
     - ``is_day``
     - 图标文件
     - qwd/Icons 编号
     - 含义
   * - .. image:: ../../_static/weather/clear_day.png
          :width: 28px
          :alt: 晴（白天）
     - ``0``
     - ``true``
     - ``clear_day.png``
     - ``100.svg``
     - 晴（白天）
   * - .. image:: ../../_static/weather/clear_night.png
          :width: 28px
          :alt: 晴（夜间）
     - ``0``
     - ``false``
     - ``clear_night.png``
     - ``150.svg``
     - 晴（夜间）
   * - .. image:: ../../_static/weather/mainly_clear_day.png
          :width: 28px
          :alt: 少云（白天）
     - ``1``
     - ``true``
     - ``mainly_clear_day.png``
     - ``102.svg``
     - 少云（白天）
   * - .. image:: ../../_static/weather/mainly_clear_night.png
          :width: 28px
          :alt: 少云（夜间）
     - ``1``
     - ``false``
     - ``mainly_clear_night.png``
     - ``152.svg``
     - 少云（夜间）
   * - .. image:: ../../_static/weather/partly_cloudy_day.png
          :width: 28px
          :alt: 多云（白天）
     - ``2``
     - ``true``
     - ``partly_cloudy_day.png``
     - ``101.svg``
     - 多云（白天）
   * - .. image:: ../../_static/weather/partly_cloudy_night.png
          :width: 28px
          :alt: 多云（夜间）
     - ``2``
     - ``false``
     - ``partly_cloudy_night.png``
     - ``151.svg``
     - 多云（夜间）
   * - .. image:: ../../_static/weather/cloudy.png
          :width: 28px
          :alt: 阴
     - ``3``
     - 任意
     - ``cloudy.png``
     - ``104.svg``
     - 阴
   * - .. image:: ../../_static/weather/fog.png
          :width: 28px
          :alt: 雾
     - ``45``
     - 任意
     - ``fog.png``
     - ``501.svg``
     - 雾
   * - .. image:: ../../_static/weather/dense_fog.png
          :width: 28px
          :alt: 浓雾 / 冻雾
     - ``48``
     - 任意
     - ``dense_fog.png``
     - ``509.svg``
     - 浓雾 / 冻雾
   * - .. image:: ../../_static/weather/drizzle.png
          :width: 28px
          :alt: 毛毛雨
     - ``51``, ``53``, ``55``
     - 任意
     - ``drizzle.png``
     - ``309.svg``
     - 毛毛雨（小 / 中 / 浓）
   * - .. image:: ../../_static/weather/freezing_rain.png
          :width: 28px
          :alt: 冻雨 / 冻毛毛雨
     - ``56``, ``57``, ``66``, ``67``
     - 任意
     - ``freezing_rain.png``
     - ``313.svg``
     - 冻雨 / 冻毛毛雨
   * - .. image:: ../../_static/weather/rain_light.png
          :width: 28px
          :alt: 小雨
     - ``61``
     - 任意
     - ``rain_light.png``
     - ``305.svg``
     - 小雨
   * - .. image:: ../../_static/weather/rain.png
          :width: 28px
          :alt: 中雨
     - ``63``
     - 任意
     - ``rain.png``
     - ``306.svg``
     - 中雨
   * - .. image:: ../../_static/weather/rain_heavy.png
          :width: 28px
          :alt: 大雨
     - ``65``
     - 任意
     - ``rain_heavy.png``
     - ``307.svg``
     - 大雨
   * - .. image:: ../../_static/weather/snow_light.png
          :width: 28px
          :alt: 小雪
     - ``71``
     - 任意
     - ``snow_light.png``
     - ``400.svg``
     - 小雪
   * - .. image:: ../../_static/weather/snow.png
          :width: 28px
          :alt: 中雪
     - ``73``
     - 任意
     - ``snow.png``
     - ``401.svg``
     - 中雪
   * - .. image:: ../../_static/weather/snow_heavy.png
          :width: 28px
          :alt: 大雪
     - ``75``
     - 任意
     - ``snow_heavy.png``
     - ``402.svg``
     - 大雪
   * - .. image:: ../../_static/weather/sleet.png
          :width: 28px
          :alt: 米雪 / 雨夹雪
     - ``77``
     - 任意
     - ``sleet.png``
     - ``404.svg``
     - 米雪 / 雨夹雪
   * - .. image:: ../../_static/weather/shower_day.png
          :width: 28px
          :alt: 阵雨（白天）
     - ``80``, ``81``, ``82``
     - ``true``
     - ``shower_day.png``
     - ``300.svg``
     - 阵雨（白天）
   * - .. image:: ../../_static/weather/shower_night.png
          :width: 28px
          :alt: 阵雨（夜间）
     - ``80``, ``81``, ``82``
     - ``false``
     - ``shower_night.png``
     - ``350.svg``
     - 阵雨（夜间）
   * - .. image:: ../../_static/weather/snow_shower_day.png
          :width: 28px
          :alt: 阵雪（白天）
     - ``85``, ``86``
     - ``true``
     - ``snow_shower_day.png``
     - ``407.svg``
     - 阵雪（白天）
   * - .. image:: ../../_static/weather/snow_shower_night.png
          :width: 28px
          :alt: 阵雪（夜间）
     - ``85``, ``86``
     - ``false``
     - ``snow_shower_night.png``
     - ``457.svg``
     - 阵雪（夜间）
   * - .. image:: ../../_static/weather/thunderstorm.png
          :width: 28px
          :alt: 雷阵雨
     - ``95``
     - 任意
     - ``thunderstorm.png``
     - ``302.svg``
     - 雷阵雨
   * - .. image:: ../../_static/weather/thunder_hail.png
          :width: 28px
          :alt: 雷阵雨伴有冰雹
     - ``96``, ``99``
     - 任意
     - ``thunder_hail.png``
     - ``304.svg``
     - 雷阵雨伴有冰雹
